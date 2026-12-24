// Furnace recorder for the Seeed XIAO ESP32S3 Sense (camera + PDM mic + microSD).
//
// Records continuously to 5-minute AVI files (MJPEG + 16 kHz PCM), and works out
// from the sound what the furnace is doing (see detector.h) and from the picture
// whether the ignitor glows (see glow.h).
// The microphone is the master clock: every 200 ms of audio is stored with one
// video frame, so sound and picture cannot drift apart.
//
// Monitoring only. This must never control the furnace.

#include <Arduino.h>
#include <ArduinoOTA.h>
#include <ESPmDNS.h>
#include <ESP_I2S.h>
#include <Preferences.h>
#include <PubSubClient.h>
#include <SD.h>
#include <SPI.h>
#include <WebServer.h>
#include <WiFi.h>
#include <WiFiMulti.h>
#include <esp_camera.h>
#include <img_converters.h>
#include <sys/time.h>
#include <math.h>
#include "detector.h"
#include "glow.h"
#include "page.h"
#include "secrets.h"

// ---- Settings ---------------------------------------------------------------
static const char *HOSTNAME = "furnace-cam";
static const char *MQTT_HOST = "192.168.0.49";
static const uint32_t MQTT_INTERVAL_MS = 10000;
static const char *TIMEZONE = "CST6CDT,M3.2.0,M11.1.0";
static const char *DIR_PATH = "/furnace";  // only files in here are ever deleted
static const uint32_t SAMPLE_RATE = 16000;
static const uint32_t FPS = 5;
static const uint32_t SEGMENT_SECONDS = 300;
static const uint64_t MIN_FREE_BYTES = 1024ULL * 1024 * 1024;
static const uint16_t WIDTH = 640, HEIGHT = 480;

static const uint32_t BLOCK_SAMPLES = SAMPLE_RATE / FPS;
static const uint32_t AUDIO_BYTES = BLOCK_SAMPLES * 2;
static const uint32_t SEGMENT_BLOCKS = SEGMENT_SECONDS * FPS;
static const int QUEUE_BLOCKS = 60;  // 12 s of slack for slow SD writes

// ---- Pins (XIAO ESP32S3 Sense) ----------------------------------------------
// GPIO21 is both the SD chip select and the user LED, so the LED is unusable.
static const int SD_CS = 21, SD_SCK = 7, SD_MISO = 8, SD_MOSI = 9;
static const int MIC_CLK = 42, MIC_DATA = 41;

// ---- Shared state -----------------------------------------------------------
struct Block {            // one 200 ms slice, already laid out as AVI chunks
  uint8_t *data;
  uint32_t len;
  uint32_t jpegLen;       // 0 = no new frame; players repeat the last one
  int64_t monoMs;         // milliseconds since power-up when the slice began
  double sumSquares;
  uint16_t peak;
};
struct Jpeg { uint8_t *data; uint32_t len; };
struct CamSettings { bool autoExp; int exposure; int gain; bool flip; bool mirror; };

static WebServer server(80);
static WiFiMulti wifiMulti;
static Preferences prefs;
static I2SClass mic;
static QueueHandle_t blockQueue;
static SemaphoreHandle_t frameLock, previewReady, glowReady;
static TaskHandle_t camTaskHandle;
static Jpeg pendingFrame = {nullptr, 0}, previewFrame = {nullptr, 0}, glowFrame = {nullptr, 0};
static CamSettings cam;
static bool camOk = false, micOk = false;

static volatile bool wantRecording = true, wantPreview = false, wantGlow = false, sdOk = false, fileOpen = false;
static volatile uint32_t blocksMade = 0, framesSeen = 0, framesMissing = 0, blocksDropped = 0;
static volatile uint32_t segmentsDone = 0, queueHigh = 0, sdErrors = 0, lastBlockMs = 0, lastFrameMs = 0;
static FurnaceDetector detector;  // only the audio task changes it
static volatile uint8_t heatCall = FurnaceDetector::HEAT_UNKNOWN;
static GlowFinder glow;            // only the glow task changes it
static volatile uint8_t glowSeen = FurnaceDetector::GLOW_UNKNOWN;
static volatile uint32_t glowMs = 0;  // time taken to check one picture
static volatile float lastRms = 0, loudestRms = 0;
static volatile uint64_t freeBytes = 0;
static char currentName[48] = "";

static bool timeIsSet() { return time(nullptr) > 1700000000; }
static int64_t epochMs() {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}
static int64_t monoMs() { return esp_timer_get_time() / 1000; }
// Real time of an earlier moment, or 0 while the clock is still unknown.
static int64_t toEpoch(int64_t mono) { return timeIsSet() ? epochMs() - (monoMs() - mono) : 0; }

// ---- Camera -----------------------------------------------------------------
static void applyCamera() {
  sensor_t *s = esp_camera_sensor_get();
  if (!s) return;
  // Locked settings keep brightness and colour comparable between cycles.
  // White balance off would turn the picture green, so lock it to "sunny".
  s->set_whitebal(s, 1);
  s->set_awb_gain(s, 1);
  s->set_wb_mode(s, cam.autoExp ? 0 : 1);
  s->set_exposure_ctrl(s, cam.autoExp);
  s->set_aec2(s, 0);
  s->set_gain_ctrl(s, cam.autoExp);
  if (!cam.autoExp) {
    s->set_aec_value(s, cam.exposure);
    s->set_agc_gain(s, cam.gain);
  }
  s->set_vflip(s, cam.flip);
  s->set_hmirror(s, cam.mirror);
}

