# jfs dbUpdatePMap verification

The syzbot report is `BUG: corrupted list in dbUpdatePMap`
(`https://syzkaller.appspot.com/bug?extid=7773ed6e5dfbfb0c202a`).

**Status: the patch in this folder does not survive its own verification.** Run #4
showed the unpatched kernel clean and the patched kernel reporting list
corruption, so the patch makes things worse on this path. See "Run log" below.

| file | what it is |
| --- | --- |
| `0001-jfs-dbUpdatePMap-list-state.patch` | the attempted fix: decide by the transaction's sync list instead of `mp->lsn` — **rejected, see below** |
| `jfs-repro.c` | the reproducer: builds a crafted JFS image, mounts it, and allocates a block plus an inode extent so that `txUpdateMap()` reaches `dbUpdatePMap()` twice for the same dmap page |
| `repro-init` | the init the guest runs: it runs the reproducer over a small matrix of mount options and operation orders |
| `workflow-original.yml` | the workflow as it was first written, kept unchanged |

GitHub only reads workflows from `.github/workflows/`, so the dispatchable copy
lives at `.github/workflows/jfs-dbupdatemap-repro.yml`.

Two jobs run in parallel: `control` builds mainline, `patched` applies the
patch. Each boots its kernel in QEMU with the reproducer as init and uploads the
serial log and the kernel-only extract of it.

## What has to be true for the double add

`dbUpdatePMap()` asks whether a dmap metapage is already on the transaction's
sync list by testing `mp->lsn`. It takes the "not linked yet" branch only while
`mp->lsn` is zero, and that branch sets `mp->lsn` from the value the caller
passed in, which is `tblk->lsn`. A second call for the same dmap page inside one
`txUpdateMap()` therefore double adds only when `tblk->lsn` was zero.

`tblk->lsn` comes from `log->lsn`, and `lmLogInit()` leaves `log->lsn` at zero on
a mount with `-o nointegrity`, where the initial `LOG_SYNCPT` record is never
written. That is why `repro-init` runs the reproducer with `nointegrity` as well
as with a normal mount, and why `jfs-repro.c` takes the operation order as an
argument.

## Why the patch is wrong

`mp->synclist` is one node used in two different lists: the log wide list
(`log->synclist`, `jfs_logmgr.c:261`) and a transaction's list
(`tblk->synclist`, `jfs_dmap.c:650` and `:664`). A metapage is on one or the
other, never both.

So `!list_empty(&mp->synclist)` does not answer "is this metapage on *this
transaction's* list". It answers "is this metapage on any list", and a metapage
that is sitting on `log->synclist` makes the patched code take the `lsn != 0`
branch, which calls `list_move(&mp->synclist, &tblk->synclist)` and pulls the
metapage out of the log's sync list. That is the corruption run #4 caught:

```
list_add corruption. next->prev should be prev (ffff9efd4021d0e0), but was ffff8ca841207958. (next=ffff8ca84132d0a8).
WARNING: lib/list_debug.c:29 at __list_add_valid_or_report+0x71/0xd0, CPU#1: jfsCommit/66
Call Trace:
 dbUpdatePMap+0x3d5/0x440
 txAllocPMap.isra.0+0x15a/0x190
 txUpdateMap+0x2b4/0x330
 jfs_lazycommit+0x1fd/0x370
```

The node being added had been taken out of one list while another head still
pointed at it, which is what a shared node plus `list_move` produces.

A fix has to make the zero-`lsn` sentinel trustworthy instead of second-guessing
the list. `lmLogInit()` is where the sentinel is broken: on the dummy-log path it
never writes the initial `LOG_SYNCPT` record, so `log->lsn` stays zero and the
first transaction of the mount carries `tblk->lsn == 0` into `dbUpdatePMap()`.
That is the place to fix, and it is not fixed here yet.

## The verdict is taken from kernel lines only

The guest's serial console carries userspace output from the reproducer as well
as kernel messages, and only a kernel message starts with a `[ timestamp]`
prefix. The verdict and the assert grep a `kernel-only-<variant>.log` built with
`grep -E '^\[[[:space:]]*[0-9]+\.[0-9]+\]'`.

The signature list is still incomplete: it looks for `list_add double add:` and
`kernel BUG at lib/list_debug.c`, which is how the crash looks on the syzbot
kernel. On v7.4 the same double add reports as `list_add corruption. next->prev
should be prev ...` with `WARNING: lib/list_debug.c:29`, because
`__list_add_valid_or_report()` warns and returns false instead of calling
`BUG()`. Run #4 was decided by an operator reading the log, not by the assert,
because of that gap.

## Run log

| run | date | kernel | control | patched | what it settles |
| --- | --- | --- | --- | --- | --- |
| [#3](https://github.com/engineerahmedmansouri-cell/fsfuzz/actions/runs/53019479859) | 2026-12-31 | v7.4 `87b6975` | no kernel message | no kernel message | nothing: the assert grepped the whole console and matched the reproducer's own banner, so both legs "fired" |
| [#4](https://github.com/engineerahmedmansouri-cell/fsfuzz/actions/runs/53024148983) | 2026-12-31 | v7.4 `87b6975` | no kernel message in the whole log | `list_add corruption` warning in `dbUpdatePMap` | the patch is wrong; the control does not reproduce |

### Run #3

The assert grepped the whole console for `list_add double add`, and the
reproducer's own banner (`[*] Starting deterministic dbUpdatePMap list_add double
add reproducer...`) matched it in both legs. The step printed `FIRED` and the
patched job failed with `patched still reports` without any kernel message
involved. The control leg shows no corruption at all: `qemu exit: 0`,
`[+] Reproducer finished.` in every run, and a dmesg section holding only
`loop0: detected capacity change` and `UFO tlock`.

### Run #4

The control leg finished all eight runs of the matrix with `qemu exit: 0`,
`[+] Reproducer finished.` and not one `WARNING` or `corruption` line in its
serial log. The bug does not reproduce on v7.4 in this guest, with either mount
flavour and either operation order.

The patched leg passed the assert, and that is the misleading part: the assert
only looks for the syzbot kernel's wording. Its log carries two kernel warnings
from the `jfsCommit` thread, at `t=126s`, in the last run of the matrix:

```
[  126.32]  diUpdatePMap+0x2e2/0x380
            txUpdateMap+0x287/0x330
            jfs_lazycommit+0x1fd/0x370

[  126.325900] list_add corruption. next->prev should be prev (ffff9efd4021d0e0), but was ffff8ca841207958. (next=ffff8ca84132d0a8).
[  126.325913] WARNING: lib/list_debug.c:29 at __list_add_valid_or_report+0x71/0xd0, CPU#1: jfsCommit/66
             dbUpdatePMap+0x3d5/0x440
             txAllocPMap.isra.0+0x15a/0x190
             txUpdateMap+0x2b4/0x330
             jfs_lazycommit+0x1fd/0x370
```

The control does not have them. Whatever else is true, the patch is not safe as
written.
