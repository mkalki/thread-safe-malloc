CC      ?= cc
CFLAGS  := -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -pthread -Iinclude
OPT     ?= -O2 -g
BUILD   := build

# Older TSan runtimes abort with "unexpected memory mapping" on kernels with
# high ASLR entropy (vm.mmap_rnd_bits=32). Running with ASLR off avoids it.
TSAN_RUN ?= setarch $(shell uname -m) -R

LIB_SRC    := src/myalloc.c
TEST_SRCS  := $(wildcard tests/test_*.c)
TEST_NAMES := $(basename $(notdir $(TEST_SRCS)))

.PHONY: all test asan tsan valgrind bench clean

all: $(BUILD)/myalloc.o

$(BUILD)/myalloc.o: $(LIB_SRC) include/myalloc.h | $(BUILD)
	$(CC) $(CFLAGS) $(OPT) -c $< -o $@

$(BUILD):
	mkdir -p $(BUILD)

# $(1) = variant dir, $(2) = extra flags
define build_tests
	@mkdir -p $(BUILD)/$(1)
	@set -e; for t in $(TEST_NAMES); do \
		$(CC) $(CFLAGS) $(2) tests/$$t.c $(LIB_SRC) -o $(BUILD)/$(1)/$$t; \
	done
endef

define run_tests
	@set -e; for t in $(TEST_NAMES); do \
		echo "== $$t"; $(1) $(BUILD)/$(2)/$$t; \
	done
endef

test:
	$(call build_tests,plain,$(OPT))
	$(call run_tests,,plain)

asan:
	$(call build_tests,asan,-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer)
	$(call run_tests,,asan)

tsan:
	$(call build_tests,tsan,-O1 -g -fsanitize=thread)
	$(call run_tests,$(TSAN_RUN),tsan)

valgrind:
	$(call build_tests,valgrind,-O0 -g)
	$(call run_tests,valgrind --error-exitcode=1 --leak-check=full,valgrind)

bench: $(BUILD)
	$(CC) $(CFLAGS) -O2 bench/bench.c $(LIB_SRC) -o $(BUILD)/bench
	./$(BUILD)/bench

clean:
	rm -rf $(BUILD)