static bool startCamera() {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0;
  c.ledc_timer = LEDC_TIMER_0;
  c.pin_pwdn = -1;
  c.pin_reset = -1;
  c.pin_xclk = 10;
  c.pin_sccb_sda = 40;
  c.pin_sccb_scl = 39;
  c.pin_d7 = 48;
  c.pin_d6 = 11;
  c.pin_d5 = 12;
  c.pin_d4 = 14;
  c.pin_d3 = 16;
  c.pin_d2 = 18;
  c.pin_d1 = 17;
  c.pin_d0 = 15;
  c.pin_vsync = 38;
  c.pin_href = 47;
  c.pin_pclk = 13;
  c.xclk_freq_hz = 20000000;
  c.pixel_format = PIXFORMAT_JPEG;
  c.frame_size = FRAMESIZE_VGA;
  c.jpeg_quality = 10;
  c.fb_count = 2;
  c.fb_location = CAMERA_FB_IN_PSRAM;
  c.grab_mode = CAMERA_GRAB_LATEST;
  esp_err_t err = esp_camera_init(&c);
  if (err != ESP_OK) {
    Serial.printf("Camera failed: 0x%x\n", err);
    return false;
  }
  applyCamera();
  return true;
}

static Jpeg copyFrame(const camera_fb_t *fb) {
  Jpeg j = {(uint8_t *)ps_malloc(fb->len), (uint32_t)fb->len};
  if (j.data) memcpy(j.data, fb->buf, fb->len);
  else j.len = 0;
  return j;
}

// Takes one frame each time the audio task starts a new block.
static void camTask(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) continue;
    Jpeg j = copyFrame(fb);
    Jpeg p = {nullptr, 0}, g = {nullptr, 0};
    if (wantPreview) p = copyFrame(fb);
    if (wantGlow) g = copyFrame(fb);
    esp_camera_fb_return(fb);
    framesSeen++;
    lastFrameMs = millis();
    xSemaphoreTake(frameLock, portMAX_DELAY);
    free(pendingFrame.data);
    pendingFrame = j;
    if (p.data) {
      free(previewFrame.data);
      previewFrame = p;
      wantPreview = false;
      xSemaphoreGive(previewReady);
    }
    if (g.data) {
      free(glowFrame.data);
      glowFrame = g;
      wantGlow = false;
      xSemaphoreGive(glowReady);
    }
    xSemaphoreGive(frameLock);
  }
}

// Looks for the ignitor's glow once a second while the inducer runs. The rest of
// the time it only measures every 10 s, so the web page shows it is working.
static void glowTask(void *) {
  uint8_t *pixels = (uint8_t *)ps_malloc(WIDTH * HEIGHT * 3);
  if (!pixels) vTaskDelete(nullptr);
  uint32_t lastCheck = 0;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(200));
    bool igniting = detector.stage == FurnaceDetector::INDUCER || detector.stage == FurnaceDetector::NO_FLAME;
    if (!igniting) {
      glow.reset();
      glowSeen = FurnaceDetector::GLOW_UNKNOWN;
    }
    if (millis() - lastCheck < (igniting ? 1000 : 10000)) continue;
    lastCheck = millis();
    xSemaphoreTake(glowReady, 0);
    wantGlow = true;
    bool ok = xSemaphoreTake(glowReady, pdMS_TO_TICKS(2000)) == pdTRUE;
    xSemaphoreTake(frameLock, portMAX_DELAY);
    Jpeg j = glowFrame;
    glowFrame = {nullptr, 0};
    xSemaphoreGive(frameLock);
    uint32_t start = millis();
    ok = ok && j.data && fmt2rgb888(j.data, j.len, PIXFORMAT_JPEG, pixels);
    free(j.data);
    if (!ok) {
      glow.reset();
      glowSeen = FurnaceDetector::GLOW_UNKNOWN;
      continue;
    }
    glow.measure(pixels, WIDTH * HEIGHT);
    glowMs = millis() - start;
    if (!igniting) continue;
    glow.judge();
    if (glow.ready) glowSeen = glow.glowing ? FurnaceDetector::GLOW_YES : FurnaceDetector::GLOW_NO;
  }
}

// ---- Audio (master clock) ---------------------------------------------------
static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

