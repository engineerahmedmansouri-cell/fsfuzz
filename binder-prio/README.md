# binder priority-inheritance exerciser

The current harness lives at the repository root (`binder_exerciser.c`, `binder-init`, and `binder_uapi.h`); this README describes the earlier version.

The C binder in the Android common kernel is no longer in mainline (upstream
moved to the Rust binder in drivers/android/binder/), so the code every Android
device runs is outside upstream fuzzing. The Android-only delta against v6.12
is: vendor hooks, netlink reporting, and a rewrite of priority inheritance
(`binder_do_set_priority`, `binder_transaction_priority`, and the
PENDING/SET/ABORT state machine around `thread->prio_lock`).

This harness drives that code from an unprivileged userspace program:

- `binder_uapi.h` - the driver's real UAPI header, vendored. The exerciser
  compiles against it and `_Static_assert`s the ABI constants, because the
  first version hand-wrote them, got the binder object type wrong, and every
  transaction was rejected - which looked like a driver refusing the workload.
- `binder_exerciser.c` - one process becomes the binder context manager and
  answers transactions; N children send synchronous and oneway transactions
  with rotating scheduling policies (SCHED_FIFO / SCHED_RR / OTHER / BATCH /
  IDLE) and priorities, some carrying a binder object so the server calls back
  into the caller before replying (nested transaction -> ABORT path).
  Prints `txn=/reply=/nested=/err=` at the end so a run that did nothing is
  obvious.
- `binder-init` - guest init: mounts devtmpfs, runs the exerciser for 240 s,
  dumps dmesg.
- `binder-kasan.yml` - Actions workflow: builds the ACK tree
  (`aosp-mirror/kernel_common`, branch android16-6.12) with KASAN, KASAN_INLINE,
  PROVE_LOCKING, DEBUG_LIST, DEBUG_ATOMIC_SLEEP and binderfs built in, boots it
  under QEMU (TCG, 4 vCPUs) and uploads the serial log.

Run: push the three files, `workflow_dispatch`.

What to look for in `dmesg-binder.log`:

- `binder_exerciser: done txn=... nested=...` with non-zero counters: the
  harness actually exercised the paths.
- any `KASAN`, `BUG:`, `WARNING:`, `possible circular locking dependency`,
  `inconsistent lock state`: candidate reports. Each one must be checked
  against what is already filed before it becomes a claim; lockdep splats in
  long-standing code are often known false positives.

The exerciser says which of three things happened, in the log:

- `SURFACE_NOT_REACHED: ...` and exit 2: no device, no context manager, or a
  second open failed. The run proves nothing; do not read it as clean.
- `SUMMARY txn=0 ...` / `VERDICT: nothing reached the driver` and exit 3: the
  device opened but no transaction was delivered. Still nothing.
- `SUMMARY txn=... nested=...` with `VERDICT: surface reached`: real coverage.

Reply protocol: a binder thread may only reply to the transaction on top of its
stack, so after the server sends the nested call it waits for `BR_REPLY` of
that nested call before replying to the outer one. Replying immediately fails
with "reply to wrong transaction".

Not yet validated against a running binder: this build has not been booted.
