#include "check.h"

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

/*
 * E45: fork() while another thread is inside the allocator.
 *
 * fork copies only the calling thread. If another thread held heap_lock at
 * that moment, the child gets a locked mutex whose owner does not exist,
 * and its first my_malloc waits forever. The pthread_atfork handlers in
 * myalloc.c take heap_lock before fork and release it in parent and child.
 *
 * A worker thread keeps calling my_malloc/my_free, so heap_lock is held a
 * large share of the time. The main thread forks FORKS times. Each child
 * allocates, writes, frees and checks the heap under alarm(): a child that
 * hangs is killed by SIGALRM and the test fails.
 */
#define FORKS 100
#define CHILD_TIMEOUT_S 2

static atomic_int stop;

static void *worker(void *arg) {
    (void)arg;
    while (!atomic_load(&stop)) {
        void *p = my_malloc(64);
        void *q = my_malloc(200);
        my_free(p);
        my_free(q);
    }
    return NULL;
}

/* Runs in the child: the only thread left is the one that called fork. */
static int child_work(void) {
    alarm(CHILD_TIMEOUT_S);
    unsigned char *p = my_malloc(100);
    if (p == NULL) return 1;
    memset(p, 0x5A, 100);
    my_free(p);
    return my_heap_check() == MYALLOC_HEAP_OK ? 0 : 2;
}

int main(void) {
    pthread_t t;
    CHECK(pthread_create(&t, NULL, worker, NULL) == 0, "pthread_create");
    int failed = 0;
    for (int i = 0; i < FORKS && !failed; i++) {
        fflush(stdout);
        fflush(stderr);
        pid_t pid = fork();
        if (pid < 0) {
            failed = 1;
            fprintf(stderr, "FAIL fork %d: fork failed\n", i);
            break;
        }
        if (pid == 0) {
            _exit(child_work());
        }
        int status = 0;
        if (waitpid(pid, &status, 0) != pid) {
            failed = 1;
            fprintf(stderr, "FAIL fork %d: waitpid\n", i);
        } else if (WIFSIGNALED(status) && WTERMSIG(status) == SIGALRM) {
            failed = 1;
            fprintf(stderr, "FAIL fork %d: child hung for %d s (inherited a locked heap_lock)\n",
                    i, CHILD_TIMEOUT_S);
        } else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            failed = 1;
            fprintf(stderr, "FAIL fork %d: child status 0x%x\n", i, status);
        }
    }
    atomic_store(&stop, 1);
    CHECK(pthread_join(t, NULL) == 0, "pthread_join");
    HEAP_OK();
    CHECK(!failed, "fork test failed");
    puts("fork: ok");
    return 0;
}
