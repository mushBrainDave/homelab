#!/bin/sh
# Prints why a reboot is needed, or nothing if none is.
# Used by update.yml. Read-only.
#
# - Ubuntu/Debian with update-notifier: /var/run/reboot-required (+ .pkgs).
# - Kernel hosts without it (Proxmox): the running kernel is older than the
#   newest one installed under /boot. LXCs have no /boot kernels, so they skip.

if [ -f /var/run/reboot-required ]; then
  pkgs=$(tr '\n' ' ' < /var/run/reboot-required.pkgs 2>/dev/null)
  echo "reboot-required flag set${pkgs:+ by: $pkgs}"
  exit 0
fi

newest=$(ls -1 /boot/vmlinuz-* 2>/dev/null | sed 's|^/boot/vmlinuz-||' | sort -V | tail -n 1)
running=$(uname -r)
if [ -n "$newest" ] && [ "$newest" != "$running" ]; then
  echo "running kernel $running, newest installed $newest"
fi
exit 0
