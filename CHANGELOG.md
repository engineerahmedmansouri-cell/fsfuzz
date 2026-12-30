# Changelog

Selected repository and patch updates, newest first. Entries link to public test runs or patch submissions where available.

## 2026-12-31 - Repository documentation

- Added `jfs-gpf/README.md` and `afs-uninit/README.md` with the test scope, current results and evidence limits.
- Added this changelog.

## 2026-12-30 - JFS `jfs_flush_journal` test

- Added the candidate patch at `jfs-gpf/patches/0001-jfs-fix-flush-journal.patch` and expanded the workflow to control, patched and patched2 legs.
- The initramfs now supplies the soak length through `/soak` and prints markers that distinguish a full soak from an early exit.
- [Run #4](https://github.com/engineerahmedmansouri-cell/fsfuzz/actions/runs/52703537575) completed successfully. The control leg faulted in `jfs_flush_journal` at 373 seconds. Both patched job summaries recorded zero `jfs_flush_journal` matches; the `patched` console reached the 2700-second soak marker.

## 2026-12-28 - JFS and AFS patch submissions

- Submitted the candidate JFS `jfs_flush_journal` change to Dave Kleikamp, jfs-discussion and linux-kernel. [Patch](https://lore.kernel.org/all/179849221233.981.7681965869278950937@gmail.com/).
- Submitted the JFS `dbUpdatePMap` change to Dave Kleikamp, jfs-discussion and linux-kernel. [Patch](https://lore.kernel.org/all/179849249441.1069.15992225402415165288@gmail.com/).
- [AFS run #3](https://github.com/engineerahmedmansouri-cell/fsfuzz/actions/runs/52307561227) reproduced the KMSAN report in the control leg. The proposed zero-initialization change has not been tested in a patched leg. [Patch submission](https://lore.kernel.org/all/179846907141.975.320628451168647309@gmail.com/).
