# Design decisions
One row per decision: what was chosen, what was rejected, and the trade-off.

| **Date** | **Decision** | **Alternative rejected** | **Trade-off** |
|---|---|---|---|
| 2026-12-24 | Run TSan under setarch -R | Lower vm.mmap_rnd_bits system-wide | Affects only the test run, but may be blocked in containers |
| 2026-12-25 | GNU Make with one loop that builds every `tests/test_*.c` into its own binary | One test binary with all tests | A crash in one test does not hide the others; costs one link per test |
| 2026-12-25 | Separate build directories per variant (`build/plain`, `build/asan`, ...) | One directory, rebuilt per target | Sanitizer and plain objects never mix; uses more disk |
| 2026-12-25 | Tests at `-g -O0`, benchmark at `-O2` | Tests at `-O2` | Readable gdb sessions in tests; the benchmark still measures optimized code |
| 2026-12-25 | `make cuda` fails with a clear message when `nvcc` is missing | Leave the target out until Prompt 12 | The target exists from the start, as AGENTS.md lists it; CI never calls it |
| 2026-12-25 | Stubs for all six API functions from Prompt 1 | Declare functions only as each prompt implements them | Tests can call `my_heap_check()` from day one; the stub always reports "consistent" until Prompt 4 |
| 2026-12-25 | One 256 MiB `mmap` region, reserved on the first `my_malloc` | `sbrk`, or several mmap chunks | Separate from glibc's heap and simple pointer math; fixed size, never returned to the OS |
| 2026-12-25 | First header at region start + 8 | Header at offset 0 | Payload = header + 8 lands on a multiple of 16; wastes 8 bytes once |
| 2026-12-25 | Reject `size > region size` before any arithmetic | Check `size + 16 + 15` for overflow with `SIZE_MAX` math | One comparison covers both overflow and "can never fit" |
| 2026-12-25 | Lazy init with `pthread_once` for now | Init under the global mutex (PRD R5) | Correct for one-time setup today; Prompt 9 moves it under the lock |
| 2026-12-25 | Test mmap failure with `RLIMIT_AS` in a forked child | A function-pointer hook around `mmap` | No test-only code in the allocator; the limit is relative to current size so sanitizers keep working |
| 2026-12-25 | `test_blocks` reads header words directly | Wait for `my_heap_dump` (Prompt 4) | Checks E7 now; the test depends on the block layout on purpose |
