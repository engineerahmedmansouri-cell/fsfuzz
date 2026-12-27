// SPDX-License-Identifier: GPL-2.0
/*
 * binder_exerciser - drive binder transactions with varying scheduling
 * priorities to exercise the Android-only priority inheritance code in
 * drivers/android/binder.c: binder_transaction_priority(),
 * binder_do_set_priority() and the PENDING/SET/ABORT state machine.
 *
 * The parent becomes the binder context manager (handle 0) and answers
 * transactions. N children send synchronous transactions with different
 * policies, some carrying a binder object so the server calls back into the
 * child before replying (nested transaction -> BINDER_PRIO_ABORT path).
 *
 * Usage: binder_exerciser <seconds> [children]
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <pthread.h>
#include <unistd.h>

/* The real UAPI header, vendored so that no constant in this file can drift
 * from the driver's ABI again. The first version of this exerciser hand-wrote
 * BINDER_TYPE_BINDER/HANDLE and got them wrong, which made the driver reject
 * every transaction and produced a "0 transactions" run that looked like the
 * driver refusing the workload rather than our own bug.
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
	printf("DIAG opened %s fd=%d\n", paths[i], fd);
	map = mmap(NULL, MAP_SIZE, PROT_READ, MAP_PRIVATE | MAP_NORESERVE, fd, 0);
	if (map == MAP_FAILED) {
		printf("DIAG mmap failed: %s\n", strerror(errno));
		close(fd);
		return -1;
	}
	printf("DIAG mmap ok at %p\n", map);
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
	unsigned long txn, reply, nested, err;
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
		fbo->flags = 0x7f;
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
		sh->err++;
		if (sh->err < 4)
			printf("DIAG BC_TRANSACTION write failed: %s\n", strerror(errno));
		return -1;
	}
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
		fbo->flags = 0x7f;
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
		sh->err++;
		if (sh->err < 4)
			printf("DIAG BC_REPLY write failed: %s\n", strerror(errno));
		return -1;
	}
	return 0;
}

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
}

static void handle_read(int fd, uint8_t *rbuf, binder_size_t consumed, int is_server,
			unsigned int *seed)
{
	uint8_t *p = rbuf, *endp = rbuf + consumed;
	/* A binder thread may only reply to the transaction on top of its stack.
	 * After the server sends the nested call, the nested transaction is on
	 * top, so the outer reply has to wait for BR_REPLY of the nested one.
	 * The first version replied immediately and would have failed with
	 * BR_FAILED_REPLY / "reply to wrong transaction" every time.
	 */
	static __thread int awaiting_nested;
	static __thread binder_uintptr_t outer_buf;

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
				sh->txn++;
				if (is_server && !awaiting_nested && (*seed & 1) &&
				    tr->offsets_size >= sizeof(binder_size_t) &&
				    tr->data_size >= sizeof(struct flat_binder_object)) {
					const struct flat_binder_object *fbo =
						(const void *)(uintptr_t)tr->data.ptr.buffer;

					if (fbo && fbo->hdr.type == BINDER_TYPE_HANDLE) {
						awaiting_nested = 1;
						outer_buf = tr->data.ptr.buffer;
						sh->nested++;
						send_txn(fd, fbo->handle, 1, 0, 0);
						(*seed)++;
						continue;
					}
				}
				reply_txn(fd, is_server ? 0x1000 : 0x3000);
				sh->reply++;
				if (tr->data.ptr.buffer)
					free_buffer(fd, tr->data.ptr.buffer);
			} else {
				sh->reply++;
				if (tr->data.ptr.buffer)
					free_buffer(fd, tr->data.ptr.buffer);
				if (awaiting_nested) {
					awaiting_nested = 0;
					reply_txn(fd, 0x1000);
					sh->reply++;
					if (outer_buf) {
						free_buffer(fd, outer_buf);
						outer_buf = 0;
					}
				}
			}
			(*seed)++;
		} else if (cmd == BR_ERROR) {
			p += sizeof(uint32_t);
			sh->err++;
		} else if (cmd == BR_FAILED_REPLY || cmd == BR_DEAD_REPLY) {
			sh->err++;
		} else if (cmd == BR_INCREFS || cmd == BR_ACQUIRE ||
			   cmd == BR_RELEASE || cmd == BR_DECREFS) {
			p += sizeof(struct binder_ptr_cookie);
		}
	}
}

