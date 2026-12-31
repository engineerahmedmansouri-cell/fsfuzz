# jfs dbUpdatePMap verification

The syzbot report is `BUG: corrupted list in dbUpdatePMap`
(`https://syzkaller.appspot.com/bug?extid=7773ed6e5dfbfb0c202a`).

| file | what it is |
| --- | --- |
| `0001-jfs-dbUpdatePMap-list-state.patch` | the fix: decide by the transaction's sync list instead of `mp->lsn` |
| `jfs-repro.c` | the reproducer: builds a crafted JFS image, mounts it, and allocates a block plus an inode extent so that `txUpdateMap()` reaches `dbUpdatePMap()` twice for the same dmap page |
| `repro-init` | the init the guest runs: it runs the reproducer over a small matrix of mount options and operation orders |
| `workflow-original.yml` | the workflow as it was first written, kept unchanged |

GitHub only reads workflows from `.github/workflows/`, so the dispatchable copy
lives at `.github/workflows/jfs-dbupdatemap-repro.yml`. It is the same workflow
with the three file paths pointed at this folder, plus the pinned kernel and the
assert step described below.

Two jobs run in parallel: `control` builds mainline, `patched` applies the
patch. Each boots its kernel in QEMU with the reproducer as init and uploads the
serial log and the kernel-only extract of it.

## What has to be true for the double add

`dbUpdatePMap()` asks whether a dmap metapage is already on the transaction's
sync list by testing `mp->lsn`. It takes the "not linked yet" branch only while
`mp->lsn` is zero, and that branch is what sets the metapage's `lsn` from the
value the caller passed in, which is `tblk->lsn`. So a second call for the same
dmap page inside one `txUpdateMap()` double adds only when `tblk->lsn` was zero.

`tblk->lsn` comes from `log->lsn`, and `lmLogInit()` leaves `log->lsn` at zero
only on a mount with `-o nointegrity`, where the initial `LOG_SYNCPT` record is
never written. On such a mount the *first* transaction is the one that can
double add. That is why `repro-init` runs the reproducer with `nointegrity`
as well as with a normal mount, and why `jfs-repro.c` takes the operation order
as an argument: `create-first` puts the allocating create on the first
transaction instead of spending it on the warmup unlink.

The crash stack syzbot reported, for reference:

```
list_add double add: new=ffff88805567d148, prev=ffffc900038b9330, next=ffff88805567d148.
kernel BUG at lib/list_debug.c:37!
  dbUpdatePMap+0x814/0xed0 fs/jfs/jfs_dmap.c:664
  txAllocPMap+0x57d/0x6b0 fs/jfs/jfs_txnmgr.c:2427
  txUpdateMap+0x84c/0x9f0 fs/jfs/jfs_txnmgr.c:2365
  jfs_lazycommit+0x3f3/0xa20 fs/jfs/jfs_txnmgr.c:2803
```

## The verdict is taken from kernel lines only

The guest's serial console carries userspace output from the reproducer as well
as kernel messages, and only a kernel message starts with a `[ timestamp]`
prefix. The verdict and the assert therefore grep a `kernel-only-<variant>.log`
built with `grep -E '^\[[[:space:]]*[0-9]+\.[0-9]+\]'`, for
`kernel BUG at lib/list_debug.c`, `list_add double add:` or
`BUG: corrupted list`. Nothing userspace prints can decide the outcome.

## Run log

| run | date | kernel | control | patched | what it settles |
| --- | --- | --- | --- | --- | --- |
| [#3](https://github.com/engineerahmedmansouri-cell/fsfuzz/actions/runs/53019479859) | 2026-12-31 | v7.4 `87b6975` | no kernel BUG | no kernel BUG | nothing: the verdict was invalid, see below |

Run #3 is recorded here as a failed run, not a passing one. Its assert grepped
the whole console for `list_add double add`, and the reproducer's own banner
(`[*] Starting deterministic dbUpdatePMap list_add double add reproducer...`)
matched it in both legs. So the step printed `FIRED` and the patched job failed
with `patched still reports` without any kernel message involved.

Once that is set aside, the control leg shows no corruption at all: `qemu exit:
0`, `[+] Reproducer finished.` in every run of the eight it made, and a dmesg
section holding only `loop0: detected capacity change` and
`UFO tlock:0x(____ptrval____)`. The kernel was built with `oops=panic panic=1`,
so a list debug BUG in `jfs_lazycommit` would have stopped the guest there. The
control did not reproduce, and the patched leg therefore proves nothing either.

What changed for the next run: the kernel-only verdict above, the mount-option
and operation-order matrix, and the reproducer's banner no longer contains the
strings the verdict looks for.