static void audioTask(void *) {
  static int16_t samples[BLOCK_SAMPLES];
  for (;;) {
    int64_t startMs = monoMs();
    if (camOk) xTaskNotifyGive(camTaskHandle);
    size_t got = 0;
    while (got < AUDIO_BYTES) {
      size_t n = mic.readBytes((char *)samples + got, AUDIO_BYTES - got);
      if (!n) vTaskDelay(1);
      got += n;
    }
    // Remove the microphone's constant offset (high-pass at about 5 Hz).
    static float offset = samples[0];
    double squares = 0, peak = 0;
    for (uint32_t i = 0; i < BLOCK_SAMPLES; i++) {
      offset += (samples[i] - offset) * 0.002f;
      float d = constrain(samples[i] - offset, -32768.0f, 32767.0f);
      samples[i] = (int16_t)lroundf(d);
      squares += d * d;
      if (fabs(d) > peak) peak = fabs(d);
    }
    lastRms = sqrt(squares / BLOCK_SAMPLES);
    if (lastRms > loudestRms) loudestRms = lastRms;
    detector.addBlock(samples, BLOCK_SAMPLES, (FurnaceDetector::Heat)heatCall,
                      (FurnaceDetector::Glow)glowSeen);
    blocksMade++;
    lastBlockMs = millis();

    xSemaphoreTake(frameLock, portMAX_DELAY);
    Jpeg j = pendingFrame;
    pendingFrame = {nullptr, 0};
    xSemaphoreGive(frameLock);

    if (wantRecording && sdOk) {
      uint32_t padded = (j.len + 1) & ~1u;
      Block b = {};
      b.len = 8 + padded + 8 + AUDIO_BYTES;
      b.data = (uint8_t *)ps_malloc(b.len);
      if (b.data) {
        b.jpegLen = j.len;
        b.monoMs = startMs;
        b.sumSquares = squares;
        b.peak = (uint16_t)min(peak, 65535.0);
        uint8_t *p = b.data;
        memcpy(p, "00dc", 4);
        put32(p + 4, j.len);
        if (j.len) memcpy(p + 8, j.data, j.len);
        if (padded != j.len) p[8 + j.len] = 0;
        p += 8 + padded;
        memcpy(p, "01wb", 4);
        put32(p + 4, AUDIO_BYTES);
        memcpy(p + 8, samples, AUDIO_BYTES);
        if (!j.len) framesMissing++;
        if (xQueueSend(blockQueue, &b, 0) != pdTRUE) {
          free(b.data);
          blocksDropped++;
        }
        uint32_t depth = uxQueueMessagesWaiting(blockQueue);
        if (depth > queueHigh) queueHigh = depth;
      } else {
        blocksDropped++;
      }
    }
    free(j.data);
  }
}

// ---- AVI file ---------------------------------------------------------------
struct IndexEntry { uint32_t id, flags, offset, size; };
static IndexEntry *indexTable;  // SEGMENT_BLOCKS * 2 entries, in PSRAM
static uint32_t indexCount;
static File avi, csv;
static uint32_t segBlocks, moviBytes, maxChunk;
static uint32_t segNumber;
static int64_t segStartMono;
static bool segUntimed;  // opened before the clock was set

struct Out {
  uint8_t b[512];
  uint32_t n = 0;
  void tag(const char *t) { memcpy(b + n, t, 4); n += 4; }
  void u32(uint32_t v) { memcpy(b + n, &v, 4); n += 4; }
  void u16(uint16_t v) { memcpy(b + n, &v, 2); n += 2; }
};

static bool writeHeader(uint32_t frames, uint32_t idxBytes) {
  Out o;
  o.tag("RIFF"); uint32_t riffAt = o.n; o.u32(0); o.tag("AVI ");
  o.tag("LIST"); uint32_t hdrlAt = o.n; o.u32(0); o.tag("hdrl");
  o.tag("avih"); o.u32(56);
  o.u32(1000000 / FPS); o.u32(0); o.u32(0); o.u32(0x10);  // 0x10 = has index
  o.u32(frames); o.u32(0); o.u32(2); o.u32(maxChunk); o.u32(WIDTH); o.u32(HEIGHT);
  for (int i = 0; i < 4; i++) o.u32(0);

  o.tag("LIST"); uint32_t vAt = o.n; o.u32(0); o.tag("strl");
  o.tag("strh"); o.u32(56); o.tag("vids"); o.tag("MJPG");
  o.u32(0); o.u32(0); o.u32(0); o.u32(1); o.u32(FPS); o.u32(0); o.u32(frames);
  o.u32(maxChunk); o.u32(0xFFFFFFFF); o.u32(0);
  o.u16(0); o.u16(0); o.u16(WIDTH); o.u16(HEIGHT);
  o.tag("strf"); o.u32(40); o.u32(40); o.u32(WIDTH); o.u32(HEIGHT);
  o.u16(1); o.u16(24); o.tag("MJPG"); o.u32(WIDTH * HEIGHT * 3);
  for (int i = 0; i < 4; i++) o.u32(0);
  put32(o.b + vAt, o.n - vAt - 4);

  o.tag("LIST"); uint32_t aAt = o.n; o.u32(0); o.tag("strl");
  o.tag("strh"); o.u32(56); o.tag("auds"); o.u32(0);
  o.u32(0); o.u32(0); o.u32(0); o.u32(1); o.u32(SAMPLE_RATE); o.u32(0);
  o.u32(frames * BLOCK_SAMPLES); o.u32(AUDIO_BYTES); o.u32(0xFFFFFFFF); o.u32(2);
  for (int i = 0; i < 4; i++) o.u16(0);
  o.tag("strf"); o.u32(16); o.u16(1); o.u16(1); o.u32(SAMPLE_RATE);
  o.u32(SAMPLE_RATE * 2); o.u16(2); o.u16(16);
  put32(o.b + aAt, o.n - aAt - 4);
  put32(o.b + hdrlAt, o.n - hdrlAt - 4);

  o.tag("LIST"); o.u32(4 + moviBytes); o.tag("movi");
  put32(o.b + riffAt, o.n - 8 + moviBytes + idxBytes);
  return avi.write(o.b, o.n) == o.n;
}

