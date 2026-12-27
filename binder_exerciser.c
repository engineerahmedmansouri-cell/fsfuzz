// SPDX-License-Identifier: GPL-2.0
/*
 * binder_exerciser - drive binder transactions with varying scheduling
 * priorities to exercise the Android-only priority inheritance code in
 * drivers/android/binder.c: binder_transaction_priority(),
 * binder_do_set_priority() and the PENDING/SET/ABORT state machine.
 *
 * Process model.  The parent process becomes the binder context manager
 * (handle 0) and answers transactions.  Every client is a separate forked
 * process with its own /dev/binder fd.  That separation is not a style
 * choice: binder_transaction() refuses a transaction to the context
 * manager when the sender and the context manager share a process
 * ("got transaction to context manager from process owning it", -EINVAL,
 * around binder.c:3428).  The first version of this harness ran the server
 * and the clients as threads of one process, so every client transaction
 * was rejected that way, the clients blocked forever waiting for a reply
 * that never came, and the run died on the QEMU timeout without printing
 * anything.  Two binder_procs from two open()s in one process are still
 * one process as far as that check is concerned.
 *
 * Bounded by construction.  Every wait is a poll() with a timeout and
 * every loop is bounded by the run clock, so the exerciser always prints
 * SUMMARY and a VERDICT and exits.  A run must never be stopped by the
 * QEMU timeout, because a timed-out run tells us nothing.
 *
 * Usage: binder_exerciser [seconds] [clients] [server_threads] [threads_per_client]
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* The real UAPI header, vendored so that no constant in this file can drift
 * from the driver's ABI again.  The first version of this exerciser
 * hand-wrote BINDER_TYPE_BINDER/HANDLE and got them wrong, which made the
 * driver reject every transaction and produced a "0 transactions" run that
 * looked like the driver refusing the workload rather than our own bug.
 */
#include "binder_uapi.h"

/* binderfs.h, which is not part of binder.h */
struct binderfs_device {
	char name[256];
	uint32_t major;
	uint32_t minor;
};
#define BINDER_CTL_ADD _IOWR('b', 1, struct binderfs_device)

/* Fail the build rather than the run if the header ever moves under us. */
_Static_assert(BINDER_TYPE_BINDER == 0x73622a85, "BINDER_TYPE_BINDER");
_Static_assert(BINDER_TYPE_HANDLE == 0x73682a85, "BINDER_TYPE_HANDLE");
_Static_assert(BR_DEAD_REPLY == _IO('r', 5), "BR_DEAD_REPLY");
_Static_assert(BR_FAILED_REPLY == _IO('r', 17), "BR_FAILED_REPLY");
_Static_assert(BINDER_WRITE_READ == _IOWR('b', 1, struct binder_write_read), "BINDER_WRITE_READ");
_Static_assert(sizeof(struct flat_binder_object) == 24, "flat_binder_object size");

#define MAP_SIZE (1024 * 1024)
#define RX_SIZE 4096
#define POLL_MS 500

static int binder_open(void)
{
	static const char *const paths[] = {
		"/dev/binderfs/binder", "/dev/binderfs/binder0",
		"/dev/binderfs/binder1", "/dev/binder",
	};
	void *map;
	int fd = -1;
	unsigned int i;

	for (i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
		fd = open(paths[i], O_RDWR | O_CLOEXEC);
		if (fd >= 0)
			break;
	}
	if (fd < 0) {
		printf("DIAG open failed: %s\n", strerror(errno));
		return -1;
	}
	printf("DIAG opened %s fd=%d pid=%d\n", paths[i], fd, getpid());
	map = mmap(NULL, MAP_SIZE, PROT_READ, MAP_PRIVATE | MAP_NORESERVE, fd, 0);
	if (map == MAP_FAILED) {
		printf("DIAG mmap failed: %s\n", strerror(errno));
		close(fd);
		return -1;
	}
	return fd;
}

/* binderfs normally creates a default "binder" device on mount; if it is not
 * there, ask the control node for one.
 */
static void binderfs_create_device(void)
{
	struct binderfs_device dev;
	int ctl = open("/dev/binderfs/binder-control", O_RDONLY | O_CLOEXEC);

	if (ctl < 0) {
		printf("DIAG binder-control open failed: %s\n", strerror(errno));
		return;
	}
	memset(&dev, 0, sizeof(dev));
	strcpy(dev.name, "binder");
	if (ioctl(ctl, BINDER_CTL_ADD, &dev) != 0)
		printf("DIAG BINDER_CTL_ADD failed: %s\n", strerror(errno));
	else
		printf("DIAG created binder device %u:%u\n", dev.major, dev.minor);
	close(ctl);
}

