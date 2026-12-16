# genesis-world -- multi-seed self-forming world engine
CC      ?= cc
CFLAGS  ?= -std=c11 -O3 -Wall -Wextra -Wpedantic -ffp-contract=off -D_POSIX_C_SOURCE=200809L
LDLIBS  ?= -lm

CORE_SRC := core/genesis_math.c core/genesis_physics.c core/genesis_life.c \
            core/genesis_sense.c core/genesis_act.c core/genesis_io.c
MAIN_SRC := core/genesis_main.c
HEADERS  := core/genesis.h

BIN       := bin/genesis-core
TEST_BINS := bin/test_physics bin/test_life bin/test_senses bin/test_resources

.PHONY: all test test-c test-py clean run fmt

all: $(BIN)

$(BIN): $(CORE_SRC) $(MAIN_SRC) $(HEADERS)
	@mkdir -p bin
	$(CC) $(CFLAGS) -o $@ $(CORE_SRC) $(MAIN_SRC) $(LDLIBS)

bin/test_%: tests/test_%.c $(CORE_SRC) $(HEADERS)
	@mkdir -p bin
	$(CC) $(CFLAGS) -Icore -o $@ $< $(CORE_SRC) $(LDLIBS)

test-c: $(TEST_BINS)
	@for t in $(TEST_BINS); do printf '\n\033[1m== %s\033[0m\n' "$$t"; ./$$t || exit 1; done

test-py: all
	python3 -m unittest discover -s server/tests -p 'test_*.py' -v

test: test-c test-py
	@printf '\n\033[1;32mall test suites passed\033[0m\n'

run: all
	python3 server/bridge.py --port 8440

clean:
	rm -rf bin build
	find . -name '__pycache__' -type d -prune -exec rm -rf {} +
