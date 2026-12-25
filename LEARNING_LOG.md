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

## Prompt 3: Free and free list
- A free block stores the list links in its own payload: `next` at header + 8, `prev` at header + 16. That is why the minimum block is 32 bytes: header 8, next 8, prev 8, footer 8.
- Unlinking a node in a doubly linked list takes four cases: head (no prev, so move the head), middle, tail (no next) and only node (both NULL). `list_remove` covers all four with two `if`s.
- LIFO means the block freed last is reused first. With `a`, `b`, `c` freed in that order, the list is `c -> b -> a`.
- First fit takes the first block that is big enough, not the smallest one. Without splitting, a 32-byte request can take a 96-byte block whole, which wastes 64 bytes.
- A freed block must be unlinked before it is handed out again. Otherwise the same memory can be handed out twice.
- Double-free detection reads the allocated bit. It works only while the block is still free. After reuse, a second free of the old pointer frees the new owner's memory, and nothing can tell.
- An interior pointer is rejected only if the word before it does not look like a header. Zeroed payload makes that true in the test, but real data might not.
- `fprintf` can call `malloc`, so the debug path writes its message with `write(2)`.
- Tests that share one heap can pass by accident, because first fit may hand back a block an earlier scenario freed. Running each scenario in a forked child gives it a fresh heap.

## Prompt 4: Heap checker and heap dump
- The heap checker walks the heap the same way the allocator does: start at region start + 8, then `next header = header + size`, until `top`.
- Never trust a size before checking it. If a header says 1 MiB, `header + size - 8` points outside the heap, so the checker first tests `size <= top - header`.
- Each broken rule gets its own number, so a test can prove that the *right* rule caught the damage, not just that something failed.
- The free-list walk catches a cycle without marking nodes: if `a.next` points back to `c`, then `c.prev` is NULL (it is the head), not `a`, so the `prev` check fails.
- The count check (list length == free blocks in the walk) catches a block that looks free but was never put on the list.
- A misaligned payload cannot come from a header change alone: every size is a multiple of 16, and a size with bit 3 set is already a flag error. The alignment check stays only as a guard.
- stderr is unbuffered and stdout is buffered, so the checker's message can appear in the middle of a stdout line when both go to the same file.
- Debug commands: `call my_heap_dump(stderr)` and `call my_heap_check()` in gdb.
## Prompt 5: Splitting
- Splitting cuts a free block in two: the front part (the request) is handed out, the back part becomes a new free block. `remainder = block size - request block size`.
- The remainder's header goes right after our block: `rest = header + bsize`. Its footer is the old block's footer word (`header + total - 8`), rewritten with the new size.
- Only split when the remainder is at least 32. A 16-byte piece cannot hold header, next, prev and footer, and a remainder is always a multiple of 16, so the only no-split cases are 0 and 16.
- Order matters: unlink the old block first, then push the remainder. Pushing first would leave the list pointing at a block that is about to change size.
- The remainder goes to the list head (LIFO), so the next small request takes it. One freed 224-byte block served two 96-byte requests and left 32 free.
- A test that said "the block is used whole" had to change, because the rule changed on purpose. The new version checks the split pieces instead of the old size.
- `run_isolated` ends the child with `_exit`, which skips the stdout flush. Output printed in the child must be flushed by hand, or it is lost when stdout goes to a file.

## Prompt 6: Coalescing
- Boundary tags make both neighbours reachable in O(1) with no list walk. The next block's header is at `header + size`. The previous block's footer is the word right before our header (`header - 8`), and its size gives the previous header: `header - previous size`.
- A neighbour that gets absorbed must be unlinked from the free list *before* the merged block is written. Otherwise the list still points into the middle of the new big block.
- After a merge, the header and the footer must both be rewritten. The footer moves to the end of the merged block (`new header + new size - 8`). The old footers inside the block are now just payload bytes.
- The first block has no previous neighbour. The word before its header is the 8-byte pad at the region start, which `mmap` filled with zero. Zero looks like "size 0, free", so reading it would compute `previous header = header - 0` and unlink a block that is not on the list. The `hdr != first_header()` check prevents that.
- The last block has no next neighbour, because `header + size == top`. Instead of listing that block, `top` moves down to its header, and the memory goes back to bump allocation.
- Freeing three neighbours in any of the six orders must give one 192-byte block. Every order uses a different mix of the four cases, so the six orders test all of them together.
- "No two adjacent free blocks" is the invariant that coalescing promises. The checker now enforces it, so a missed merge anywhere in any test fails right away.
- Coalescing broke older tests that freed neighbouring blocks and expected them back one by one. Allocated spacer blocks between them keep the old assertions unchanged.
- Some old corruption tests freed the last block and expected it on the list. Now it is absorbed into `top`, so they needed one more allocated block after it.