struct shared_counters {
	unsigned long txn, reply, nested, err, failed, oneway;
	unsigned long sync_sent, async_sent, prio_unrestored;
};

static struct shared_counters *sh;

static int binder_write(int fd, void *buf, size_t len)
{
	struct binder_write_read bwr;

	memset(&bwr, 0, sizeof(bwr));
	bwr.write_buffer = (binder_uintptr_t)buf;
	bwr.write_size = len;
	return ioctl(fd, BINDER_WRITE_READ, &bwr);
}

static int free_buffer(int fd, binder_uintptr_t ptr)
{
	uint8_t buf[sizeof(uint32_t) + sizeof(binder_uintptr_t)];
	uint32_t cmd = BC_FREE_BUFFER;

	memcpy(buf, &cmd, sizeof(cmd));
	memcpy(buf + sizeof(cmd), &ptr, sizeof(ptr));
	return binder_write(fd, buf, sizeof(buf));
}

/* Keep flags at 0. In android16-6.12, binder_init_node_ilocked() maps a zero
 * SCHED_NORMAL priority field to NICE_TO_PRIO(0). binder_transaction_priority()
 * uses that node priority as a floor and clamps lower-priority senders up to
 * nice 0. A value like 0x7f would put 127 in a field whose documented range is
 * [-20..19] for SCHED_NORMAL.
 */
static int send_txn(int fd, uint32_t handle, uint32_t code, int oneway,
		    binder_uintptr_t obj)
{
	uint8_t wbuf[256], data[64];
	binder_size_t offsets[1];
	struct binder_transaction_data tr;
	size_t pos = 0;
	uint32_t cmd = BC_TRANSACTION;

	memset(data, 0x41, sizeof(data));
	memset(&tr, 0, sizeof(tr));
	tr.target.handle = handle;
	tr.code = code;
	tr.flags = oneway ? TF_ONE_WAY : 0;
	tr.data_size = sizeof(data);
	tr.data.ptr.buffer = (binder_uintptr_t)data;
	if (obj) {
		struct flat_binder_object *fbo = (struct flat_binder_object *)data;

		fbo->hdr.type = BINDER_TYPE_BINDER;
		fbo->flags = 0;
		fbo->binder = obj;
		fbo->cookie = obj;
		offsets[0] = 0;
		tr.offsets_size = sizeof(binder_size_t);
		tr.data.ptr.offsets = (binder_uintptr_t)offsets;
	}
	memcpy(wbuf + pos, &cmd, sizeof(cmd));
	pos += sizeof(cmd);
	memcpy(wbuf + pos, &tr, sizeof(tr));
	pos += sizeof(tr);
	if (binder_write(fd, wbuf, pos) != 0) {
		__sync_fetch_and_add(&sh->err, 1);
		if (sh->err < 4)
			printf("DIAG BC_TRANSACTION write failed: %s\n", strerror(errno));
		return -1;
	}
	/* Counted here so that client transactions and the server's nested
	 * calls are counted by one rule, the same rule that counts deliveries.
	 */
	if (oneway)
		__sync_fetch_and_add(&sh->async_sent, 1);
	else
		__sync_fetch_and_add(&sh->sync_sent, 1);
	return 0;
}

static int reply_txn(int fd, binder_uintptr_t obj)
{
	uint8_t wbuf[256], data[32];
	binder_size_t offsets[1];
	struct binder_transaction_data rep;
	size_t pos = 0;
	uint32_t cmd = BC_REPLY;

	memset(data, 0x42, sizeof(data));
	memset(&rep, 0, sizeof(rep));
	rep.data_size = sizeof(data);
	rep.data.ptr.buffer = (binder_uintptr_t)data;
	if (obj) {
		struct flat_binder_object *fbo = (struct flat_binder_object *)data;

		fbo->hdr.type = BINDER_TYPE_BINDER;
		fbo->flags = 0;
		fbo->binder = obj;
		fbo->cookie = obj;
		offsets[0] = 0;
		rep.offsets_size = sizeof(binder_size_t);
		rep.data.ptr.offsets = (binder_uintptr_t)offsets;
	}
	memcpy(wbuf + pos, &cmd, sizeof(cmd));
	pos += sizeof(cmd);
	memcpy(wbuf + pos, &rep, sizeof(rep));
	pos += sizeof(rep);
	if (binder_write(fd, wbuf, pos) != 0) {
		__sync_fetch_and_add(&sh->err, 1);
		if (sh->err < 4)
			printf("DIAG BC_REPLY write failed: %s\n", strerror(errno));
		return -1;
	}
	return 0;
}

