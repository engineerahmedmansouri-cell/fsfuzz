# jfs dbUpdatePMap verification

The syzbot report is `BUG: corrupted list in dbUpdatePMap`. This folder holds the four pieces the verification run needs:

| file | what it is |
| --- | --- |
| `0001-jfs-dbUpdatePMap-list-state.patch` | the fix: decide by the transaction's sync list instead of `mp->lsn` |
| `jfs-repro.c` | the syzbot C reproducer |
| `repro-init` | the init the guest runs, which starts the reproducer |
| `workflow-original.yml` | the workflow as written, kept unchanged |

GitHub only reads workflows from `.github/workflows/`, so the dispatchable copy lives at `.github/workflows/jfs-dbupdatemap-repro.yml`. It is the same workflow with the three file paths pointed at this folder, nothing else changed.

Two jobs run in parallel: `control` builds mainline, `patched` applies the patch. Each boots its kernel in QEMU with the reproducer as init and uploads the serial log. The control log is expected to show the corrupted list; the patched log is expected to reach the end of the reproducer.
