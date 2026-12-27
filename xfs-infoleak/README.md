# xfs bb_crc infoleak — patch + KMSAN/QEMU verification harness

Bug: syzbot "KMSAN: kernel-infoleak in filemap_read (2)", subsystem xfs,
prio:high, C repro.
https://syzkaller.appspot.com/bug?extid=424772d09f97061d5ad4

## Layout

    patches/0001-xfs-zero-bb_crc.patch          the fix
    repro/repro.c                               syzbot C reproducer (verbatim, from
                                                https://syzkaller.appspot.com/text?tag=ReproC&x=12295723580000)
    .github/workflows/xfs-kmsan-verify.yml      build + boot + assert, two legs
    checkpatch.out                              checkpatch result for the patch

## What the workflow does

Two matrix legs, `control` and `patched`:

1. fetches Linux at `LINUX_REF` (default `204d9a62039b`, the commit named on the
   bug page; override with a tag if the SHA is not fetchable),
2. applies `patches/0001-xfs-zero-bb_crc.patch` in the `patched` leg only,
3. builds a `defconfig`-based kernel with `LLVM=1` (clang is mandatory for
   KMSAN) plus `CONFIG_KMSAN=y`, `CONFIG_DEBUG_INFO=y`, `CONFIG_XFS_FS=y`,
   `CONFIG_BLK_DEV_LOOP=y`, `CONFIG_DEVTMPFS=y`, modules off,
4. packs a busybox initramfs whose `/init` runs the reproducer as root and then
   powers off, so the guest console is the only output needed,
5. boots `qemu-system-x86_64 -nographic` with the kernel and initramfs, console
   on ttyS0, and captures the log,
6. asserts `KMSAN: kernel-infoleak` is present in `control` and absent in
   `patched`, and uploads both console logs as artifacts.

Expected: `control` fails the assertion step if the leak does not reproduce;
`patched` fails if it still does.

## Notes

- GitHub-hosted runners have no `/dev/kvm`, so the guest runs under TCG. Boot is
  slow; `BOOT_TIMEOUT` defaults to 1500 s and the job timeout is 180 min.
- The kernel config is `defconfig` plus explicit options. If a symbol is
  rejected by `olddefconfig`, check `linux/.config` in the log and adjust the
  `scripts/config` list; `KMSAN` needs clang, so keep `LLVM=1` on every make.
- The reproducer mounts a 32 MB XFS image through a loop device and converts an
  attribute fork from extents to btree format with `setxattr()`. The root it
  builds is an in-core `if_broot`, and `xfs_btree_log_block()` logs that root as
  one whole region through `xfs_trans_log_inode()` / `xfs_ilog_fbroot()` instead
  of logging selected header fields, so the uninitialised `bb_crc` bytes travel
  in the inode log item into the journal and onto the block device.