static __thread int want_policy = -1;
static __thread int want_rtprio;
static __thread int want_nice;

static void set_prio(unsigned int seed)
{
	struct sched_param sp;
	int policy;

	memset(&sp, 0, sizeof(sp));
	switch (seed % 5) {
	case 0: policy = SCHED_FIFO; sp.sched_priority = 1 + (seed % 50); break;
	case 1: policy = SCHED_RR; sp.sched_priority = 1 + (seed % 30); break;
	case 2: policy = SCHED_OTHER; break;
	case 3: policy = SCHED_BATCH; break;
	default: policy = SCHED_IDLE; break;
	}
	if (sched_setscheduler(0, policy, &sp) != 0)
		setpriority(PRIO_PROCESS, 0, (int)(seed % 39) - 20);

	/* Record where we actually ended up.  sched_setscheduler() with a fair
	 * policy does not reset nice (measured: nice 5 survives
	 * sched_setscheduler(SCHED_OTHER, {0})), so an expectation built from
	 * what we asked for would drift and look like a driver fault.
	 */
	memset(&sp, 0, sizeof(sp));
	want_policy = sched_getscheduler(0);
	if (sched_getparam(0, &sp) != 0)
		sp.sched_priority = 0;
	want_rtprio = sp.sched_priority;
	errno = 0;
	{
		int n = getpriority(PRIO_PROCESS, 0);

		want_nice = (n == -1 && errno) ? 0 : n;
	}
}

/* After a transaction completes the driver is supposed to put this thread
 * back at the priority it had when the transaction arrived.  It deliberately
 * does not do that in one case: if a nested transaction arrives while the
 * thread is between setting BINDER_PRIO_PENDING and restoring, the driver
 * sets BINDER_PRIO_ABORT and skips the restore so the thread runs at the new
 * priority.  That is the pending/abort path, and a thread left at a priority
 * we never asked for is the only user-visible trace of it.
 */
static void verify_prio(void)
{
	struct sched_param sp;
	int pol = sched_getscheduler(0);

	if (want_policy < 0)
		return;
	if (pol != want_policy) {
		__sync_fetch_and_add(&sh->prio_unrestored, 1);
		return;
	}
	if (pol == SCHED_FIFO || pol == SCHED_RR) {
		memset(&sp, 0, sizeof(sp));
		if (sched_getparam(0, &sp) != 0 || sp.sched_priority != want_rtprio)
			__sync_fetch_and_add(&sh->prio_unrestored, 1);
		return;
	}
	if (pol == SCHED_OTHER || pol == SCHED_BATCH) {
		/* Restore sets nice for fair policies, so a drift is real here. */
		errno = 0;
		if (getpriority(PRIO_PROCESS, 0) != want_nice)
			__sync_fetch_and_add(&sh->prio_unrestored, 1);
	}
	/* SCHED_IDLE: policy only.  The driver never calls set_user_nice() for
	 * an idle thread, so a nice left over from an earlier fair-policy
	 * transaction is expected and comparing it would be a false positive.
	 */
}

/* Per thread: every binder thread has its own transaction stack, so this
 * state must not be shared between threads of one process.
 */
static __thread int awaiting_nested;
static __thread binder_uintptr_t outer_buf;
static __thread time_t nested_deadline;

