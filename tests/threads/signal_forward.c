/*
 * Tests of signals that are forwarded to other threads.
 *
 * They do not depend on timing. The main thread blocks the signal, so a
 * forwarded one stays pending until the test takes it. Every test runs in a
 * process of its own.
 */

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "ucode/lib.h"
#include "ucode/vm.h"

#define check(cond) do {                                              \
	if (!(cond)) {                                                \
		fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #cond); \
		_exit(1);                                             \
	}                                                             \
} while (0)

static uc_vm_t vms[2];
static atomic_int calls[2];
static atomic_int other_ready, other_stop;
static pthread_t other;

static uc_value_t *
count(uc_vm_t *vm, size_t nargs)
{
	(void)nargs;
	atomic_fetch_add(&calls[vm - vms], 1);

	return NULL;
}

static void
invoke(uc_vm_t *vm, const char *name, uc_value_t *arg1, uc_value_t *arg2)
{
	ucv_put(uc_vm_invoke(vm, name, 2, arg1, arg2));
	check(vm->exception.type == EXCEPTION_NONE);
	ucv_put(arg1);
	ucv_put(arg2);
}

static void
vm_start(int i, int sig)
{
	uc_vm_init(&vms[i], NULL);
	uc_stdlib_load(uc_vm_scope_get(&vms[i]));
	invoke(&vms[i], "signal", ucv_int64_new(sig), ucv_cfunction_new("count", count));
}

static int
dispatch(int i)
{
	check(uc_vm_signal_dispatch(&vms[i]) == EXCEPTION_NONE);

	return calls[i];
}

static void
block(int how, int sig)
{
	sigset_t set;

	sigemptyset(&set);
	sigaddset(&set, sig);
	check(pthread_sigmask(how, &set, NULL) == 0);
}

static bool
pending(int sig)
{
	sigset_t set;

	check(sigpending(&set) == 0);

	return sigismember(&set, sig);
}

/* Lets the handler run for a pending signal. */
static void
deliver(int sig)
{
	block(SIG_UNBLOCK, sig);
	block(SIG_BLOCK, sig);
	check(!pending(sig));
}

static void *
raise_main(void *arg)
{
	int sig = *(int *)arg;

	block(SIG_UNBLOCK, sig);
	raise(sig);

	return NULL;
}

/* The signal is delivered to a thread without a VM and forwarded from there. */
static void
raise_elsewhere(int sig)
{
	pthread_t thread;

	check(pthread_create(&thread, NULL, raise_main, &sig) == 0);
	check(pthread_join(thread, NULL) == 0);
}

/* The signal comes from another process and is delivered to this thread. */
static void
raise_here(int sig)
{
	pid_t pid;

	block(SIG_UNBLOCK, sig);
	pid = fork();
	check(pid >= 0);

	if (pid == 0)
		_exit(kill(getppid(), sig) != 0);

	check(waitpid(pid, NULL, 0) == pid);
	block(SIG_BLOCK, sig);
}

static void *
other_main(void *arg)
{
	int sig = *(int *)arg;

	vm_start(1, sig);
	block(SIG_UNBLOCK, sig);
	atomic_store(&other_ready, 1);

	while (!atomic_load(&other_stop)) {
		dispatch(1);
		usleep(1000);
	}

	uc_vm_free(&vms[1]);

	return NULL;
}

/* Starts a second thread with a VM. */
static void
other_start(int sig)
{
	static int arg;

	arg = sig;
	check(pthread_create(&other, NULL, other_main, &arg) == 0);

	while (!atomic_load(&other_ready))
		usleep(1000);
}

/* Stops the thread after it had enough time for a call too many. */
static int
other_finish(void)
{
	usleep(100000);
	atomic_store(&other_stop, 1);
	check(pthread_join(other, NULL) == 0);

	return calls[1];
}