// Names start with an ever-increasing number, so the lowest is the oldest even
// if the clock was not set yet.
static bool deleteOldest() {
  File dir = SD.open(DIR_PATH);
  if (!dir) return false;
  String oldest;
  for (;;) {
    bool isDir = false;
    String path = dir.getNextFileName(&isDir);
    if (!path.length()) break;
    String name = path.substring(path.lastIndexOf('/') + 1);
    if (isDir || !name.startsWith("seg") || !name.endsWith(".avi")) continue;
    if (!oldest.length() || name < oldest) oldest = name;
  }
  dir.close();
  if (!oldest.length()) return false;
  String base = String(DIR_PATH) + "/" + oldest.substring(0, oldest.length() - 4);
  Serial.printf("Card nearly full, deleting %s\n", oldest.c_str());
  SD.remove(base + ".csv");
  return SD.remove(base + ".avi");
}

static void updateFree() { freeBytes = SD.totalBytes() - SD.usedBytes(); }

static void segmentName(char *out, size_t size) {
  char stamp[24] = "notime";
  if (timeIsSet()) {
    time_t t = toEpoch(segStartMono) / 1000;
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);
  }
  snprintf(out, size, "seg%06u_%s", (unsigned)segNumber, stamp);
}

static bool openSegment(int64_t startMono) {
  updateFree();
  while (freeBytes < MIN_FREE_BYTES) {
    if (!deleteOldest()) break;
    updateFree();
  }
  if (freeBytes < 100ULL * 1024 * 1024) {
    Serial.println("Card is full of other files; not recording");
    return false;
  }
  segNumber = prefs.getUInt("seq", 0) + 1;
  prefs.putUInt("seq", segNumber);
  segStartMono = startMono;
  segUntimed = !timeIsSet();
  char name[48], path[80];
  segmentName(name, sizeof name);
  snprintf(path, sizeof path, "%s/%s.avi", DIR_PATH, name);
  avi = SD.open(path, FILE_WRITE);
  snprintf(path, sizeof path, "%s/%s.csv", DIR_PATH, name);
  csv = SD.open(path, FILE_WRITE);
  segBlocks = moviBytes = indexCount = 0;
  maxChunk = 65536;
  if (!avi || !csv || !writeHeader(SEGMENT_BLOCKS, 0)) return false;
  csv.print("epoch_ms,offset_ms,rms,peak,jpeg_bytes\n");
  strlcpy(currentName, name, sizeof currentName);
  fileOpen = true;
  Serial.printf("Recording %s\n", name);
  return true;
}

// The clock arrived after this recording began: give the closed files their real
// date and fill in the timestamps of the rows written before it was known.
static bool dateSegment() {
  char name[48];
  segmentName(name, sizeof name);
  String oldBase = String(DIR_PATH) + "/" + currentName, newBase = String(DIR_PATH) + "/" + name;
  File in = SD.open(oldBase + ".csv"), out = SD.open(newBase + ".csv", FILE_WRITE);
  if (!in || !out) return false;
  bool ok = true;
  while (ok && in.available()) {
    String line = in.readStringUntil('\n');
    int comma = line.indexOf(',');
    if (line.startsWith("0,")) {
      int64_t at = toEpoch(segStartMono) + line.substring(comma + 1).toInt();
      line = String((long long)at) + line.substring(comma);
    }
    line += '\n';
    ok = out.print(line) == line.length();
  }
  in.close();
  out.close();
  if (!ok || !SD.rename(oldBase + ".avi", newBase + ".avi")) {
    SD.remove(newBase + ".csv");
    return false;
  }
  SD.remove(oldBase + ".csv");
  Serial.printf("Dated %s\n", name);
  return true;
}

static bool closeSegment() {
  if (!fileOpen) return true;
  uint32_t idxBytes = indexCount * sizeof(IndexEntry);
  uint8_t head[8];
  memcpy(head, "idx1", 4);
  put32(head + 4, idxBytes);
  bool ok = avi.write(head, 8) == 8 && avi.write((uint8_t *)indexTable, idxBytes) == idxBytes;
  ok = ok && avi.seek(0) && writeHeader(segBlocks, 8 + idxBytes);
  avi.close();
  csv.close();
  if (ok && segUntimed && timeIsSet() && !dateSegment()) Serial.println("Could not date the recording");
  fileOpen = false;
  if (ok) segmentsDone++;
  return ok;
}

static bool writeBlock(const Block &b) {
  static double squares;
  static uint32_t peak, biggest;
  if (avi.write(b.data, b.len) != b.len) return false;
  uint32_t videoSpan = 8 + ((b.jpegLen + 1) & ~1u);
  memcpy(&indexTable[indexCount].id, "00dc", 4);
  indexTable[indexCount].flags = b.jpegLen ? 0x10 : 0;
  indexTable[indexCount].offset = 4 + moviBytes;
  indexTable[indexCount++].size = b.jpegLen;
  memcpy(&indexTable[indexCount].id, "01wb", 4);
  indexTable[indexCount].flags = 0x10;
  indexTable[indexCount].offset = 4 + moviBytes + videoSpan;
  indexTable[indexCount++].size = AUDIO_BYTES;
  moviBytes += b.len;
  maxChunk = max(maxChunk, b.jpegLen);

  if (segBlocks % FPS == 0) { squares = 0; peak = 0; biggest = 0; }
  squares += b.sumSquares;
  peak = max(peak, (uint32_t)b.peak);
  biggest = max(biggest, b.jpegLen);
  segBlocks++;
  if (segBlocks % FPS == 0) {
    csv.printf("%lld,%u,%.1f,%u,%u\n", (long long)toEpoch(b.monoMs), (unsigned)((segBlocks - 1) * 1000 / FPS),
               sqrt(squares / SAMPLE_RATE), (unsigned)peak, (unsigned)biggest);
  }
  if (segBlocks % (FPS * 5) == 0) {  // lose at most ~5 s if power is cut
    avi.flush();
    csv.flush();
  }
  return true;
}

