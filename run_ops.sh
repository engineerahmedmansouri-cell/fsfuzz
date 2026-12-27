#!/usr/bin/env bash
# run_ops.sh - mount each image READ-WRITE in QEMU, run a fixed set of file
# operations on it, capture the serial log. The mutated field is only exercised
# if something actually reads it, so mounting alone is not a test.
#
# Needs (no root): qemu-system-x86 busybox-static cpio
# Usage:
#   ./run_ops.sh --kernel kbuild/bzImage --fs exfat \
#                --images images/exfat --logs logs/exfat-ops [--timeout 120] [--limit N]
set -uo pipefail
KERNEL=""; FS=""; IMGDIR=""; LOGS=""; TIMEOUT=120; MEM=2048; LIMIT=0
while [ $# -gt 0 ]; do
  case "$1" in
    --kernel) KERNEL=$2; shift 2;;
    --fs) FS=$2; shift 2;;
    --images) IMGDIR=$2; shift 2;;
    --logs) LOGS=$2; shift 2;;
    --timeout) TIMEOUT=$2; shift 2;;
    --mem) MEM=$2; shift 2;;
    --limit) LIMIT=$2; shift 2;;
    *) echo "unknown arg $1"; exit 2;;
  esac
done
[ -f "$KERNEL" ] || { echo "missing kernel: $KERNEL"; exit 1; }
[ -d "$IMGDIR" ] || { echo "missing image dir: $IMGDIR"; exit 1; }
mkdir -p "$LOGS"

IRD=$(mktemp -d)
mkdir -p "$IRD/bin" "$IRD/proc" "$IRD/sys" "$IRD/dev" "$IRD/mnt" "$IRD/tmp"
cp "$(command -v busybox)" "$IRD/bin/busybox"
for a in sh mount umount dmesg sleep poweroff cat sed tr mkdir ls find stat \
         head dd sync mv rm rmdir wc touch; do ln -sf busybox "$IRD/bin/$a"; done
cat > "$IRD/init" <<'INIT'
#!/bin/busybox sh
/bin/busybox --install -s /bin
mount -t proc proc /proc
mount -t sysfs sys /sys
mount -t devtmpfs dev /dev
FS=$(tr ' ' '\n' < /proc/cmdline | sed -n 's/^fs=//p')
echo "===BEGIN fs=$FS"
dmesg -n 8
dmesg -c > /dev/null 2>&1
mkdir -p /mnt
mount -t "$FS" /dev/vda /mnt
echo "===MOUNT rc=$?"
if [ -d /mnt ]; then
  echo "===OP ls_root";        ls -la /mnt 2>&1 | head -40
  echo "===OP ls_subdirs";     ls -la /mnt/dir_a /mnt/dir_b /mnt/dir_b/deep 2>&1 | head -40
  echo "===OP find";           find /mnt -maxdepth 3 2>&1 | head -60
  echo "===OP stat";           stat /mnt/a.txt /mnt/dir_a/blob.bin /mnt/dir_b/deep/big.bin 2>&1 | head -40
  echo "===OP cat_small";      cat /mnt/a.txt 2>&1 | head -5
  echo "===OP read_big";       head -c 65536 /mnt/dir_b/deep/big.bin 2>/dev/null | wc -c
  echo "===OP read_tail";      dd if=/mnt/dir_b/deep/big.bin bs=1024 skip=64 count=1 2>/dev/null | wc -c
  echo "===OP symlink";        cat /mnt/link_to_a 2>&1 | head -5
  echo "===OP create";         dd if=/dev/zero of=/mnt/new8k bs=1024 count=8 2>&1 | tail -1; sync
  echo "===OP rename";         mv /mnt/new8k /mnt/new8k2 2>&1; sync
  echo "===OP truncate";       true > /mnt/new8k2 2>&1 || true; sync
  echo "===OP append";         dd if=/dev/zero of=/mnt/new8k2 bs=1024 count=4 2>&1 | tail -1; sync
  echo "===OP readback";       wc -c < /mnt/new8k2 2>&1
  echo "===OP unlink";         rm -f /mnt/new8k2 2>&1; sync
  echo "===OP mkdir";          mkdir /mnt/d 2>&1; sync
  echo "===OP rmdir";          rmdir /mnt/d 2>&1; sync
  echo "===OP truncate_file";  true > /mnt/a.txt 2>&1 || true; sync
  echo "===OP final_sync";     sync
  echo "===OPSDONE"
  umount /mnt 2>&1
  echo "===UMOUNT rc=$?"
fi
echo "---dmesg---"
dmesg
echo "===END"
poweroff -f
INIT
chmod +x "$IRD/init"
( cd "$IRD" && find . | cpio -o -H newc --quiet | gzip -9 ) > "$LOGS/initramfs.cpio.gz"
rm -rf "$IRD"

n=0
for img in "$IMGDIR"/*.img; do
  [ -e "$img" ] || continue
  name=$(basename "$img" .img)
  log="$LOGS/$name.log"
  [ -s "$log" ] && continue
  work=$(mktemp "/tmp/fsops.XXXXXX.img")
  cp "$img" "$work"            # rw run works on a copy; the corpus stays intact
  timeout -k 10 "$TIMEOUT" qemu-system-x86_64 \
      -m "$MEM" -smp 2 -no-reboot \
      -kernel "$KERNEL" -initrd "$LOGS/initramfs.cpio.gz" \
      -append "console=ttyS0 rdinit=/init loglevel=8 kasan_multi_shot nokaslr panic=1 oops=panic fs=$FS" \
      -drive "file=$work,format=raw,if=virtio" \
      -nographic -monitor none > "$log" 2>&1
  echo "qemu_exit=$?" >> "$log"
  rm -f "$work"
  n=$((n+1))
  if [ "$LIMIT" -gt 0 ] && [ "$n" -ge "$LIMIT" ]; then echo "limit reached"; break; fi
done
echo "captured $n logs in $LOGS"
