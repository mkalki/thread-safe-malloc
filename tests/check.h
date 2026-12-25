#ifndef TEST_CHECK_H
#define TEST_CHECK_H

#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

#include "myalloc.h"

/* Fail the test with file, line and a printf-style message. */
#define CHECK(cond, ...)                                         \
    do {                                                         \
        if (!(cond)) {                                           \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                        \
            fputc('\n', stderr);                                 \
            return 1;                                            \
        }                                                        \
    } while (0)

/* R11: run the heap checker after every allocator operation. */
#define HEAP_OK() CHECK(my_heap_check() == 0, "my_heap_check failed")

/*
 * Run fn in a forked child so it starts with a fresh, empty heap.
 * Blocks freed by one scenario then cannot satisfy the next one's
 * allocations. Returns 0 if fn returned 0 and the child exited normally.
 */
static inline int run_isolated(const char *name, int (*fn)(void)) {
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "FAIL %s: fork failed\n", name);
        return 1;
    }
    if (pid == 0) {
        _exit(fn() == 0 ? 0 : 1);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "FAIL %s (child status 0x%x)\n", name, status);
        return 1;
    }
    return 0;
}

#endif /* TEST_CHECK_H */