static bool mountCard() {
  SD.end();
  if (!SD.begin(SD_CS, SPI, 20000000, "/sd", 8)) return false;
  if (SD.cardType() == CARD_NONE) return false;
  if (!SD.exists(DIR_PATH) && !SD.mkdir(DIR_PATH)) return false;
  updateFree();
  return true;
}

static void sdFailed(const char *what) {
  sdErrors++;
  Serial.printf("SD error: %s\n", what);
  avi.close();
  csv.close();
  fileOpen = false;
  sdOk = false;
}

static void writerTask(void *) {
  uint32_t lastMount = 0;
  for (;;) {
    if (!sdOk && (!lastMount || millis() - lastMount > 5000)) {
      sdOk = mountCard();
      lastMount = millis();
      Serial.println(sdOk ? "SD card ready" : "No usable SD card (needs FAT32)");
    }
    Block b;
    if (xQueueReceive(blockQueue, &b, pdMS_TO_TICKS(200)) == pdTRUE) {
      if (sdOk) {
        if (!fileOpen && !openSegment(b.monoMs)) sdFailed("cannot start a recording");
        else if (!writeBlock(b)) sdFailed("write failed");
        else if (segBlocks >= SEGMENT_BLOCKS && !closeSegment()) sdFailed("cannot finish the recording");
      }
      free(b.data);
    } else if (!wantRecording && fileOpen) {
      if (!closeSegment()) sdFailed("cannot finish the recording");
      else Serial.println("Recording stopped");
    }
  }
}

// ---- Web page ---------------------------------------------------------------
static bool allowed() {
  if (!strlen(WEB_PASSWORD) || server.authenticate("furnace", WEB_PASSWORD)) return true;
  server.requestAuthentication();
  return false;
}

static void handleStatus() {
  if (!allowed()) return;
  char when[24] = "not set";
  if (timeIsSet()) {
    time_t t = time(nullptr);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &tm);
  }
  sensor_t *s = camOk ? esp_camera_sensor_get() : nullptr;
  char out[1300];
  snprintf(out, sizeof out,
           "{\"recording\":%s,\"wanted\":%s,\"file\":\"%s\",\"time\":\"%s\",\"uptime_s\":%lu,"
           "\"camera\":%s,\"sensor\":\"0x%x\",\"mic\":%s,\"sd\":%s,\"free_mb\":%lu,\"segments\":%lu,"
           "\"blocks\":%lu,\"frames\":%lu,\"frames_missing\":%lu,\"blocks_dropped\":%lu,\"queue_high\":%lu,"
           "\"sd_errors\":%lu,\"rms\":%.1f,\"rssi\":%d,\"chip_c\":%.0f,\"heap\":%lu,\"psram\":%lu,"
           "\"auto\":%d,\"exposure\":%d,\"gain\":%d,\"flip\":%d,\"mirror\":%d,"
           "\"stage\":\"%s\",\"problem\":%s,\"event\":\"%s\",\"level_db\":%.1f,\"quiet_db\":%.1f,\"heat_call\":%d,"
           "\"glowing\":%s,\"orange\":%lu,\"mean_rgb\":[%.1f,%.1f,%.1f],\"glow_ms\":%lu}",
           fileOpen ? "true" : "false", wantRecording ? "true" : "false", fileOpen ? currentName : "", when,
           millis() / 1000, camOk ? "true" : "false", s ? s->id.PID : 0, micOk ? "true" : "false",
           sdOk ? "true" : "false", (unsigned long)(freeBytes / 1048576), (unsigned long)segmentsDone,
           (unsigned long)blocksMade, (unsigned long)framesSeen, (unsigned long)framesMissing,
           (unsigned long)blocksDropped, (unsigned long)queueHigh, (unsigned long)sdErrors, (float)lastRms,
           WiFi.RSSI(), temperatureRead(), (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getFreePsram(),
           cam.autoExp, cam.exposure, cam.gain, cam.flip, cam.mirror, FurnaceDetector::stageName(detector.stage),
           detector.problem ? "true" : "false", detector.lastEvent, detector.level,
           isnan(detector.floorDb) ? 0.0f : detector.floorDb, heatCall,
           detector.glowing ? "true" : "false", (unsigned long)glow.orange, glow.meanR, glow.meanG, glow.meanB,
           (unsigned long)glowMs);
  server.send(200, "application/json", out);
}

