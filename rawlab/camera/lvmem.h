/* What to read of Canon's live view state, and how to log it. No camera calls in here, so it runs on the computer too. */
#ifndef LVMEM_H
#define LVMEM_H
#include <stddef.h>
#include <stdint.h>

typedef struct { const char *what; uint32_t addr; unsigned words; } lvmem_range_t;
enum { LVMEM_RANGES = 6, LVMEM_WORDS = 160 };
extern const lvmem_range_t lvmem_range[LVMEM_RANGES];

typedef struct { uint32_t w[LVMEM_WORDS]; } lvmem_t;

/* 1 if the ROM (mapped at rom) has the code that these addresses were read from. */
int lvmem_rom_ok(const uint8_t *rom);

/* The value of one word that lies inside a range. */
uint32_t lvmem_at(const lvmem_t *m, uint32_t addr);

/* The live view modes we know. w, h: 14-bit RAW with border; mw, mh: MvRawPro, 12 bits. */
typedef struct { const char *name; uint32_t row, mode, w, h, mw, mh; int full; } lvmode_t; /* full: Full HD or HD */
enum { LVMODES = 4, LVMEM_BUFFER_SIZE = 4368 * 2202 / 4 * 7 };
extern const lvmode_t lvmode[LVMODES];

/* 1 while both of live view's writers are started. Canon clears this before it changes the size. */
int lvmem_running(const lvmem_t *m);

/* The mode this state belongs to, or NULL: also when live view's path isn't running or is just changing. */
const lvmode_t *lvmem_mode(const lvmem_t *m);

/* 1 if the frame size is this mode's. Unlike lvmem_mode() it ignores whether a path is running at this very moment. */
int lvmem_same_size(const lvmem_t *m, const lvmode_t *mode);

/* The 14-bit RAW buffer and the MvRawPro buffer, if they are there and look right, else 0. */
uint32_t lvmem_buffer(const lvmem_t *m);
uint32_t lvmem_mvraw(const lvmem_t *m, const lvmode_t *mode);
uint32_t lvmem_mvraw_size(const lvmode_t *mode);

/* NULL if Canon's 14-bit RAW buffer is there and its switch is off, so that nothing writes to it; else why not. */
const char *lvmem_switch_on(const lvmem_t *m);

/* Line number `line` of the log entry, without newline; returns 0 after the last one. */
int lvmem_line(const lvmem_t *m, unsigned line, char *buf, size_t size);
#endif
