#!/usr/bin/env bash
# make_base.sh - build one clean base image per filesystem and populate it.
# Needs root (mount/umount) and: exfatprogs ntfs-3g udftools hfsprogs.
#   sudo apt-get install -y exfatprogs ntfs-3g udftools hfsprogs
# Usage: sudo ./make_base.sh [outdir] [size]
set -euo pipefail
OUT=${1:-base}
SIZE=${2:-32M}
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
TMP=$(mktemp -d)
trap 'umount "$TMP" 2>/dev/null || true; rmdir "$TMP" 2>/dev/null || true' EXIT

populate() {   # $1 = mountpoint
  mkdir -p "$1/dir_a" "$1/dir_b/deep"
  printf 'hello exfat/ntfs/udf/hfs\n' > "$1/a.txt"
  head -c 4096 /dev/urandom > "$1/dir_a/blob.bin"
  head -c 70000 /dev/urandom > "$1/dir_b/deep/big.bin"
  : > "$1/empty"
  ln -s a.txt "$1/link_to_a" 2>/dev/null || true
}

build() {  # $1 = name, $2 = mkfs command, $3 = fs type for mount
  local img="$OUT/$1.img"
  rm -f "$img"
  truncate -s "$SIZE" "$img"
  $2 "$img" >/dev/null
  mount -o loop "$img" "$TMP" -t "$3" 2>/dev/null || mount -t "$3" -o loop "$img" "$TMP"
  populate "$TMP"
  sync
  umount "$TMP"
  echo "built $img ($(stat -c%s "$img") bytes)"
}

build exfat  "mkfs.exfat -L TESTVOL"   exfat
build ntfs3  "mkfs.ntfs -F -Q -L TESTVOL" ntfs3
build udf    "mkfs.udf"                 udf
build hfsplus "mkfs.hfsplus -v TESTVOL" hfsplus
ls -l "$OUT"
