# fsfuzz

**A filesystem fuzzer that changes one field at a time, so every crash comes with the field that caused it.**

Random fuzzing changes hundreds of bytes at once. When something breaks you spend more time minimizing the input than understanding the bug. This harness goes the other way: every image differs from the clean base image in exactly one named field, and a manifest records the field, the offset, the original value and the new value. When the kernel complains, the field is already in the filename.

Generation is deterministic. The same base image and the same seed produce byte-identical files, so any result can be reproduced exactly.

## What it found, and what it did not

Run against `fs/exfat` on Linux 7.4 (`a79543c10b20`) built with KASAN:

| | |
| --- | --- |
| Mutated images | 215 (202 single-field, 13 two-field) |
| Fields covered | 52 |
| Images that ran the full 18-operation set | 154 |
| Images rejected cleanly at mount | 61 |
| Memory-safety findings | 0 |
| KASAN / slab / use-after-free / general protection reports | 0 |

154 images reached the end of the operation set with no complaint from the kernel, and 61 were refused at mount because their boot sector no longer described a valid volume. That is a negative result for this scope, not proof that exfat has no bugs. The limits are listed below.

The full output is in `results/`: per-image verdicts, the manifest, and the kernel build info.

## Two things this harness taught us

**A mount is not a test.** The first sweep mounted each image read-only and did nothing else. 178 images, zero complaints. Then it turned out exFAT's mount path only reads the boot sector and the volume label, so every directory-entry and FAT mutation was never used. The operation run exists because the mount run proved nothing.

**The machine type matters.** On QEMU's default machine (`i440fx`) this kernel printed nothing at all, not one line, and exited. Every image looked like `NO_BOOT`. With `-M q35 -cpu max` the same kernel boots normally. Both run scripts pass it now. An infrastructure fault that looks like a clean run is the most dangerous result a fuzzer can produce.

## Requirements

```sh
sudo apt-get install -y build-essential flex bison bc libelf-dev libssl-dev dwarves \
                        qemu-system-x86 busybox-static cpio \
                        exfatprogs ntfs-3g udftools
```

`hfsprogs` is not in Debian 12, so `make_base.sh` stops after building the exFAT, NTFS and UDF images. That is expected.

## Use it

**1. Base images** (needs root for loop mounts)

```sh
sudo ./make_base.sh base 32M
```

**2. Kernel with KASAN** (once, 10 to 25 minutes)

```sh
git clone --depth 1 https://github.com/torvalds/linux.git linux
./build_kasan.sh linux "$PWD/kbuild"
cat kbuild/build-info.txt
```

Pass an absolute output directory. The script changes into the kernel tree, so a relative path lands in the wrong place.

**3. Mutated images**

```sh
python3 fsmutate.py --fs exfat --base base/exfat.img --out images/exfat --max-per-field 4
python3 fsmutate.py --fs exfat --base base/exfat.img --out images/exfat-pairs --pairs
```

**4. Run**

```sh
# mount only: fast, but only exercises the mount path
./run_qemu.sh --kernel kbuild/bzImage --fs exfat --images images/exfat --logs logs/exfat

# mount read-write on a copy, then 18 file operations
./run_ops.sh --kernel kbuild/bzImage --fs exfat --images images/exfat --logs logs/exfat-ops
./run_ops.sh --kernel kbuild/bzImage --fs exfat --images images/exfat-pairs --logs logs/exfat-pairs-ops

python3 classify.py --logs logs/exfat-ops --out reports/exfat-ops --fs exfat
```

Both run scripts copy each image before booting, so a read-write run never modifies the corpus.

## Verdicts

| Verdict | Meaning |
| --- | --- |
| `KERNEL_COMPLAINT` | KASAN, BUG, WARNING, oops or panic in dmesg. A candidate, not a vulnerability. |
| `MOUNTED_OPS` | The guest ran all 18 operations and reached the end without a complaint. |
| `MOUNTED_OPS_PARTIAL` | Stopped mid-way with no complaint: a hang or a timeout. |
| `MOUNTED` | Mounted, nothing else ran. The mutation was never exercised. |
| `REJECTED` | The kernel refused the image cleanly. Correct behaviour. |
| `NO_BOOT` | The guest never reached the mount. Infrastructure, not a result. |

Read the log before you trust the verdict. `KERNEL_COMPLAINT` matches the word "panic", and a guest whose init process exits produces a panic that has nothing to do with the filesystem. If the line before the panic is a shell error, the harness broke, not the kernel.

## Limits

- One field per image, plus 13 targeted two-field combinations. Multi-field interactions are mostly out of scope.
- 18 fixed operations. No concurrency, no mmap, no filesystem ioctls, no sustained write load.
- No coverage measurement. Zero complaints with low coverage means far less than zero complaints with high coverage.
- exFAT only so far. `fsmutate.py` has field tables for ntfs3, udf and hfsplus, but those runs have not been done.
- Full system emulation, no KVM. Slow, so a 120 second timeout can cut off a healthy guest.

## Layout

```
fsmutate.py       generate single-field or two-field images from a base image
make_base.sh      build one populated base image per filesystem (needs root)
build_kasan.sh    build a KASAN + debug-info kernel
run_qemu.sh       boot each image read-only, capture the serial log
run_ops.sh        boot each image read-write on a copy, run 18 file operations
run_host_loop.sh  fallback: mount on the host instead of in QEMU
classify.py       turn serial logs into verdicts and a report
results/          the exFAT run: reports, verdict tables, manifest, build info
```

## License

MIT. See `LICENSE`.