// The caller frees the result; data is null if the camera gave nothing.
static Jpeg takePreview() {
  xSemaphoreTake(previewReady, 0);
  wantPreview = true;
  if (xSemaphoreTake(previewReady, pdMS_TO_TICKS(2000)) != pdTRUE) return {nullptr, 0};
  xSemaphoreTake(frameLock, portMAX_DELAY);
  Jpeg j = previewFrame;
  previewFrame = {nullptr, 0};
  xSemaphoreGive(frameLock);
  return j;
}

static void handleJpg() {
  if (!allowed()) return;
  Jpeg j = takePreview();
  if (!j.data) {
    server.send(503, "text/plain", "No camera frame");
    return;
  }
  server.sendHeader("Cache-Control", "no-store");
  server.setContentLength(j.len);
  server.send(200, "image/jpeg", "");
  server.client().write(j.data, j.len);
  free(j.data);
}

static void handleSet() {
  if (!allowed()) return;
  if (server.hasArg("auto")) cam.autoExp = server.arg("auto") == "1";
  if (server.hasArg("exposure")) cam.exposure = constrain((int)server.arg("exposure").toInt(), 0, 1200);
  if (server.hasArg("gain")) cam.gain = constrain((int)server.arg("gain").toInt(), 0, 30);
  if (server.hasArg("flip")) cam.flip = server.arg("flip") == "1";
  if (server.hasArg("mirror")) cam.mirror = server.arg("mirror") == "1";
  prefs.putBool("auto", cam.autoExp);
  prefs.putInt("exposure", cam.exposure);
  prefs.putInt("gain", cam.gain);
  prefs.putBool("flip", cam.flip);
  prefs.putBool("mirror", cam.mirror);
  if (camOk) applyCamera();
  server.send(200, "text/plain", "ok");
}

static void handleRecord() {
  if (!allowed()) return;
  wantRecording = server.arg("on") == "1";
  // Wait for the file to be closed, so "stopped" means the card can come out.
  for (int i = 0; !wantRecording && fileOpen && i < 100; i++) delay(100);
  server.send(200, "text/plain", !wantRecording && fileOpen ? "still closing" : "ok");
}

static void handleFiles() {
  if (!allowed()) return;
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "application/json", "");
  server.sendContent("[");
  File dir = sdOk ? SD.open(DIR_PATH) : File();
  bool first = true;
  while (dir) {
    bool isDir = false;
    String path = dir.getNextFileName(&isDir);
    if (!path.length()) break;
    if (isDir) continue;
    server.sendContent(String(first ? "\"" : ",\"") + path.substring(path.lastIndexOf('/') + 1) + "\"");
    first = false;
  }
  server.sendContent("]");
  server.sendContent("");
}

static void handleDownload() {
  if (!allowed()) return;
  String name = server.arg("f");
  if (!name.startsWith("seg") || name.indexOf('/') >= 0 || name.indexOf("..") >= 0) {
    server.send(400, "text/plain", "Bad name");
    return;
  }
  File f = sdOk ? SD.open(String(DIR_PATH) + "/" + name) : File();
  if (!f) {
    server.send(404, "text/plain", "Not found");
    return;
  }
  server.sendHeader("Content-Disposition", "attachment; filename=\"" + name + "\"");
  server.setContentLength(f.size());
  server.send(200, name.endsWith(".csv") ? "text/csv" : "video/x-msvideo", "");
  static uint8_t buf[16384];
  for (size_t left = f.size(); left;) {
    size_t n = f.read(buf, min(left, sizeof buf));
    if (!n || server.client().write(buf, n) != n) break;
    left -= n;
  }
  f.close();
}

// ---- Home Assistant (MQTT discovery) -----------------------------------------
static WiFiClient mqttSocket;
static PubSubClient mqtt(mqttSocket);

