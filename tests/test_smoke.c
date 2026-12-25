#include "check.h"

/*
 * Smoke test: the API links, my_malloc(0) is NULL (R6), my_free(NULL) is a
 * no-op (R7), and my_heap_check() runs after every operation (R11).
 * my_heap_check is a stub until Prompt 4, so HEAP_OK cannot fail yet.
 */
int main(void) {
    CHECK(my_malloc(0) == NULL, "my_malloc(0) must return NULL");
    HEAP_OK();
    my_free(NULL);
    HEAP_OK();
    puts("smoke: ok");
    return 0;
}
