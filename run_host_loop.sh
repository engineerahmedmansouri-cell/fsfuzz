#!/usr/bin/env bash
# run_host_loop.sh - fallback: mount each image on the host with a loop device.
# Needs sudo + a host kernel that already has the fs (KASAN only if you booted one).
# Usage: sudo ./run_host_loop.sh --fs exfat --images images/exfat --logs logs/host-exfat
set -uo pipefail
FS=""; IMGDIR=""; LOGS=""; TIMEOUT=60
while [ $# -gt 0 ]; do
  case "$1" in
    --fs) FS=$2; shift 2;;
    --images) IMGDIR=$2; shift 2;;
    --logs) LOGS=$2; shift 2;;
    --timeout) TIMEOUT=$2; shift 2;;
    *) echo "unknown arg $1"; exit 2;;
  esac
done
[ -d "$IMGDIR" ] || { echo "missing image dir"; exit 1; }
mkdir -p "$LOGS"
MNT=$(mktemp -d)
n=0
for img in "$IMGDIR"/*.img; do
  [ -e "$img" ] || continue
  name=$(basename "$img" .img)
  log="$LOGS/$name.log"
  [ -s "$log" ] && continue
  dmesg -c > /dev/null 2>&1
  echo "===BEGIN fs=$FS" > "$log"
  timeout -k 5 "$TIMEOUT" mount -t "$FS" -o ro,loop,nodev,nosuid,noexec "$img" "$MNT" >> "$log" 2>&1
  echo "===RC $?" >> "$log"
  echo "---dmesg---" >> "$log"
  dmesg >> "$log" 2>&1
  umount "$MNT" 2>/dev/null
  echo "===END" >> "$log"
  n=$((n+1))
done
rmdir "$MNT" 2>/dev/null
echo "captured $n logs in $LOGS"
