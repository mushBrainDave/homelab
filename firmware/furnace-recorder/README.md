# Furnace recorder

Firmware for a Seeed XIAO ESP32S3 Sense that records video and sound of the
furnace, so detection thresholds can be based on real cycles. It only records;
it does not detect anything yet, and it must never control the furnace or stand
in for a CO alarm.

## What it does

- Starts recording at power-up and never waits for a trigger.
- Saves 5-minute AVI files to `/furnace` on the card: 640x480 at 5 fps, 16 kHz
  mono sound. Each has a `.csv` with the sound level once per second, which
  makes furnace cycles easy to find.
- Deletes its own oldest recording when less than 1 GB is free. Other files on
  the card are never touched.
- Syncs to the card every 5 seconds, so a power cut costs a few seconds at most.
- Serves a page at <http://furnace-cam.local> for aiming, camera settings,
  stopping, and downloads. User name `furnace`; the password is `WEB_PASSWORD`
  in `secrets.h`. Traffic is plain HTTP, so keep it on the LAN.

## Home Assistant

The board announces itself over MQTT (`192.168.0.49`), so it appears as
**Furnace recorder** in the Utility Room with no setup: a camera view (one still
every 10 seconds), a recording switch, the loudest sound level of the last 10
seconds, and card, chip and Wi-Fi health. The broker has no login, so anything
on the LAN can see that still and use the switch. Sound is never sent.

## Privacy

The microphone hears the whole room, and that sound is on the card.

## Mounting and camera setup

1. Look through the furnace's sight glass **from outside**. Do not drill the
   cabinet, run with the door off, or bypass the door switch. Keep the board and
   its cable away from hot surfaces.
2. Turn on **Auto exposure** to aim, then turn it **off**. Locked settings keep
   brightness and colour comparable from one cycle to the next.
3. Watch one cycle. Lower exposure if the glowing ignitor is a white blob; raise
   it if the blue flame is invisible. Settings survive a restart.
4. Shield the view from room light.
5. Let it run for 5-10 cycles.

Press **Stop recording** before removing the card. Recording starts again at the
next power-up.

## Build and flash

Needs the `esp32` Arduino core (built with 3.3.11) and the PubSubClient library. Copy `secrets.h.example` to
`secrets.h` first. Check the port: other ESP32 boards show up as COM ports too.

```powershell
arduino-cli compile -b esp32:esp32:XIAO_ESP32S3:PSRAM=opi firmware/furnace-recorder
arduino-cli upload -p COM8 -b esp32:esp32:XIAO_ESP32S3:PSRAM=opi firmware/furnace-recorder
```

`PSRAM=opi` is required. Once it is on Wi-Fi it also accepts Arduino
over-the-air updates, using the same password.