static const char DISCOVERY[] = R"JSON({
"dev":{"ids":"furnace_cam","name":"Furnace recorder","mf":"Seeed Studio","mdl":"XIAO ESP32S3 Sense",
"sa":"Utility Room","cu":"http://furnace-cam.local"},
"o":{"name":"furnace-recorder"},"avty_t":"furnace_cam/online","stat_t":"furnace_cam/state","cmps":{
"view":{"p":"camera","name":"View","uniq_id":"furnace_cam_view","t":"furnace_cam/image"},
"recording":{"p":"switch","name":"Recording","uniq_id":"furnace_cam_recording","cmd_t":"furnace_cam/record",
"val_tpl":"{{value_json.recording}}","ic":"mdi:record-rec"},
"stage":{"p":"sensor","name":"Furnace stage","uniq_id":"furnace_cam_stage","val_tpl":"{{value_json.stage}}",
"dev_cla":"enum","ops":["Off","Inducer running","Burners on","Cooling down","No flame","Other noise"],"ic":"mdi:hvac"},
"glow":{"p":"binary_sensor","name":"Ignitor glow","uniq_id":"furnace_cam_glow","val_tpl":"{{value_json.glow}}",
"ic":"mdi:fire-circle"},
"problem":{"p":"binary_sensor","name":"Ignition problem","uniq_id":"furnace_cam_problem","dev_cla":"problem",
"val_tpl":"{{value_json.problem}}"},
"event":{"p":"sensor","name":"Last furnace event","uniq_id":"furnace_cam_event","val_tpl":"{{value_json.event}}",
"ic":"mdi:message-text-clock"},
"burn":{"p":"sensor","name":"Last burn","uniq_id":"furnace_cam_burn","val_tpl":"{{value_json.burn_min}}",
"dev_cla":"duration","unit_of_meas":"min"},
"failed":{"p":"sensor","name":"Failed ignitions","uniq_id":"furnace_cam_failed","val_tpl":"{{value_json.failed}}",
"stat_cla":"total_increasing","ic":"mdi:fire-off"},
"losses":{"p":"sensor","name":"Flame losses","uniq_id":"furnace_cam_losses","val_tpl":"{{value_json.losses}}",
"stat_cla":"total_increasing","ic":"mdi:fire-alert"},
"sound":{"p":"sensor","name":"Sound level","uniq_id":"furnace_cam_sound","val_tpl":"{{value_json.sound}}",
"stat_cla":"measurement","ic":"mdi:volume-high"},
"card":{"p":"binary_sensor","name":"SD card","uniq_id":"furnace_cam_card","dev_cla":"problem",
"val_tpl":"{{value_json.card_problem}}","ent_cat":"diagnostic"},
"free":{"p":"sensor","name":"Card free","uniq_id":"furnace_cam_free","val_tpl":"{{value_json.free_gb}}",
"dev_cla":"data_size","unit_of_meas":"GB","ent_cat":"diagnostic"},
"lost":{"p":"sensor","name":"Lost blocks","uniq_id":"furnace_cam_lost","val_tpl":"{{value_json.lost}}",
"ent_cat":"diagnostic","ic":"mdi:alert-circle-outline"},
"chip":{"p":"sensor","name":"Chip temperature","uniq_id":"furnace_cam_chip","val_tpl":"{{value_json.chip_c}}",
"dev_cla":"temperature","unit_of_meas":"\u00b0C","stat_cla":"measurement","ent_cat":"diagnostic"},
"rssi":{"p":"sensor","name":"Wi-Fi signal","uniq_id":"furnace_cam_rssi","val_tpl":"{{value_json.rssi}}",
"dev_cla":"signal_strength","unit_of_meas":"dBm","stat_cla":"measurement","ent_cat":"diagnostic"}
}})JSON";

static void publishState() {
  char out[700];
  snprintf(out, sizeof out,
           "{\"recording\":\"%s\",\"sound\":%.0f,\"card_problem\":\"%s\",\"free_gb\":%.1f,\"lost\":%lu,"
           "\"chip_c\":%.0f,\"rssi\":%d,\"stage\":\"%s\",\"problem\":\"%s\",\"event\":\"%s\","
           "\"burn_min\":%.1f,\"failed\":%lu,\"losses\":%lu,\"glow\":\"%s\"}",
           wantRecording ? "ON" : "OFF", (float)loudestRms, sdOk ? "OFF" : "ON", freeBytes / 1e9,
           (unsigned long)blocksDropped, temperatureRead(), WiFi.RSSI(), FurnaceDetector::stageName(detector.stage),
           detector.problem ? "ON" : "OFF", detector.lastEvent, detector.lastBurnSeconds / 60,
           (unsigned long)detector.failedIgnitions, (unsigned long)detector.flameLosses,
           detector.glowing ? "ON" : "OFF");
  loudestRms = 0;
  mqtt.publish("furnace_cam/state", out, true);
}

static void onMqtt(char *topic, uint8_t *payload, unsigned int len) {
  auto is = [&](const char *text) { return len == strlen(text) && !memcmp(payload, text, len); };
  if (!strcmp(topic, "furnace_cam/heat_call")) {
    heatCall = is("called") ? FurnaceDetector::HEAT_CALLED
               : is("idle") ? FurnaceDetector::HEAT_IDLE
                            : FurnaceDetector::HEAT_UNKNOWN;
    return;
  }
  if (is("ON")) wantRecording = true;
  else if (is("OFF")) wantRecording = false;
  publishState();
}

static void handleMqtt() {
  static uint32_t lastTry = 0, lastSend = 0;
  if (!WiFi.isConnected()) return;
  if (!mqtt.connected()) {
    heatCall = FurnaceDetector::HEAT_UNKNOWN;
    if (lastTry && millis() - lastTry < 15000) return;
    lastTry = millis();
    if (!mqtt.connect("furnace-cam", nullptr, nullptr, "furnace_cam/online", 0, true, "offline")) return;
    mqtt.publish("homeassistant/device/furnace_cam/config", DISCOVERY, true);
    mqtt.publish("furnace_cam/online", "online", true);
    mqtt.subscribe("furnace_cam/record");
    mqtt.subscribe("furnace_cam/heat_call");  // Home Assistant sends "called" or "idle"
    lastSend = millis() - MQTT_INTERVAL_MS;
  }
  mqtt.loop();
  static uint32_t seenChanges = 0;
  if (detector.changes != seenChanges) {
    seenChanges = detector.changes;
    publishState();
  }
  if (millis() - lastSend < MQTT_INTERVAL_MS) return;
  lastSend = millis();
  publishState();
  if (!camOk) return;
  Jpeg j = takePreview();
  if (j.data && mqtt.beginPublish("furnace_cam/image", j.len, false)) {
    mqtt.write(j.data, j.len);
    mqtt.endPublish();
  }
  free(j.data);
}

