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
| 2026-12-25 | Doubly linked free list | Singly linked list | O(1) removal of any node (needed when coalescing removes a neighbour); costs 8 more bytes, which fit in the 32-byte minimum block |
| 2026-12-25 | LIFO push at the head | Address-ordered list | O(1) free and good cache reuse of recently freed blocks; more fragmentation than address order |
| 2026-12-25 | First fit | Best fit | Stops at the first block that fits, usually fast; can waste a big block on a small request (worse until splitting exists) |
| 2026-12-25 | Free-list links stored in the free block's payload | A separate node array | No extra memory and no malloc inside the allocator; a use-after-free write can corrupt the list |
| 2026-12-25 | Validate a free with range, alignment, header-size and header == footer checks | Keep a table of every allocated pointer | Constant time and no extra memory; cannot catch every interior or stale pointer |
| 2026-12-25 | `MYALLOC_DEBUG` reports with `write(2)` and calls `abort()` | `fprintf(stderr, ...)` | `write` cannot call malloc; the message is plain text only |
| 2026-12-25 | Tests run each scenario in a forked child (`run_isolated`) | One shared heap across scenarios | Each scenario starts from an empty free list, so earlier frees cannot make a test pass by accident |
| 2026-12-25 | `my_heap_check` returns a numbered code per invariant (`MYALLOC_HEAP_*`) | Return only 0 or -1 | Tests can prove the right rule fired; adds 9 constants to the public header |
| 2026-12-25 | The checker reports with `write(2)` and a hand-built line | `fprintf(stderr, ...)` | No stdio (which may call malloc) inside allocator code; the message format is fixed |
| 2026-12-25 | Bounds-check every size before using it to find the footer or the next block | Trust the header | A corrupted size cannot make the checker read outside the heap or loop forever |
| 2026-12-25 | Detect list cycles with the `prev` symmetry check plus a length limit | Mark visited nodes, or an O(n²) membership search | O(n) and no extra memory; relies on `head.prev == NULL` |
| 2026-12-25 | `my_heap_dump` uses stdio on the caller's `FILE *` | `write(2)` | The API takes a `FILE *`; dump is a debug tool, not called from allocation paths |
| 2026-12-25 | All deliberate corruption lives in `test_corrupt.c`, one forked child per case | Corrupt inside the normal tests | E35: normal tests never see a damaged heap; each case is repaired and re-checked |
| 2026-12-26 | Split only when the remainder is at least 32 (`MIN_BLOCK`) | Always split, or split above a larger threshold such as 64 | Every remainder can hold its free-list links; a 16-byte remainder stays inside the allocated block as waste |
| 2026-12-26 | Keep the front of the block, free the back | Keep the back, free the front | The returned pointer stays at the old block's start and only one new header is written; the remainder is always next to the allocated part |
| 2026-12-26 | Push the remainder on the list head | Put it back at the old block's list position | Same O(1) LIFO push as free; list order changes after a split |
| 2026-12-26 | One `take_block` helper does unlink, split and mark | Inline the split in `my_malloc` | Realloc's shrink path can reuse it later; one place to read the split formula |
| 2026-12-27 | Immediate coalescing in `my_free` with boundary tags | Deferred coalescing (merge only when malloc finds no fit) | The heap never holds two adjacent free blocks, so the checker can enforce it; each free costs two neighbour reads |
| 2026-12-27 | Merge next first, then previous, then one `set_block` for the final size | Write header and footer after each merge | One write of the final header and footer; the merged block starts at the previous block when it was free |
| 2026-12-27 | Skip the previous check for the first block by comparing with `first_header()` | Write a fake "allocated" footer (prologue) in the pad word | No special word to remember or protect; one comparison per free |
| 2026-12-27 | A merged block that ends at `top` is absorbed (`top = header`), not listed | Keep it on the free list | Memory returns to bump allocation and the list stays shorter; the checker does not yet verify "no free block next to top" |
| 2026-12-27 | Spacer blocks in `test_free.c` keep the freed blocks apart | Rewrite the tests around merged blocks | The LIFO, first-fit and removal assertions stay exactly as they were |
| 2026-12-28 | Public `my_malloc`, `my_free`, `my_realloc` are thin wrappers over `malloc_unlocked`, `free_unlocked`, `realloc_unlocked` | Have realloc call the public functions | When the lock arrives, realloc's move path already calls only unlocked helpers, so it can never lock twice (E32) |
| 2026-12-28 | New `trim_block` for shrink and grow, instead of reusing `take_block` | Reuse `take_block` (planned in step 5) | `take_block` starts with `list_remove` on a free block; realloc's block is allocated and not on the list. `trim_block` releases the tail through coalescing, so a tail next to a free block merges with it |
| 2026-12-28 | `release_block` (coalesce, then absorb into `top` or push) shared by free and trim | Copy the three lines into `trim_block` | One place for "give a free block back"; a shrunk tail next to `top` goes back to `top` |
| 2026-12-28 | Grow in place only into a free next block; a block at `top` moves | Also grow into `top` by moving `top` up | Matches E26 and the PRD; growing into `top` would avoid a copy for the last block but adds a third grow case |
| 2026-12-28 | Check `size > region size` before anything else in realloc | Let `malloc_unlocked` reject it | `request_to_block(size)` would overflow for `SIZE_MAX` before the grow check; the early return also leaves the old block untouched |
| 2026-12-28 | Realloc of an invalid or freed pointer returns NULL with `EINVAL` (abort in `MYALLOC_DEBUG`) | Treat it as malloc, or crash | Same best-effort policy as `my_free` (R7); the PRD does not define this case |
| 2026-12-29 | Overflow check by division: `size > SIZE_MAX / nmemb` | Multiply, then check `total / nmemb != size`, or `__builtin_mul_overflow` | Never forms an overflowing product, plain C11, one line the owner can explain; costs one division per call |
| 2026-12-29 | `memset` exactly `nmemb * size` bytes, always | Zero the whole block payload, or skip zeroing for memory from `top` | Only the bytes the caller can see are guaranteed zero; memory from `top` can be dirty after `top` moves down, so skipping is wrong |
| 2026-12-29 | `my_calloc` calls `malloc_unlocked` and returns NULL for 0 items or 0 bytes | Return a minimal block, like glibc | Same rule as `my_malloc(0)` (E28); one rule to remember |
| 2026-12-30 | One global `pthread_mutex_t heap_lock`, statically initialized with `PTHREAD_MUTEX_INITIALIZER` | Per-thread arenas, or a lock created in an init function | Simple and deadlock-free, and the lock exists before the first call, so no init race; threads serialize on every call |
| 2026-12-30 | Each public function locks once and calls one `*_unlocked` helper; helpers never lock | Recursive mutex so realloc may call `my_malloc` | No nested locking, so realloc cannot deadlock (E32); a recursive mutex would hide the design error and costs more per lock |
| 2026-12-30 | Region init under `heap_lock` with an `init_done` flag, replacing `pthread_once` | Keep `pthread_once` inside the lock | PRD R5 asks for init under the lock; one mechanism instead of two; `init_done` is set even if `mmap` fails, so failure is not retried (same as `pthread_once`) |
| 2026-12-30 | `my_heap_check` and `my_heap_dump` also take the lock | Allow them only after threads join | E33: a checker that walks the heap while another thread splits a block would read half-written headers; the stress test calls it from all 8 threads |
| 2026-12-30 | Stress test uses a per-thread xorshift generator and a barrier start | `rand()` and plain `pthread_create` | `rand()` shares hidden state between threads (a data race or a lock); the barrier makes all 8 threads hit the allocator together |
