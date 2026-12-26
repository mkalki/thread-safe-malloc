CC         ?= cc
NVCC       ?= nvcc
# Extra nvcc flags, for the break-it exercise: make cuda NVCC_EXTRA=-DBREAK_NO_WARMUP
NVCC_EXTRA ?=
CFLAGS     := -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -pthread -Iinclude
TEST_OPT   := -g -O0
BENCH_OPT  := -O2
BUILD      := build

# Older TSan runtimes abort with "unexpected memory mapping" on kernels with
# high ASLR entropy (vm.mmap_rnd_bits=32). Running with ASLR off avoids it.
TSAN_RUN ?= setarch $(shell uname -m) -R

LIB_SRC    := src/myalloc.c
TEST_SRCS  := $(wildcard tests/test_*.c)
TEST_NAMES := $(basename $(notdir $(TEST_SRCS)))

.PHONY: all test asan tsan valgrind bench bench-strace bench-lockstat bench-callgrind cuda opencl opencl-build plot clean

all: $(BUILD)/myalloc.o

$(BUILD)/myalloc.o: $(LIB_SRC) include/myalloc.h | $(BUILD)
	$(CC) $(CFLAGS) $(TEST_OPT) -c $< -o $@

$(BUILD):
	mkdir -p $(BUILD)

# $(1) = variant dir, $(2) = extra flags.
# Tests named test_debug_*.c are built with -DMYALLOC_DEBUG (bad frees abort).
define build_tests
	@mkdir -p $(BUILD)/$(1)
	@set -e; for t in $(TEST_NAMES); do \
		dbg=; case $$t in test_debug_*) dbg=-DMYALLOC_DEBUG;; esac; \
		$(CC) $(CFLAGS) $(2) $$dbg tests/$$t.c $(LIB_SRC) -o $(BUILD)/$(1)/$$t; \
	done
endef

# $(1) = command prefix (empty, valgrind, setarch), $(2) = variant dir
define run_tests
	@set -e; for t in $(TEST_NAMES); do \
		echo "== $$t"; $(1) $(BUILD)/$(2)/$$t; \
	done
endef

test:
	$(call build_tests,plain,$(TEST_OPT))
	$(call run_tests,,plain)

asan:
	$(call build_tests,asan,$(TEST_OPT) -fsanitize=address,undefined -fno-omit-frame-pointer)
	$(call run_tests,,asan)

tsan:
	$(call build_tests,tsan,$(TEST_OPT) -fsanitize=thread)
	$(call run_tests,$(TSAN_RUN),tsan)

valgrind:
	$(call build_tests,valgrind,$(TEST_OPT))
	$(call run_tests,valgrind --error-exitcode=1 --leak-check=full,valgrind)

bench: | $(BUILD)
	$(CC) $(CFLAGS) $(BENCH_OPT) bench/bench.c $(LIB_SRC) -o $(BUILD)/bench
	./$(BUILD)/bench

# Syscall counts per allocator and thread count (needs strace). Counts only:
# strace slows every system call, so its throughput is not used.
bench-strace: | $(BUILD)
	@command -v strace >/dev/null 2>&1 || { echo "make bench-strace: strace not found"; exit 1; }
	$(CC) $(CFLAGS) $(BENCH_OPT) bench/bench.c $(LIB_SRC) -o $(BUILD)/bench
	@set -e; for a in glibc my_malloc; do for n in 1 2 4 8; do \
		strace -f -c -o $(BUILD)/strace_$${a}_$$n.txt ./$(BUILD)/bench $$a $$n; \
	done; done

# Benchmark-only build with the lock-wait counter (bench/lockstat.c, linked
# with --wrap). The allocator source and `make bench` are unchanged.
bench-lockstat: | $(BUILD)
	$(CC) $(CFLAGS) $(BENCH_OPT) bench/bench.c bench/lockstat.c $(LIB_SRC) \
		-Wl,--wrap=pthread_mutex_lock -o $(BUILD)/bench_lockstat
	@set -e; for n in 1 2 4 8; do ./$(BUILD)/bench_lockstat my_malloc $$n; done

# Instruction profile of one allocator at 1 thread (needs valgrind). Same -O2
# build as `make bench` plus -g. Counts instructions (Ir), not time.
bench-callgrind: | $(BUILD)
	$(CC) $(CFLAGS) $(BENCH_OPT) -g bench/bench.c $(LIB_SRC) -o $(BUILD)/bench_g
	@set -e; for a in my_malloc glibc; do \
		valgrind --tool=callgrind --callgrind-out-file=$(BUILD)/callgrind_$$a.out ./$(BUILD)/bench_g $$a 1; \
		callgrind_annotate --threshold=100 $(BUILD)/callgrind_$$a.out > $(BUILD)/callgrind_$$a.txt; \
	done
	callgrind_annotate --auto=yes $(BUILD)/callgrind_my_malloc.out src/myalloc.c > $(BUILD)/callgrind_my_malloc_lines.txt
# Needs nvcc and an NVIDIA GPU. Never part of CI.
cuda: | $(BUILD)
	@command -v $(NVCC) >/dev/null 2>&1 || { echo "make cuda: $(NVCC) not found (needs the CUDA toolkit)"; exit 1; }
	$(CC) $(CFLAGS) $(BENCH_OPT) -c $(LIB_SRC) -o $(BUILD)/myalloc_cuda.o
	$(NVCC) -O2 $(NVCC_EXTRA) -Iinclude -Icuda cuda/pinned.cu $(BUILD)/myalloc_cuda.o -Xcompiler -pthread -o $(BUILD)/pinned
	./$(BUILD)/pinned

# OpenCL 1.2 version of the CUDA transfer benchmark. Needs the OpenCL headers
# (opencl-headers), the ICD loader (ocl-icd-opencl-dev) and a GPU vendor ICD
# (NVIDIA: the driver's libnvidia-opencl). Never run in CI (no GPU there).
OPENCL_LIBS ?= -lOpenCL
opencl-build: | $(BUILD)
	$(CC) $(CFLAGS) $(BENCH_OPT) opencl/bandwidth.c $(LIB_SRC) $(OPENCL_LIBS) -o $(BUILD)/bandwidth
opencl: opencl-build
	./$(BUILD)/bandwidth $(BUILD)/opencl.csv
# Plot CUDA vs OpenCL. CUDA_SRC is the saved output of ./build/pinned (or
# cuda/results.md); OPENCL_CSV comes from `make opencl`. Needs python3 + matplotlib.
CUDA_SRC   ?= opencl/results/colab_t4_cuda.txt
OPENCL_CSV ?= opencl/results/colab_t4_opencl.csv
PLOT_OUT   ?= docs/opencl_vs_cuda.png
plot:
	python3 opencl/plot.py $(CUDA_SRC) $(OPENCL_CSV) $(PLOT_OUT)
clean:
	rm -rf $(BUILD)
