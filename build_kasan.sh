#!/usr/bin/env bash
# build_kasan.sh - build a KASAN + debug-info x86_64 kernel for filesystem fuzzing.
# Needs: gcc make flex bison bc libelf-dev libssl-dev dwarves
#   sudo apt-get install -y build-essential flex bison bc libelf-dev libssl-dev dwarves
# Usage: ./build_kasan.sh [linux-src-dir] [out-dir]
set -euo pipefail
SRC=${1:-linux}
OUT=${2:-kbuild}
[ -f "$SRC/Makefile" ] || { echo "no kernel tree at $SRC"; exit 1; }
mkdir -p "$OUT"
cd "$SRC"

make defconfig
# --- sanitizers + symbols
./scripts/config --disable DEBUG_INFO_NONE
./scripts/config --enable  DEBUG_INFO
./scripts/config --enable  DEBUG_INFO_DWARF5
./scripts/config --enable  KASAN
./scripts/config --enable  KASAN_INLINE
./scripts/config --enable  KASAN_VMALLOC
./scripts/config --enable  KASAN_STACK
./scripts/config --enable  FRAME_POINTER
./scripts/config --enable  DEBUG_KERNEL
./scripts/config --enable  KALLSYMS
./scripts/config --enable  KALLSYMS_ALL
./scripts/config --enable  DEBUG_LIST
./scripts/config --enable  DEBUG_OBJECTS
./scripts/config --enable  SLUB_DEBUG
./scripts/config --enable  UBSAN
./scripts/config --enable  UBSAN_BOUNDS
# --- filesystems under test, built in (no module install needed)
./scripts/config --enable  BLK_DEV_LOOP
./scripts/config --enable  VIRTIO
./scripts/config --enable  VIRTIO_PCI
./scripts/config --enable  VIRTIO_BLK
./scripts/config --enable  SCSI_VIRTIO
./scripts/config --enable  EXFAT_FS
./scripts/config --enable  NTFS3_FS
./scripts/config --enable  NTFS3_LZX_XPRESS
./scripts/config --enable  UDF_FS
./scripts/config --enable  HFSPLUS_FS
./scripts/config --enable  SERIAL_8250
./scripts/config --enable  SERIAL_8250_CONSOLE
./scripts/config --enable  DEVTMPFS
./scripts/config --enable  DEVTMPFS_MOUNT
./scripts/config --enable  PROC_FS
./scripts/config --enable  SYSFS
# --- runtime behaviour we want
./scripts/config --enable  PANIC_ON_OOPS
./scripts/config --enable  MAGIC_SYSRQ
./scripts/config --set-str CMDLINE "console=ttyS0 rdinit=/init loglevel=8 kasan_multi_shot nokaslr"
make olddefconfig

make -j"$(nproc)" bzImage
cp arch/x86/boot/bzImage "$OUT/bzImage"
make kernelrelease > "$OUT/kernelrelease"
{
  echo "built: $(date -u +%FT%TZ)"
  echo "tree:  $(git -C . rev-parse HEAD 2>/dev/null || echo unknown)"
  echo "release: $(cat "$OUT/kernelrelease")"
  echo "gcc: $(gcc --version | head -1)"
  echo "bzImage bytes: $(stat -c%s "$OUT/bzImage")"
} | tee "$OUT/build-info.txt"
grep -E '^CONFIG_(KASAN|DEBUG_INFO|NTFS3_FS|EXFAT_FS|UDF_FS|HFSPLUS_FS|VIRTIO_BLK)=' .config | tee -a "$OUT/build-info.txt"