/* One of two VMs in a thread is freed while the signal is on its way. */
static void
test_two_vms(void)
{
	vm_start(0, SIGUSR1);
	vm_start(1, SIGUSR1);
	raise_elsewhere(SIGUSR1);
	check(pending(SIGUSR1));
	check(dispatch(1) == 1);
	uc_vm_free(&vms[0]);
	deliver(SIGUSR1);
	check(dispatch(1) == 1);
	uc_vm_free(&vms[1]);
}

/* The only VM of a thread is freed while the signal is on its way. */
static void
test_last_vm(void)
{
	vm_start(0, SIGUSR1);
	other_start(SIGUSR1);
	raise_elsewhere(SIGUSR1);
	check(pending(SIGUSR1));

	while (atomic_load(&calls[1]) == 0)
		usleep(1000);

	uc_vm_free(&vms[0]);
	deliver(SIGUSR1);
	check(other_finish() == 1);
}

static void
take_pending(int sig)
{
	sigset_t set;
	int got;

	sigemptyset(&set);
	sigaddset(&set, sig);
	check(pending(sig));
	check(sigwait(&set, &got) == 0);
}

/* A forwarded signal is taken without the handler, as system() does. The next
 * one must be recognized, no matter where it is delivered. */
static void
test_sigwait(void)
{
	vm_start(0, SIGUSR1);
	raise_elsewhere(SIGUSR1);
	take_pending(SIGUSR1);
	check(dispatch(0) == 1);
	raise_elsewhere(SIGUSR1);
	take_pending(SIGUSR1);
	check(dispatch(0) == 2);
	raise_here(SIGUSR1);
	check(dispatch(0) == 3);
	uc_vm_free(&vms[0]);
}

/* A pending signal is discarded when it is ignored. */
static void
test_ignore(void)
{
	vm_start(0, SIGUSR1);
	raise_elsewhere(SIGUSR1);
	check(pending(SIGUSR1));
	check(dispatch(0) == 1);
	invoke(&vms[0], "signal", ucv_int64_new(SIGUSR1), ucv_string_new("ignore"));
	check(!pending(SIGUSR1));
	invoke(&vms[0], "signal", ucv_int64_new(SIGUSR1), ucv_cfunction_new("count", count));
	raise_here(SIGUSR1);
	check(dispatch(0) == 2);
	uc_vm_free(&vms[0]);
}

/* In a forked child, the thread that called fork() has a new ID. */
static void
test_fork(void)
{
	int status;
	pid_t pid;

	vm_start(0, SIGUSR1);
	pid = fork();
	check(pid >= 0);

	if (pid == 0) {
		raise_elsewhere(SIGUSR1);
		check(pending(SIGUSR1));
		deliver(SIGUSR1);
		_exit(dispatch(0) != 1);
	}

	check(waitpid(pid, &status, 0) == pid && status == 0);
	check(dispatch(0) == 0);
	uc_vm_free(&vms[0]);
}

/* Linux drops the details of a signal when this limit is reached. The threads
 * must not send it to each other forever then. */
static void
test_limit(void)
{
#ifdef RLIMIT_SIGPENDING
	const struct rlimit limit = { 0, 0 };

	check(setrlimit(RLIMIT_SIGPENDING, &limit) == 0);
#endif

	vm_start(0, SIGUSR1);
	other_start(SIGUSR1);
	raise_elsewhere(SIGUSR1);
	check(pending(SIGUSR1));
	deliver(SIGUSR1);
	check(dispatch(0) >= 1);
	check(other_finish() >= 1);
	check(!pending(SIGUSR1));
	uc_vm_free(&vms[0]);
}

int
main(void)
{
	static void (*const tests[])(void) = {
		test_two_vms, test_last_vm, test_sigwait, test_ignore, test_fork, test_limit
	};
	int status, failed = 0;
	size_t i;
	pid_t pid;

	for (i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
		pid = fork();

		if (pid == 0) {
			alarm(30);
			block(SIG_BLOCK, SIGUSR1);
			tests[i]();
			_exit(0);
		}

		if (pid < 0 || waitpid(pid, &status, 0) != pid || status != 0) {
			fprintf(stderr, "signal forward: test %zu failed\n", i + 1);
			failed = 1;
		}
	}

	return failed;
}
