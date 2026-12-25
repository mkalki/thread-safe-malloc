#ifndef TEST_CHECK_H
#define TEST_CHECK_H

#include <stdio.h>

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

#endif /* TEST_CHECK_H */