static void run_server(int fd, int seconds)
{
	uint8_t rbuf[RX_SIZE];
	time_t end = time(NULL) + seconds;
	unsigned int seed = 1;
	while (time(NULL) < end) {
		struct binder_write_read bwr;

		memset(&bwr, 0, sizeof(bwr));
		bwr.read_buffer = (binder_uintptr_t)rbuf;
		bwr.read_size = sizeof(rbuf);
		if (ioctl(fd, BINDER_WRITE_READ, &bwr) != 0)
			continue;
		handle_read(fd, rbuf, bwr.read_consumed, 1, &seed);
	}
}

static void run_client(int fd, int id, int seconds)
{
	uint8_t rbuf[RX_SIZE];
	time_t end = time(NULL) + seconds;
	unsigned int seed = id * 7919 + 1;
	while (time(NULL) < end) {
		struct binder_write_read bwr;

		set_prio(seed++);
		send_txn(fd, 0, (uint32_t)seed, 0, 0x2000 + (seed & 0xff));
		if ((seed & 3) == 0)
			send_txn(fd, 0, (uint32_t)seed, 1, 0);
		memset(&bwr, 0, sizeof(bwr));
		bwr.read_buffer = (binder_uintptr_t)rbuf;
		bwr.read_size = sizeof(rbuf);
		if (ioctl(fd, BINDER_WRITE_READ, &bwr) != 0) {
			if (!sh->err)
				printf("DIAG child %d read failed: %s\n", id,
				       strerror(errno));
			sh->err++;
			continue;
		}
		handle_read(fd, rbuf, bwr.read_consumed, 0, &seed);
	}
	close(fd);
}

struct thread_arg {
	int fd;
	int id;
	int seconds;
};

static void *server_main(void *arg)
{
	struct thread_arg *a = arg;

	run_server(a->fd, a->seconds);
	return NULL;
}

static void *client_main(void *arg)
{
	struct thread_arg *a = arg;

	run_client(a->fd, a->id, a->seconds);
	return NULL;
}

int main(int argc, char **argv)
{
	int seconds = argc > 1 ? atoi(argv[1]) : 60;
	int nclients = argc > 2 ? atoi(argv[2]) : 4;
	pthread_t srv, cli[16];
	struct thread_arg sargs, cargs[16];
	int fd_srv, fd_cli, i;
	int32_t zero = 0;
	uint32_t enter = BC_ENTER_LOOPER;

	if (nclients > 16)
		nclients = 16;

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

	fd_cli = binder_open();
	if (fd_cli < 0) {
		printf("SURFACE_NOT_REACHED: second open (client proc) failed: %s\n",
		       strerror(errno));
		return 2;
	}
	printf("DIAG client proc ready\n");

	sargs.fd = fd_srv;
	sargs.id = 0;
	sargs.seconds = seconds;
	if (pthread_create(&srv, NULL, server_main, &sargs) != 0) {
		printf("DIAG server thread failed\n");
		return 1;
	}
	usleep(200000);
	for (i = 0; i < nclients; i++) {
		cargs[i].fd = fd_cli;
		cargs[i].id = i + 1;
		cargs[i].seconds = seconds;
		if (pthread_create(&cli[i], NULL, client_main, &cargs[i]) != 0) {
			printf("DIAG client thread %d failed\n", i);
			return 1;
		}
	}
	pthread_join(srv, NULL);
	for (i = 0; i < nclients; i++)
		pthread_join(cli[i], NULL);
	printf("SUMMARY txn=%lu reply=%lu nested=%lu err=%lu\n",
	       sh->txn, sh->reply, sh->nested, sh->err);
	if (!sh->txn) {
		printf("VERDICT: nothing reached the driver, this run proves nothing\n");
		return 3;
	}
	if (!sh->nested)
		printf("VERDICT: transactions ran but the nested callback path did not\n");
	else
		printf("VERDICT: surface reached, nested path exercised\n");
	return 0;
}