// ---- Startup ----------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);  // never stall when no computer is listening
  delay(500);
  Serial.println("\nFurnace recorder starting");

  prefs.begin("furnace", false);
  cam.autoExp = prefs.getBool("auto", false);
  cam.exposure = prefs.getInt("exposure", 300);
  cam.gain = prefs.getInt("gain", 2);
  cam.flip = prefs.getBool("flip", false);
  cam.mirror = prefs.getBool("mirror", false);

  if (!psramFound()) {
    Serial.println("PSRAM not found: build with PSRAM=opi");
    for (;;) delay(1000);
  }
  indexTable = (IndexEntry *)ps_malloc(SEGMENT_BLOCKS * 2 * sizeof(IndexEntry));
  blockQueue = xQueueCreate(QUEUE_BLOCKS, sizeof(Block));
  frameLock = xSemaphoreCreateMutex();
  previewReady = xSemaphoreCreateBinary();
  glowReady = xSemaphoreCreateBinary();

  SPI.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  camOk = startCamera();
  mic.setPinsPdmRx(MIC_CLK, MIC_DATA);
  micOk = mic.begin(I2S_MODE_PDM_RX, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
  Serial.printf("Camera %s, microphone %s\n", camOk ? "ok" : "FAILED", micOk ? "ok" : "FAILED");

  WiFi.mode(WIFI_STA);
  WiFi.setHostname(HOSTNAME);
  WiFi.setSleep(false);
  for (auto &n : WIFI_NETWORKS) wifiMulti.addAP(n.ssid, n.password);
  for (uint32_t t = millis(); millis() - t < 20000 && wifiMulti.run(8000) != WL_CONNECTED;) delay(200);
  // Ask for the time only once Wi-Fi is up: a request sent earlier fails and is
  // not retried for 15 s. Then wait a moment so the first file gets a real date.
  configTzTime(TIMEZONE, "192.168.0.1", "pool.ntp.org");
  for (uint32_t t = millis(); WiFi.isConnected() && !timeIsSet() && millis() - t < 8000;) delay(100);
  Serial.printf("Wi-Fi %s, address %s, clock %s\n", WiFi.isConnected() ? "connected" : "not connected",
                WiFi.localIP().toString().c_str(), timeIsSet() ? "set" : "not set");

  if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", 80);
  server.on("/", HTTP_GET, [] { if (allowed()) server.send_P(200, "text/html", PAGE_HTML); });
  server.on("/status", HTTP_GET, handleStatus);
  server.on("/jpg", HTTP_GET, handleJpg);
  server.on("/files", HTTP_GET, handleFiles);
  server.on("/dl", HTTP_GET, handleDownload);
  server.on("/set", HTTP_POST, handleSet);
  server.on("/record", HTTP_POST, handleRecord);
  server.begin();

  if (strlen(WEB_PASSWORD)) {  // no password, no over-the-air updates
    ArduinoOTA.setHostname(HOSTNAME);
    ArduinoOTA.setPassword(WEB_PASSWORD);
    ArduinoOTA.setMdnsEnabled(false);
    ArduinoOTA.onStart([] {
      wantRecording = false;
      for (int i = 0; fileOpen && i < 100; i++) delay(100);
    });
    ArduinoOTA.onError([](ota_error_t) { wantRecording = true; });
    ArduinoOTA.begin();
  }

  mqtt.setServer(MQTT_HOST, 1883);
  mqtt.setBufferSize(4096);  // the discovery message is about 3 KB
  mqtt.setSocketTimeout(3);
  mqtt.setCallback(onMqtt);

  lastBlockMs = lastFrameMs = millis();
  xTaskCreatePinnedToCore(camTask, "cam", 4096, nullptr, 5, &camTaskHandle, 0);
  if (camOk) xTaskCreatePinnedToCore(glowTask, "glow", 8192, nullptr, 1, nullptr, 0);
  xTaskCreatePinnedToCore(writerTask, "writer", 8192, nullptr, 3, nullptr, 1);
  if (micOk) xTaskCreatePinnedToCore(audioTask, "audio", 4096, nullptr, 10, nullptr, 1);
}

void loop() {
  server.handleClient();
  ArduinoOTA.handle();
  handleMqtt();

  static uint32_t lastWifi = 0, lastPrint = 0;
  if (!WiFi.isConnected() && millis() - lastWifi > 30000) {
    wifiMulti.run(5000);
    lastWifi = millis();
  }
  if (millis() - lastPrint > 10000) {
    lastPrint = millis();
    Serial.printf("rec=%d rms=%.0f frames=%lu missing=%lu dropped=%lu queue_high=%lu sd_errors=%lu free=%luMB\n",
                  fileOpen, (float)lastRms, (unsigned long)framesSeen, (unsigned long)framesMissing,
                  (unsigned long)blocksDropped, (unsigned long)queueHigh, (unsigned long)sdErrors,
                  (unsigned long)(freeBytes / 1048576));
  }
  // Unattended for days: restart if the microphone or camera stops delivering.
  uint32_t audioAge = millis() - lastBlockMs, frameAge = millis() - lastFrameMs;
  if ((micOk && audioAge < 0x80000000 && audioAge > 60000) || (camOk && frameAge < 0x80000000 && frameAge > 60000)) {
    Serial.println("Microphone or camera stalled, restarting");
    wantRecording = false;
    for (int i = 0; fileOpen && i < 50; i++) delay(100);
    ESP.restart();
  }
  delay(2);
}
