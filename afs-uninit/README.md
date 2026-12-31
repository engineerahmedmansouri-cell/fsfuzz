# AFS `sockaddr_rxrpc` initialization

This directory documents the upstream syzbot report [KMSAN: uninit-value in `udpv6_sendmsg`](https://syzkaller.appspot.com/bug?extid=a48ba6309a042eb2d7ec).

## Cause under test

In the Linux v7.4 source pinned by the workflow, `afs_merge_fs_addr4()` and `afs_merge_fs_addr6()` build `struct sockaddr_rxrpc` values on the stack and fill only selected fields before passing them to the RxRPC peer lookup. The syzbot report traces an uninitialized value from AFS address parsing through the peer object to `udpv6_sendmsg()`, which reads the IPv6 scope ID.

A candidate change that zero-initializes the structure in both functions was submitted to the AFS and kernel lists. The public patch is [here](https://lore.kernel.org/all/179846907141.975.320628451168647309@gmail.com/).

## Verified

[Run #4](https://github.com/engineerahmedmansouri-cell/fsfuzz/actions/runs/53013884878) ran the control and patched legs on Linux v7.4 at commit `87b69755cfd30f028f8f8822a7f1ea88036f7d88`, using the same workflow configuration.

| leg | result |
| --- | --- |
| control | 1 `KMSAN: uninit-value` report in `udpv6_sendmsg+0x1ff8/0x37b0` at 130.49 s of guest time |
| patched | 0 KMSAN faults |

The control leg's origin stack includes `rxrpc_lookup_peer`, `rxrpc_kernel_lookup_peer`, `afs_merge_fs_addr6`, `afs_parse_text_addrs`, and `afs_lookup_cell`.
