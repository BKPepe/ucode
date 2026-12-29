/*
 * Test of fork() while another thread is in the signal handler.
 *
 * The child has only the thread that called fork(). It must not wait for the
 * other one when it removes its VM.
 */

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "ucode/lib.h"
#include "ucode/vm.h"

#define CHILD_COUNT 200

static atomic_int raise_stop;

static uc_value_t *
ignore(uc_vm_t *vm, size_t nargs)
{
	(void)vm;
	(void)nargs;

	return NULL;
}

static void *
raise_main(void *arg)
{
	(void)arg;

	while (!atomic_load(&raise_stop))
		raise(SIGUSR1);

	return NULL;
}

int
main(void)
{
	uc_value_t *name, *handler;
	pthread_t thread;
	sigset_t set;
	uc_vm_t vm;
	pid_t pid;
	int i, status, failed = 0;

	memset(&vm, 0, sizeof(vm));
	uc_vm_init(&vm, NULL);
	uc_stdlib_load(uc_vm_scope_get(&vm));

	name = ucv_string_new("USR1");
	handler = ucv_cfunction_new("ignore", ignore);
	ucv_put(uc_vm_invoke(&vm, "signal", 2, name, handler));
	ucv_put(handler);
	ucv_put(name);

	if (vm.exception.type != EXCEPTION_NONE ||
	    pthread_create(&thread, NULL, raise_main, NULL) != 0) {
		fprintf(stderr, "signal fork: setup failed\n");
		return 1;
	}

	/* Only the other thread shall run the signal handler. */
	sigemptyset(&set);
	sigaddset(&set, SIGUSR1);
	pthread_sigmask(SIG_BLOCK, &set, NULL);

	for (i = 0; i < CHILD_COUNT && !failed; i++) {
		pid = fork();

		if (pid == 0) {
			alarm(10);
			uc_vm_free(&vm);
			_exit(0);
		}

		if (pid < 0 || waitpid(pid, &status, 0) != pid || status != 0) {
			fprintf(stderr, "signal fork: child %d failed\n", i + 1);
			failed = 1;
		}
	}

	atomic_store(&raise_stop, 1);
	pthread_join(thread, NULL);
	uc_vm_free(&vm);

	return failed;
}
