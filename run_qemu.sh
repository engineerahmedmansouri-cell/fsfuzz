#!/usr/bin/env bash
# run_qemu.sh - boot one KASAN kernel per image in QEMU, capture the serial log.
# No root needed (only qemu-system-x86 + busybox-static + cpio).
#   sudo apt-get install -y qemu-system-x86 busybox-static cpio
# Usage: ./run_qemu.sh --kernel kbuild/bzImage --fs exfat --images images/exfat \
#                      --logs logs/exfat [--timeout 90] [--mem 2048] [--limit N]
set -uo pipefail
KERNEL=""; FS=""; IMGDIR=""; LOGS=""; TIMEOUT=90; MEM=2048; LIMIT=0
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
for a in sh mount umount dmesg sleep poweroff cat sed tr mkdir; do ln -sf busybox "$IRD/bin/$a"; done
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
mount -t "$FS" -o ro /dev/vda /mnt
echo "===RC $?"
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
  [ -s "$log" ] && continue            # resumable: skip already-captured images
  timeout -k 10 "$TIMEOUT" qemu-system-x86_64 \
      -m "$MEM" -smp 2 -no-reboot \
      -kernel "$KERNEL" -initrd "$LOGS/initramfs.cpio.gz" \
      -append "console=ttyS0 rdinit=/init loglevel=8 kasan_multi_shot nokaslr panic=1 oops=panic fs=$FS" \
      -drive "file=$img,format=raw,if=virtio,readonly=on" \
      -nographic -monitor none > "$log" 2>&1
  echo "qemu_exit=$?" >> "$log"
  n=$((n+1))
  if [ "$LIMIT" -gt 0 ] && [ "$n" -ge "$LIMIT" ]; then echo "limit reached"; break; fi
done
echo "captured $n logs in $LOGS"
