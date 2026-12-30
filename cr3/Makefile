CC ?= gcc
CFLAGS ?= -O2 -g
FLAGS = $(CFLAGS) -Wall -Wextra -Werror -std=c99 -pedantic -Iinclude
SRC = src/cr3_isobmff.c src/cr3_meta.c src/cr3_crx_level0.c

all: build/libcr3_lossless.a

build/%.o: src/%.c include/cr3_lossless.h
	@mkdir -p build
	$(CC) $(FLAGS) -c $< -o $@

build/libcr3_lossless.a: $(SRC:src/%.c=build/%.o)
	$(AR) rcs $@ $^

build/test_%: tests/test_%.c tests/cr3_synth.c tests/cr3_synth.h $(SRC) include/cr3_lossless.h
	@mkdir -p build
	$(CC) $(FLAGS) -Itests -fsanitize=undefined -fsanitize-trap $< tests/cr3_synth.c $(SRC) -o $@

test: build/test_isobmff build/test_crx_level0
	build/test_isobmff
	build/test_crx_level0

clean:
	rm -rf build

.PHONY: all test clean
