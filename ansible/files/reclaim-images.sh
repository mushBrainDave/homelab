#!/bin/sh
# Remove image tags that only take up space. Used by update.yml (cleanup).
# Usage: reclaim-images.sh [keep] [dry]   (keep defaults to 2; 'dry' only lists)
#
# Removes:
#   - CI build tags (a 40-hex git sha, e.g. forms:1dfdaf05...), keeping the
#     newest <keep> per repository
#   - old rollback tags (<name>-rollback:<tag>) whose <tag> is not the tag of a
#     running container's image. update-stack.sh keeps exactly one rolling
#     rollback per image under the running tag; anything else is a leftover
#     from a manual upgrade (e.g. frigate-rollback:0.17.2-tensorrt).
# Never removes an image a container (running or stopped) uses, or any other
# tag (e.g. forms:latest). `docker rmi <tag>` only untags when another tag still
# points at the same image.
set -eu
keep=${1:-2}
dry=${2:-}

used_ids=$(docker ps -aq | xargs -r docker inspect -f '{{.Image}}' | sort -u)
running_tags=$(docker ps --format '{{.Image}}' | sed -n 's/.*:\([^:/]*\)$/\1/p' | sort -u)

is_used() { echo "$used_ids" | grep -qx "$1"; }

remove() {  # <ref> <why>
  id=$(docker image inspect -f '{{.Id}}' "$1")
  if is_used "$id"; then
    echo "keep $1 (used by a container)"
    return
  fi
  size=$(docker image inspect -f '{{.Size}}' "$1" | awk '{printf "%.1fG", $1/1e9}')
  if [ "$dry" = dry ]; then
    echo "would remove $1 ($2, $size)"
  else
    docker rmi "$1" >/dev/null && echo "removed $1 ($2, $size)"
  fi
}

# CI sha tags, newest first per repo; skip the newest $keep.
docker image ls --format '{{.CreatedAt}}|{{.Repository}}|{{.Tag}}' |
  grep -E '\|[0-9a-f]{40}$' | sort -r |
  awk -F'|' -v keep="$keep" '{ n[$2]++; if (n[$2] > keep) print $2 ":" $3 }' |
  while read -r ref; do remove "$ref" "old CI build"; done

# Leftover rollback tags.
docker image ls --format '{{.Repository}}:{{.Tag}}' | grep -E '^[^:]+-rollback:' |
  while read -r ref; do
    tag=${ref##*:}
    if echo "$running_tags" | grep -qx "$tag"; then
      echo "keep $ref (current rollback)"
    else
      remove "$ref" "old rollback"
    fi
  done
