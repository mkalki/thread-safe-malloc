# TASKS.md

Mark a task done only when its "Done when" check passes on your machine.

## Time plan (about 4 weeks; the project needs roughly 3 focused weeks plus rehearsal)
| Week | Work | Checkpoint (you can do this without notes) |
|---|---|---|
| 1 | Prompts 1-6: skeleton, malloc, free, heap checker, split, coalesce | Trace `malloc/free/malloc` on paper with headers, footers and the free list, and rewrite split and coalesce |
| 2 | Prompts 7-10: realloc, calloc, thread safety, sanitizers and CI | Show a race with the lock removed, then fix it; explain why realloc must not lock twice and what the sanitizers cannot see |
| 3 | Prompts 11-12: benchmark vs glibc, CUDA experiment | Explain every line of the timing code, the warm-up and the median, and why your curve has the shape it has |
| 4 | Prompts 13-14: final docs, mock interview, optional stretch | Answer every question in INTERVIEW_QA.md aloud in 5 minutes per project |

If you fall behind, cut in this order: ASan poisoning, cross-thread tests beyond the basics, the `cudaHostRegister` stretch, calloc.
Do not cut tests, the heap checker, or the explanations. If the CUDA part is not finished, remove it from the resume.

## Checklist
- [ ] 1. Skeleton and Makefile targets
- [ ] 2. Region, alignment, malloc
- [ ] 3. Free and free list
- [ ] 4. Heap checker and heap dump
- [ ] 5. Splitting
- [ ] 6. Coalescing
- [ ] 7. Realloc
- [ ] 8. Calloc
- [ ] 9. Thread safety and stress test
- [ ] 10. UBSan, TSan, ASan, Valgrind targets and CI
- [ ] 11. glibc benchmark with measured results
- [ ] 12. CUDA transfer comparison with measured results
- [ ] 13. README matches the code
- [ ] 14. Mock interview done, INTERVIEW_QA.md answered aloud

## CI workflow (`.github/workflows/ci.yml`)
Use `runs-on: ubuntu-24.04`. Steps: checkout; `sudo apt-get update && sudo apt-get install -y build-essential valgrind`; `make test`; `make asan`;
`make tsan`; `make valgrind`. No benchmarks, no CUDA. State in the README that green sanitizer jobs do not prove the heap internals are correct.

## Resume wording (only for what is finished and explainable)
- Safe: "Implemented a thread-safe `malloc`/`free`/`realloc` in C on an mmap region with an explicit free list, boundary-tag coalescing, 16-byte alignment and a heap consistency checker."
- Safe: "Validated with ThreadSanitizer, UBSan and a custom heap-consistency checker in CI (GitHub Actions)."
- Safe once run: "Compared pageable and pinned host-to-device transfer bandwidth in CUDA."
- Add a number or "X% of glibc throughput" only if it is in bench/results.md from a real run.
- Do not claim ASan or Valgrind verified the heap internals, per-thread arenas, size classes, or HIP/ROCm testing unless you did them.

## README rule
The README is updated after every prompt in the format in README_FORMAT.md, so it is never behind or ahead of the code. The final consistency prompt
only checks for drift. If a feature is not finished, its marker stays 🚧 and it stays out of the resume.