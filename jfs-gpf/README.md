# JFS `jfs_flush_journal` verification

This directory tracks a candidate patch for the upstream syzbot report [general protection fault in `jfs_flush_journal`](https://syzkaller.appspot.com/bug?extid=194bfe3476f96782c0b6). The report includes a C reproducer. The patch here is not an upstream kernel fix.

| Path | Purpose |
| --- | --- |
| `patches/0001-jfs-fix-flush-journal.patch` | Candidate change that takes `LOG_LOCK` around the `log->sb_list` walk in `jfs_flush_journal()`. |
| `repro.c` | C reproducer for the report. |
| `init` | Guest init that mounts the pseudo filesystems, creates loop nodes, runs the reproducer for the requested soak, samples JFS mounts, prints status markers and powers off. |
| `.github/workflows/jfs-gpf-verify.yml` | Dispatchable control and patched test matrix. |

## Cause under test

In the kernel source pinned by the workflow, `write_special_inodes()` walks `log->sb_list` without `LOG_LOCK`, while `lmLogClose()` removes entries under that lock. The reproducer starts six workers that repeatedly use loop-backed, no-integrity JFS mounts, exercising that list during mount teardown. The candidate patch takes the lock around each list walk and releases it between retry iterations.

The workflow pins Linux v7.4 at commit `87b69755cfd30f028f8f8822a7f1ea88036f7d88`. The reproducer uses `iocharset=cp932`, so the workflow enables `CONFIG_NLS_CODEPAGE_932`. It boots with `preempt=full` and four CPUs.

## Run result

[Run #4](https://github.com/engineerahmedmansouri-cell/fsfuzz/actions/runs/52703537575) completed successfully. The control leg faulted in `jfs_flush_journal` at 373 seconds. Both patched job summaries recorded zero `jfs_flush_journal` matches. The `patched` console shows the reproducer still running at the end of its 2700-second soak.

This result covers the pinned kernel, workflow configuration and this reproducer. It does not mean the candidate patch has been accepted upstream or prove that other JFS bugs are absent.

## Run it

Dispatch `jfs-gpf-verify` from `main` with `workflow_dispatch`. The soak and boot timeout are set by the `SOAK` and `BOOT_TIMEOUT` values in the workflow file. Open the run page and console artifacts to review the control, patched and patched2 legs. The `REPRO STILL RUNNING at <n>s` marker means the reproducer was active when the soak ended; `REPRO EXITED EARLY` means it stopped before then.
