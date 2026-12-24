Thread-safe memory allocator

malloc, free and realloc in C for Linux x86-64, with a CUDA host-memory transfer comparison.

Status: in development. Tick a box only when it works.

[ ] malloc and free
[ ] Splitting and coalescing
[ ] realloc
[ ] 16-byte alignment
[ ] Thread safety
[ ] CI with sanitizers and Valgrind
[ ] glibc benchmark
[ ] CUDA comparison
Build and test

Needs gcc, make, valgrind; nvcc and an NVIDIA GPU for CUDA.

make && make test

Design

An mmap region, explicit free list, boundary tags and one mutex. See ARCHITECTURE.md.

Limitations

Fixed region size, single global lock, not a drop-in replacement for malloc.

Documents

PRD.md, ARCHITECTURE.md, TASKS.md, EDGE_CASES.md, DESIGN.md