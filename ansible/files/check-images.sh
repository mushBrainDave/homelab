#!/bin/sh
# For every image a running container uses, compare the local digest with the
# registry's current digest for the same tag. Pulls nothing, changes nothing.
# Used by update.yml (check). One line per image:
#   <image> current | UPDATE AVAILABLE | local-only | registry-error
# local-only = built here, never pulled (e.g. forms:<sha>), so not checkable.

docker ps --format '{{.Image}}' | sort -u | while read -r img; do
  case "$img" in
    *@sha256:*|sha256:*) echo "$img pinned-by-digest"; continue ;;
  esac
  local_digests=$(docker image inspect -f '{{join .RepoDigests " "}}' "$img" 2>/dev/null)
  if [ -z "$local_digests" ]; then
    echo "$img local-only"
    continue
  fi
  remote=$(docker buildx imagetools inspect "$img" --format '{{json .Manifest.Digest}}' 2>/dev/null | tr -d '"')
  if [ -z "$remote" ]; then
    echo "$img registry-error"
    continue
  fi
  case " $local_digests " in
    *"@$remote "*) echo "$img current" ;;
    *) echo "$img UPDATE AVAILABLE" ;;
  esac
done
