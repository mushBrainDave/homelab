#!/bin/sh
# Update one running compose project: keep the current image under a
# "<name>-rollback:<tag>" tag, pull, recreate, and wait for health checks.
# Usage: update-stack.sh <compose working dir>
# Last line of output is "changed" or "unchanged". Exits non-zero if a
# container ends up unhealthy or not running.
#
# Rollback after a bad update: point the compose file's image: at the
# rollback tag (or `docker tag <name>-rollback:<tag> <image>`) and `up -d`.
set -eu
dir=$1
cd "$dir"

ids_before=$(docker compose ps -q | xargs -r docker inspect -f '{{.Name}} {{.Image}}' | sort)

# One rolling rollback tag per image: the previous rollback (if any) becomes
# dangling and is pruned by the playbook afterwards.
docker compose ps -q | xargs -r docker inspect -f '{{.Config.Image}} {{.Image}}' | sort -u |
while read -r ref id; do
  case "$ref" in *@sha256:*) continue ;; esac
  repo=${ref%:*}; tag=${ref##*:}
  [ "$repo" = "$ref" ] && tag=latest
  name=${repo##*/}
  docker tag "$id" "${name}-rollback:${tag}"
  echo "kept ${ref} as ${name}-rollback:${tag}"
done

docker compose pull --ignore-pull-failures --quiet
docker compose up -d --remove-orphans

# Wait up to 5 minutes for health checks to settle.
i=0
while [ $i -lt 60 ]; do
  states=$(docker compose ps -q | xargs -r docker inspect -f '{{.State.Status}} {{if .State.Health}}{{.State.Health.Status}}{{else}}none{{end}}')
  echo "$states" | grep -q 'starting' || break
  sleep 5; i=$((i + 1))
done
docker compose ps
if echo "$states" | grep -Eq 'unhealthy|exited|dead|restarting|starting'; then
  echo "stack in $dir did not come up healthy" >&2
  exit 1
fi

ids_after=$(docker compose ps -q | xargs -r docker inspect -f '{{.Name}} {{.Image}}' | sort)
if [ "$ids_before" = "$ids_after" ]; then echo unchanged; else echo changed; fi
