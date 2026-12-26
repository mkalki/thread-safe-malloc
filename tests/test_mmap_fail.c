#include "check.h"

#include <errno.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

/*
 * E2: mmap failure returns NULL with ENOMEM and does not crash.
 *
 * A forked child caps its own address space (RLIMIT_AS) at its current size
 * plus 64 MiB, so the allocator's 256 MiB mmap really fails. The cap is
 * relative to the current size because ASan, TSan and Valgrind already map a
 * lot of memory; a fixed small cap would break them before our call.
 * The child reports through its exit code only, so nothing after the cap
 * needs extra memory.
 */

enum { OK = 0, NO_STATM = 10, NO_LIMIT, GOT_PTR, NOT_ENOMEM, GOT_PTR_AGAIN, NOT_ENOMEM_AGAIN, HEAP_BAD,
       GOT_BIG, BIG_NOT_ENOMEM };

static int child(void) {
    unsigned long vm_pages = 0;
    FILE *f = fopen("/proc/self/statm", "r");
    if (f == NULL || fscanf(f, "%lu", &vm_pages) != 1) {
        return NO_STATM;
    }
    fclose(f);

    struct rlimit rl;
    if (getrlimit(RLIMIT_AS, &rl) != 0) {
        return NO_LIMIT;
    }
    rl.rlim_cur = (rlim_t)vm_pages * (rlim_t)sysconf(_SC_PAGESIZE) + (rlim_t)64 * 1024 * 1024;
    if (setrlimit(RLIMIT_AS, &rl) != 0) {
        return NO_LIMIT;
    }

    errno = 0;
    if (my_malloc(16) != NULL) {
        return GOT_PTR;
    }
    if (errno != ENOMEM) {
        return NOT_ENOMEM;
    }
    if (my_heap_check() != 0) {
        return HEAP_BAD;
    }
    /* Initialisation runs once; a second call must fail the same way, not crash. */
    errno = 0;
    if (my_malloc(16) != NULL) {
        return GOT_PTR_AGAIN;
    }
    if (errno != ENOMEM) {
        return NOT_ENOMEM_AGAIN;
    }
    if (my_heap_check() != 0) {
        return HEAP_BAD;
    }
    /* E47: the direct-mmap path for a large request fails the same way. */
    errno = 0;
    if (my_malloc(MYALLOC_MAX_REGION_REQUEST + 1) != NULL) {
        return GOT_BIG;
    }
    if (errno != ENOMEM) {
        return BIG_NOT_ENOMEM;
    }
    if (my_heap_check() != 0) {
        return HEAP_BAD;
    }
    return OK;
}

int main(void) {
    fflush(stdout);
    pid_t pid = fork();
    CHECK(pid >= 0, "fork failed");
    if (pid == 0) {
        _exit(child());
    }

    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid, "waitpid failed");
    CHECK(WIFEXITED(status), "child crashed (signal %d)",
          WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    CHECK(WEXITSTATUS(status) == OK, "child failed with code %d", WEXITSTATUS(status));

    puts("mmap_fail: ok");
    return 0;
}
