# Learning log
What each prompt taught, in plain terms.

## Prompt 1: Project skeleton
- `-Werror` turns every warning into a build failure. An unused variable or a missing return then stops the build instead of scrolling past.
- `-D_DEFAULT_SOURCE` is needed with `-std=c11` because strict C11 hides POSIX names such as `MAP_ANONYMOUS`.
- Each sanitizer build goes to its own directory. Objects built with `-fsanitize=thread` must not be linked with plain or ASan objects.
- On this WSL kernel, TSan aborted with "unexpected memory mapping". The cause is high ASLR entropy, not our code. Running the test with ASLR off (`setarch -R`) fixed it.
- A stub that always returns "OK" proves only that the code links. The smoke test passing says nothing about allocator correctness yet.

## Prompt 2: Region, alignment and malloc
- `mmap` signals failure with `MAP_FAILED` (that is `(void *)-1`), not NULL. Checking for NULL would miss every failure.
- Alignment comes from one placement choice: the region is page-aligned, the first header sits at +8, and every block size is a multiple of 16. So every header is at 8 mod 16 and every payload at 0 mod 16.
- Block size = max(32, round_up_16(request + 16)). Examples: 15 → 32, 17 → 48, 33 → 64.
- `round_up_16(n) = (n + 15) & ~15`. The `+ 15` can overflow near `SIZE_MAX`, so the size is compared against the region size before any addition.
- The low 4 bits of a size that is a multiple of 16 are always zero, so bit 0 can hold the "allocated" flag. Read the size back with `word & ~15`.
- Header to payload is `+ 8`; payload to header is `- 8`; footer = header + size - 8; next header = header + size.
- `RLIMIT_AS` caps a process's virtual memory, which makes a real `mmap` fail in a test without changing the allocator.
- ASan and Valgrind reported nothing here, but that proves little. They cannot see block boundaries inside our own mmap region.