static void handle_read(int fd, uint8_t *rbuf, binder_size_t consumed, int is_server,
			unsigned int *seed, int *got_reply)
{
	uint8_t *p = rbuf, *endp = rbuf + consumed;

	/* A binder thread may only reply to the transaction on top of its stack.
	 * After the server sends the nested call, the nested transaction is on
	 * top, so the outer reply has to wait for BR_REPLY of the nested one.
	 */
	while (p + sizeof(uint32_t) <= endp) {
		uint32_t cmd;

		memcpy(&cmd, p, sizeof(cmd));
		p += sizeof(cmd);
		if (cmd == BR_TRANSACTION || cmd == BR_REPLY) {
			struct binder_transaction_data *tr;

			if (p + sizeof(struct binder_transaction_data) > endp)
				break;
			tr = (void *)p;
			p += sizeof(*tr);
			if (cmd == BR_TRANSACTION) {
				__sync_fetch_and_add(&sh->txn, 1);
				if (tr->flags & TF_ONE_WAY) {
					/* An asynchronous transaction has no reply.
					 * BC_REPLY against one is refused with -EPROTO
					 * "got reply transaction with no transaction
					 * stack" (binder.c:3336/3340) when the stack is
					 * empty, and worse, when the stack is not empty
					 * it replies to whatever transaction is on top
					 * and pops it.  That was the last EPROTO in the
					 * log: our own bug, not the driver's.
					 */
					__sync_fetch_and_add(&sh->oneway, 1);
					if (tr->data.ptr.buffer)
						free_buffer(fd, tr->data.ptr.buffer);
					(*seed)++;
					continue;
				}
				if (is_server && !awaiting_nested && (*seed & 1) &&
				    tr->offsets_size >= sizeof(binder_size_t) &&
				    tr->data_size >= sizeof(struct flat_binder_object)) {
					const struct flat_binder_object *fbo =
						(const void *)(uintptr_t)tr->data.ptr.buffer;

					if (fbo && fbo->hdr.type == BINDER_TYPE_HANDLE) {
						awaiting_nested = 1;
						outer_buf = tr->data.ptr.buffer;
						nested_deadline = time(NULL) + 5;
						__sync_fetch_and_add(&sh->nested, 1);
						send_txn(fd, fbo->handle, 1, 0, 0);
						(*seed)++;
						continue;
					}
				}
				reply_txn(fd, is_server ? 0x1000 : 0x3000);
				__sync_fetch_and_add(&sh->reply, 1);
				if (tr->data.ptr.buffer)
					free_buffer(fd, tr->data.ptr.buffer);
			} else {
				__sync_fetch_and_add(&sh->reply, 1);
				if (got_reply)
					*got_reply = 1;
				if (tr->data.ptr.buffer)
					free_buffer(fd, tr->data.ptr.buffer);
				if (awaiting_nested) {
					awaiting_nested = 0;
					reply_txn(fd, 0x1000);
					__sync_fetch_and_add(&sh->reply, 1);
					if (outer_buf) {
						free_buffer(fd, outer_buf);
						outer_buf = 0;
					}
				}
			}
			(*seed)++;
		} else if (cmd == BR_ERROR) {
			p += sizeof(uint32_t);
			__sync_fetch_and_add(&sh->err, 1);
		} else if (cmd == BR_FAILED_REPLY || cmd == BR_DEAD_REPLY) {
			__sync_fetch_and_add(&sh->failed, 1);
			__sync_fetch_and_add(&sh->err, 1);
			if (got_reply)
				*got_reply = 1;
		} else if (cmd == BR_INCREFS || cmd == BR_ACQUIRE ||
			   cmd == BR_RELEASE || cmd == BR_DECREFS) {
			p += sizeof(struct binder_ptr_cookie);
		}
	}
}

static void progress(const char *who)
{
	printf("PROGRESS %s txn=%lu reply=%lu nested=%lu err=%lu failed=%lu oneway=%lu sync_sent=%lu async_sent=%lu prio_unrestored=%lu\n",
	       who, sh->txn, sh->reply, sh->nested, sh->err, sh->failed, sh->oneway,
	       sh->sync_sent, sh->async_sent, sh->prio_unrestored);
	fflush(stdout);
}

/* Bounded wait for work: poll() so a quiet fd can never park the loop. */
static int readable(int fd)
{
	struct pollfd pfd;

	pfd.fd = fd;
	pfd.events = POLLIN;
	pfd.revents = 0;
	if (poll(&pfd, 1, POLL_MS) <= 0)
		return 0;
	return !!(pfd.revents & POLLIN);
}

static int binder_read(int fd, uint8_t *rbuf, binder_size_t *consumed)
{
	struct binder_write_read bwr;

	memset(&bwr, 0, sizeof(bwr));
	bwr.read_buffer = (binder_uintptr_t)rbuf;
	bwr.read_size = RX_SIZE;
	if (ioctl(fd, BINDER_WRITE_READ, &bwr) != 0)
		return -1;
	*consumed = bwr.read_consumed;
	return 0;
}

