#include "check.h"

#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

/*
 * R7 with -DMYALLOC_DEBUG (the Makefile adds it for test_debug_*.c):
 * each kind of bad free prints a message and calls abort().
 * Each case runs in a forked child; the parent checks it died of SIGABRT.
 * my_free(NULL) and a valid free must NOT abort.
 */

enum bad { DOUBLE_FREE, OUTSIDE, MISALIGNED, INTERIOR, VALID, NULL_PTR };

static const char *names[] = {"double free", "outside", "misaligned",
                              "interior", "valid free", "free(NULL)"};

static void run_case(enum bad kind) {
    /* No core file from the expected abort. */
    struct rlimit no_core = {0, 0};
    setrlimit(RLIMIT_CORE, &no_core);

    unsigned char *a = my_malloc(256);
    if (a == NULL || my_heap_check() != 0) {
        _exit(2);
    }
    memset(a, 0, 256);
    int on_stack = 0;
    switch (kind) {
    case DOUBLE_FREE:
        my_free(a);
        if (my_heap_check() != 0) {
            _exit(3);
        }
        my_free(a); /* aborts */
        break;
    case OUTSIDE: my_free(&on_stack); break;
    case MISALIGNED: my_free(a + 1); break;
    case INTERIOR: my_free(a + 32); break;
    case VALID: my_free(a); break;
    case NULL_PTR: my_free(NULL); break;
    }
    /* Only the non-aborting cases get here. */
    if (my_heap_check() != 0) {
        _exit(3);
    }
    _exit(0);
}

static int expect(enum bad kind, int should_abort) {
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    CHECK(pid >= 0, "fork failed");
    if (pid == 0) {
        run_case(kind);
    }
    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid, "waitpid failed");
    if (should_abort) {
        CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT,
              "%s: expected abort, got status 0x%x", names[kind], status);
    } else {
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
              "%s: expected normal exit, got status 0x%x", names[kind], status);
    }
    return 0;
}

int main(void) {
    if (expect(DOUBLE_FREE, 1) || expect(OUTSIDE, 1) || expect(MISALIGNED, 1) ||
        expect(INTERIOR, 1) || expect(VALID, 0) || expect(NULL_PTR, 0)) {
        return 1;
    }
    HEAP_OK();
    puts("debug_free: ok");
    return 0;
}
