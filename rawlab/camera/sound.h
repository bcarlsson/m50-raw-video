/* Sound for the clips, recorded by Canon's own sound code as its movie recorder does it. In here: what can be checked on the computer - Canon's
 * code, the state it must be in, the settings, and the way of the pieces from Canon's task to ours. The calls themselves are in rawlab.c.
 * That this works on the M50 was found by Bilal Fakhouri (Magic Lantern, src/sounddev-d8.c in his branch M50_rawvideo, GPL-2.0). */
#ifndef CAMERA_SOUND_H
#define CAMERA_SOUND_H
#include <stdint.h>

enum {
    SOUND_CONTROL = 0x8C88,      /* where Canon's sound control (ACTRL) keeps its object */
    SOUND_RATE = 48000, SOUND_CHANNELS = 2, SOUND_BITS = 16,
    SOUND_BYTES = SOUND_RATE / 1000 * SOUND_CHANNELS * SOUND_BITS / 8, /* per millisecond */
    SOUND_AREA = 0x8C04,         /* the address of the words that say where Canon's sound buffer is: word 4 the address, word 5 the size */
    SOUND_SLOTS = 4,             /* Canon gives a piece about every half second */
    SOUND_MOST = 196608,         /* bytes in a piece: one of a whole second would still do */
    SOUND_BUFFER = 900000,       /* bytes in Canon's buffer at least: 961,024 = 5 s */
    SOUND_KEPT_US = 3000000,     /* a piece older than this isn't used any more: Canon writes over it after 4.5 s */
    SOUND_HEAD = 512,
    SOUND_MAGIC = 0x31444E53,    /* "SND1" */
};

/* What stands before a piece of sound, in the queue and in the file. magic and total are where a frame has them. */
typedef struct {
    uint32_t magic, total;       /* bytes to the next head */
    uint32_t number;             /* of the piece, from 0; a gap = lost */
    uint32_t before;             /* bytes of sound before it, the lost ones too */
    uint32_t size;               /* bytes in it */
    uint32_t rate, channels, bits;
    int32_t us;                  /* when it was complete, on the frames' clock; the first pieces may be from before the clip */
    uint32_t zero[SOUND_HEAD / 4 - 9];
} sound_head_t;

/* 1 if the ROM (mapped at rom) has exactly the sound functions that were read for this. */
int sound_rom_ok(const uint8_t *rom);

/* NULL if Canon's sound is as in movie standby: its state (4 = ready to record) and the bits of who uses the microphone (1 = the movie recorder). */
const char *sound_refused(uint32_t state, uint32_t users);

/* Canon's settings for a recording, 15 words, as its movie recorder and its factory test fill them in: 48 kHz, 16 bits, two channels, not compressed.
 * sync: Canon's number for the frame rate (0xE02EE722, 0xE02EAEC0), see format.c. */
typedef struct { uint32_t w[15]; } sound_param_t;
void sound_param(sound_param_t *p, uint32_t sync, uint32_t on_start, uint32_t on_piece, uint32_t on_stop, uint32_t on_error, uint32_t on_pause);

/* Where a piece lies: in one part, or in two when Canon's buffer starts again. As the movie recorder reads it (0xE02EE558 to 0xE02EE586).
 * event: the words that Canon's callback gets. Returns the size, 0 if it makes no sense. */
uint32_t sound_parts(const volatile uint32_t *event, uint32_t from[2], uint32_t size[2]);

/* 1 if two pieces of memory overlap; cached and uncached addresses are the same memory. */
int overlap(uint32_t a, uint32_t a_size, uint32_t b, uint32_t b_size);

/* From Canon's task to ours. in belongs to Canon's task, out to ours. */
typedef struct {
    volatile uint32_t in, out;                 /* pieces put in and taken out, counting on */
    volatile uint32_t lost, bytes, number;     /* pieces without room; bytes and pieces so far, the lost ones too */
    struct { uint32_t number, before, size; uint64_t us; uint32_t from[2], part[2]; } slot[SOUND_SLOTS]; /* the samples stay where Canon wrote them */
} sound_t;

/* A new piece of this size, in one or two parts (sound_parts()). 0: no slot is free, and it counts as lost. Quick: Canon's task runs before ours. */
int sound_put(sound_t *s, uint32_t size, const uint32_t from[2], const uint32_t part[2], uint64_t us);
/* The slot of the oldest piece, or -1. Then its head is made and the piece copied, then sound_taken(). */
int sound_waiting(const sound_t *s);
void sound_head(sound_head_t *h, const sound_t *s, int slot, uint64_t start);
void sound_taken(sound_t *s);
/* Room in the queue for a piece with its head. */
uint32_t sound_total(uint32_t size);
#endif