static void run_server(int fd, int seconds, unsigned int seed)
{
	uint8_t rbuf[RX_SIZE];
	time_t end = time(NULL) + seconds;
	time_t next_report = time(NULL) + 15;

	while (time(NULL) < end) {
		binder_size_t consumed = 0;

		/* A nested call that never comes back must not freeze every later
		 * one: abandon it and keep serving.
		 */
		if (awaiting_nested && time(NULL) > nested_deadline) {
			printf("DIAG server: nested reply timed out, abandoning it\n");
			awaiting_nested = 0;
			if (outer_buf) {
				free_buffer(fd, outer_buf);
				outer_buf = 0;
			}
			__sync_fetch_and_add(&sh->err, 1);
		}
		if (!readable(fd))
			continue;
		if (binder_read(fd, rbuf, &consumed) != 0)
			continue;
		handle_read(fd, rbuf, consumed, 1, &seed, NULL);
		if (time(NULL) >= next_report) {
			progress("server");
			next_report = time(NULL) + 15;
		}
	}
}

struct srv_arg {
	int fd;
	int seconds;
	unsigned int seed;
};

static void *server_thread(void *arg)
{
	struct srv_arg *a = arg;

	run_server(a->fd, a->seconds, a->seed);
	return NULL;
}

static void run_client(int fd, int id, int seconds)
{
	uint8_t rbuf[RX_SIZE];
	time_t end = time(NULL) + seconds;
	time_t next_report = time(NULL) + 15;
	unsigned int seed = id * 7919 + 1;

	while (time(NULL) < end) {
		int got_reply = 0;
		time_t wait_until;

		set_prio(seed++);
		if (send_txn(fd, 0, (uint32_t)seed, 0, 0x2000 + (seed & 0xff)) != 0)
			continue;
		/* One sync transaction outstanding per thread, always.  A thread
		 * that sends a second sync transaction while the first is still on
		 * its transaction_stack gets -EPROTO "bad transaction stack", and
		 * one that sends while a transaction sits at the head of its todo
		 * list gets -EPROTO "new transaction not allowed".  Both were
		 * firing constantly: a read can be satisfied by a oneway's
		 * TRANSACTION_COMPLETE or a ref notification instead of the reply,
		 * so the previous transaction was still outstanding when the next
		 * one went out.  Waiting for the reply fixes both.
		 */
		wait_until = time(NULL) + 10;
		while (!got_reply && time(NULL) < wait_until && time(NULL) < end) {
			binder_size_t consumed = 0;

			if (!readable(fd))
				continue;
			if (binder_read(fd, rbuf, &consumed) != 0) {
				__sync_fetch_and_add(&sh->err, 1);
				continue;
			}
			handle_read(fd, rbuf, consumed, 0, &seed, &got_reply);
		}
		if (!got_reply) {
			/* Stack state is unknown; spraying more transactions would
			 * only add rejected traffic to the log.
			 */
			printf("DIAG client %d: no reply within 10s, stopping\n", id);
			break;
		}
		verify_prio();
		if ((seed & 3) == 0)
			send_txn(fd, 0, (uint32_t)seed, 1, 0);
		if (time(NULL) >= next_report) {
			progress("client");
			next_report = time(NULL) + 15;
		}
	}
}

struct cli_arg {
	int fd;
	int id;
	int seconds;
};

static void *client_thread(void *arg)
{
	struct cli_arg *a = arg;

	run_client(a->fd, a->id, a->seconds);
	return NULL;
}

