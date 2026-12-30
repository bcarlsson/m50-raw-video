/* What a clip can be: Canon's frame rates, the picture sizes and bit depths to choose from, and the settings that make MvRawPro deliver 10 bits
 * instead of 12. No camera calls, so it runs on the computer too. */
#ifndef CAMERA_FORMAT_H
#define CAMERA_FORMAT_H
#include <stdint.h>

typedef struct {
    const char *name;
    uint32_t num, den;  /* frames per second */
    int fps;            /* rounded, for the clock on the screen */
    int sound;          /* Canon's number for it when recording sound */
} rate_t;
enum { RATES = 5 };
extern const rate_t rate_table[RATES];

/* The rate that belongs to a measured time per frame, or NULL if none is within 1.9 %; the nearest two are 4 % apart. */
const rate_t *rate_from_us(uint32_t us);

/* The picture that MvRawPro delivers: Full HD and HD, or 4K. preview: more lines than Canon's preview reads; it reads four more than arrive. */
typedef struct { int w, lines, preview; } source_t;
extern const source_t source_hd, source_4k;

/* The part of it that a clip has; x, y: what is left out on the left and above. name: for the screen. */
typedef struct { int bits, w, h, x, y; const char *name; } format_t;
enum { POOL_LEFT = 20480, POOL_NEED = 4096 };
int format_count(const source_t *s, const rate_t *r);
format_t format_get(const source_t *s, const rate_t *r, int i);
uint32_t format_pitch(const source_t *s, int bits); /* bytes per line in memory */
uint32_t format_start(const source_t *s, const format_t *f); /* where the part begins, in bytes */
/* Where sample i of the part lies, in bytes from its beginning. craw_clip expects lines without a gap, in memory the source's lie further apart. */
uint32_t format_sample(const source_t *s, const format_t *f, int i);

/* 1 if a further init of our slot leaves enough of the driver's memory for Canon. driver: its 12 words. */
int format_room(const uint32_t *driver);

/* MvRawPro's driver (EHD/Capture/RawSynchronize) and the port it writes the picture with. */
enum { DEPTH_STATE = 0x23148, DEPTH_PORT = 2 }; /* +8: 1 if it is set to write the picture, +48: the port */

/* 1 if the ROM (mapped at rom) has exactly the code and tables that were read for this. */
int depth_rom_ok(const uint8_t *rom);

/* Canon's own settings for this path, for another depth: five words for the pack unit (0xE054B99A), fifteen for the DMA's size (0xE054A9BA). */
void depth_settings(const source_t *s, int bits, uint32_t pack[5], uint32_t dma[15]);

/* The other end: Canon's preview is made from this frame in memory (EHD/Develop/DevelopStandard), with a depth of its own, set once when live view starts. */
enum { PREVIEW_PORT = 0x24638, PREVIEW_DEPTH = 0x24674, PREVIEW_BUSY = 0x1A378, PREVIEW_ABORT = 0x12850, PREVIEW_QUEUED = 0x12848, PREVIEW_ARMED = 0x245F8, PREVIEW_DONE = 0x1A380, PREVIEW_REGS = 11 }; /* RAM: its port, its depth in bits, frames it is working on; 1 while it is being stopped, frames started or waiting, frames whose settings are set, the function that is told when a frame is done */

/* 1 if the ROM has the code that was read for this. */
int preview_rom_ok(const uint8_t *rom);

/* The registers of a port that reads and unpacks, as an address, or 0 if Canon's tables say that it is another kind: Canon's functions would stop the camera then. */
uint32_t preview_port(const uint8_t *rom, uint32_t port);

/* Canon's settings for another depth, from those that are there. reg: the port's registers +72 to +112. NULL if all of them are as Canon sets them (0xE01C5AAC) for a picture
 * out of our frames with `from` bits, whole or in parts side by side; otherwise what is different. */
const char *preview_settings(const source_t *s, const uint32_t reg[PREVIEW_REGS], int from, int to, uint32_t pack[4], uint32_t dma[15]);
/* Does a DMA's address, with or without the uncached bit, lie in this memory? base has the bit. */
int timer_rom_ok(const uint8_t *rom); /* SetHPTimerAfterNow is as read */
int preview_reads(uint32_t at, uint32_t base, uint32_t size);

/* Shows from memory alone which depth arrives. Marks are written into the last lines of a 12-bit frame and into the last lines of a 10-bit one: 10 bits
 * overwrite only the second kind, 12 bits both. */
enum { MARKS = 16, MARK = 0x5A5AA5A5 };
uint32_t mark_at(const source_t *s, int i, int beyond); /* bytes from the start of the buffer; beyond: behind the end of a 10-bit frame */
int depth_seen(int kept_inside, int kept_beyond); /* marks still there; returns 10, 12, or 0 = neither */
#endif
