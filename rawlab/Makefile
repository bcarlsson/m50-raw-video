# all: craw_clip, for the computer. test: tests on the computer. camera: rawlab.mo, for the camera (see the README first).
CC ?= gcc
CFLAGS ?= -O2 -g
WARN = -Wall -Wextra -Werror -std=c99 -pedantic
CR3 = ../cr3/src/cr3_isobmff.c ../cr3/src/cr3_meta.c ../cr3/src/cr3_crx_level0.c
PARTS = craw format label lvmem queue ring sound
# With a dump of your own camera's ROM the tests also check every address against it.
ROM ?= $(wildcard ../roms/M50_110_ROM0.BIN)

all: build/craw_clip

build/craw_clip: craw_clip.c mlv.c mlv.h crawunpack.c crawunpack.h camera/queue.c camera/queue.h camera/sound.h $(CR3)
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -fopenmp -I../cr3/include -I. craw_clip.c mlv.c crawunpack.c camera/queue.c $(CR3) -o $@

build/test_%: tests/test_%.c mlv.c mlv.h $(wildcard camera/*.c camera/*.h)
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -fsanitize=undefined -fsanitize-trap -I. $< mlv.c $(filter-out camera/rawlab.c,$(wildcard camera/*.c)) -o $@

test: $(PARTS:%=run-%)
run-%: build/test_%
	$< $(ROM)

ARM = ../tools/arm-gnu-toolchain/bin/arm-none-eabi-
ML = ../upstream/magiclantern_simplified
M50 = $(ML)/platform/M50.110
MOD_CFLAGS = -Os -D__ARM__ -march=armv7-a -mtune=cortex-a9 -mword-relocations -mlong-calls -nostdlib \
	-I$(ML)/include -I$(ML)/src -I$(M50) -I$(M50)/include -I. -Icamera \
	-Wall -Wextra -Werror-implicit-function-declaration -Wno-unused-parameter -Wno-unused-function -Wno-format \
	-fomit-frame-pointer -fno-strict-aliasing -fno-builtin-printf -fno-common -std=gnu99 \
	-DMODULE -DMODULE_NAME=rawlab -DCONFIG_MAGICLANTERN=1 -DCONFIG_M50=1 -DCONFIG_M50_110=1 -DCONFIG_FW_VERSION=110
OBJECTS = build/rawlab.o $(PARTS:%=build/%.o)

camera: build/rawlab.mo

build/module_strings.h: Makefile
	@mkdir -p build
	@{ for s in 'a:Name:RAW lab' 'b:Author:m50-raw-video' 'c:License:GPL-2.0' 'd:Summary:Compressed RAW clips with sound, in Full HD and 4K'; do \
	  k=$${s%%:*}; s=$${s#*:}; \
	  printf 'static char __module_string_%s_name[] MODULE_STRINGS_SECTION = "%s";\n' $$k "$${s%%:*}"; \
	  printf 'static char __module_string_%s_value[] MODULE_STRINGS_SECTION = "%s";\n' $$k "$${s#*:}"; done; \
	  printf '#define MODULE_STRINGS() MODULE_STRINGS_START()'; \
	  for k in a b c d; do printf ' MODULE_STRING(__module_string_%s_name, __module_string_%s_value)' $$k $$k; done; \
	  printf ' MODULE_STRINGS_END()\n'; } > $@

build/%.o: camera/%.c $(wildcard camera/*.h) build/module_strings.h
	$(ARM)gcc $(MOD_CFLAGS) -c $< -o $@

build/rawlab.mo: $(OBJECTS)
	$(ARM)ld -r -o $@.tmp $(OBJECTS) $(M50)/build/gcc-libgcc.a
	$(ARM)strip --strip-debug --strip-unneeded --discard-all --discard-locals $@.tmp
	$(ARM)objcopy --wildcard --keep-global-symbol='__module_*' $@.tmp
	$(ARM)objcopy --remove-section='.ARM.exidx*' --remove-section='.rel.ARM.exidx*' $@.tmp
	mv $@.tmp $@
	python3 ../scripts/check_mo_deps.py $(ARM)readelf $@ $(M50)/build/M50_110.sym rawlab

clean:
	rm -rf build

.PHONY: all test camera clean
.SECONDARY:
