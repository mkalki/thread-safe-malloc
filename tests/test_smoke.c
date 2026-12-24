#include "myalloc.h"

#include <stdio.h>

/* Smoke test: API links, my_malloc(0) is NULL (R6), my_free(NULL) is a no-op (R7). */
int main(void) {
    if (my_malloc(0) != NULL) {
        fprintf(stderr, "FAIL: my_malloc(0) must return NULL\n");
        return 1;
    }
    my_free(NULL);
    puts("smoke: ok");
    return 0;
}
