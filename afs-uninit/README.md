# AFS `sockaddr_rxrpc` initialization

This directory documents the upstream syzbot report [KMSAN: uninit-value in `udpv6_sendmsg`](https://syzkaller.appspot.com/bug?extid=a48ba6309a042eb2d7ec).

## Cause under test

In the Linux v7.4 source pinned by the workflow, `afs_merge_fs_addr4()` and `afs_merge_fs_addr6()` build `struct sockaddr_rxrpc` values on the stack and fill only selected fields before passing them to the RxRPC peer lookup. The syzbot report traces an uninitialized value from AFS address parsing through the peer object to `udpv6_sendmsg()`, which reads the IPv6 scope ID.

A candidate change that zero-initializes the structure in both functions was submitted to the AFS and kernel lists. The public patch is [here](https://lore.kernel.org/all/179846907141.975.320628451168647309@gmail.com/).

## Reproduction status

[Run #3](https://github.com/engineerahmedmansouri-cell/fsfuzz/actions/runs/52307561227) ran the control leg under KMSAN and reported the uninitialized value in `udpv6_sendmsg()`. The current workflow matrix contains only the control leg. The proposed change has not been tested in a patched leg, so this run does not show that the change prevents the report.

The workflow pins Linux v7.4 at commit `87b69755cfd30f028f8f8822a7f1ea88036f7d88`. Dispatch `afs-udpv6-kmsan-verify` from `main` with `workflow_dispatch`, then review the run summary and console artifact.