int main(int argc, char **argv)
{
	int seconds = argc > 1 ? atoi(argv[1]) : 90;
	int nclients = argc > 2 ? atoi(argv[2]) : 12;
	int nservers = argc > 3 ? atoi(argv[3]) : 1;
	int nthreads = argc > 4 ? atoi(argv[4]) : 4;
	pid_t pids[32];
	int npids = 0;
	int fd_srv, i;
	int32_t zero = 0;
	uint32_t enter = BC_ENTER_LOOPER;
	time_t reap_deadline;

	if (nclients > 32)
		nclients = 32;
	if (nclients < 1)
		nclients = 1;
	if (nservers < 1)
		nservers = 1;
	if (nservers > 8)
		nservers = 8;
	if (nthreads < 1)
		nthreads = 1;
	if (nthreads > 8)
		nthreads = 8;

	sh = mmap(NULL, sizeof(*sh), PROT_READ | PROT_WRITE,
		  MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (sh == MAP_FAILED) {
		perror("shared counters");
		return 1;
	}
	mkdir("/dev/binderfs", 0755);
	if (mount("binder", "/dev/binderfs", "binder", 0, NULL) != 0)
		printf("DIAG binderfs mount failed: %s (continuing)\n", strerror(errno));
	else
		printf("DIAG binderfs mounted\n");

	fd_srv = binder_open();
	if (fd_srv < 0) {
		printf("DIAG no binder device yet, trying binder-control\n");
		binderfs_create_device();
		fd_srv = binder_open();
	}
	if (fd_srv < 0) {
		printf("SURFACE_NOT_REACHED: no binder device node\n");
		return 2;
	}
	if (ioctl(fd_srv, BINDER_SET_CONTEXT_MGR, &zero) != 0) {
		printf("SURFACE_NOT_REACHED: BINDER_SET_CONTEXT_MGR failed: %s\n",
		       strerror(errno));
		return 2;
	}
	printf("DIAG context manager set\n");
	if (binder_write(fd_srv, &enter, sizeof(enter)) != 0)
		printf("DIAG BC_ENTER_LOOPER failed: %s\n", strerror(errno));
	else
		printf("DIAG entered looper\n");

	/* Clients must be separate processes, see the file header. */
	for (i = 0; i < nclients; i++) {
		pid_t pid = fork();

		if (pid < 0) {
			printf("DIAG fork %d failed: %s\n", i, strerror(errno));
			break;
		}
		if (pid == 0) {
			int fd = binder_open();
			pthread_t th[8];
			struct cli_arg a[8];
			int t, started = 0;

			if (fd < 0)
				_exit(2);
			/* Several threads on one fd: one binder_proc with several
			 * binder_threads, each with its own outstanding sync
			 * transaction, so the server has more than one callback in
			 * flight into the same process at once.
			 */
			for (t = 0; t < nthreads; t++) {
				a[t].fd = fd;
				a[t].id = (i + 1) * 100 + t + 1;
				a[t].seconds = seconds;
				if (pthread_create(&th[t], NULL, client_thread, &a[t]) != 0)
					break;
				started++;
			}
			for (t = 0; t < started; t++)
				pthread_join(th[t], NULL);
			close(fd);
			fflush(stdout);
			_exit(0);
		}
		pids[npids++] = pid;
	}
	if (!npids) {
		printf("SURFACE_NOT_REACHED: no client process could be started\n");
		return 2;
	}
	printf("DIAG %d client processes x %d threads, %d server threads, %d seconds\n",
	       npids, nthreads, nservers, seconds);
	fflush(stdout);

	/* One server thread can only ever have one nested call outstanding,
	 * because it waits for each nested reply before it serves the next
	 * transaction.  That makes the PENDING/ABORT window unreachable by
	 * construction.  With two or more server threads, two nested calls can
	 * be in flight at once and a client thread that is mid-reply can be
	 * hit by a second one, which is the only way into that path.
	 */
	if (nservers == 1) {
		run_server(fd_srv, seconds, 1);
	} else {
		pthread_t th[8];
		struct srv_arg args[8];
		int started = 0;

		for (i = 0; i < nservers; i++) {
			args[i].fd = fd_srv;
			args[i].seconds = seconds;
			args[i].seed = (unsigned int)(i + 1);
			if (pthread_create(&th[i], NULL, server_thread, &args[i]) != 0) {
				printf("DIAG server thread %d failed\n", i);
				break;
			}
			started++;
		}
		for (i = 0; i < started; i++)
			pthread_join(th[i], NULL);
	}

	/* Bounded reap: never let a stuck child hold the verdict hostage. */
	reap_deadline = time(NULL) + 10;
	for (;;) {
		int alive = 0;

		for (i = 0; i < npids; i++) {
			if (pids[i] <= 0)
				continue;
			if (waitpid(pids[i], NULL, WNOHANG) == pids[i])
				pids[i] = -1;
			else
				alive++;
		}
		if (!alive || time(NULL) > reap_deadline)
			break;
		usleep(200000);
	}
	for (i = 0; i < npids; i++) {
		if (pids[i] > 0) {
			printf("DIAG client pid %d still running, killing\n", pids[i]);
			kill(pids[i], SIGKILL);
			waitpid(pids[i], NULL, 0);
		}
	}

	printf("SUMMARY txn=%lu reply=%lu nested=%lu err=%lu failed=%lu oneway=%lu sync_sent=%lu async_sent=%lu prio_unrestored=%lu\n",
	       sh->txn, sh->reply, sh->nested, sh->err, sh->failed, sh->oneway,
	       sh->sync_sent, sh->async_sent, sh->prio_unrestored);
	if (!sh->txn) {
		printf("VERDICT: nothing reached the driver, this run proves nothing\n");
		return 3;
	}
	if (!sh->nested) {
		printf("VERDICT: transactions ran but the nested callback path did not\n");
		return 4;
	}
	printf("VERDICT: surface reached, nested path exercised\n");
	return 0;
}
