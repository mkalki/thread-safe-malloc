# Tasks and tests
1. Region setup, alignment helpers, malloc by bumping top. Test: alignment for sizes 1 to 4096.
2. free and free list. Test: a freed block is reused.
3. Split and coalesce. Test: free three neighbours in every order, then allocate one large block at the same address.
4. realloc. Test: contents preserved when growing and shrinking; NULL and 0 cases.
5. Error cases. Test: `my_malloc(SIZE_MAX)` returns NULL.
6. Mutex. Test: 8 threads, random alloc/free with a byte pattern checked before free.
7. CI workflow running test, asan, tsan, valgrind.
8. Benchmark.
9. CUDA comparison (Google Colab GPU works): `malloc` vs. `cudaMallocHost`, `cudaMemcpy` for 1 MB to 256 MB, call `cudaDeviceSynchronize()` before stopping the timer, discard a warm-up run.

## CI
```yaml
name: ci
on: [push, pull_request]
jobs:
  test:
    runs-on: ubuntu-24.04
    steps:
      - uses: actions/checkout@v4
      - run: sudo apt-get update && sudo apt-get install -y valgrind
      - run: make test
      - run: make asan
      - run: make tsan
      - run: make valgrind
```
