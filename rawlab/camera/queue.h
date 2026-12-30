/* The way of the compressed frames to the card: a queue in the unused 14-bit buffer. One task adds whole frames, another writes them in big
 * pieces; neither waits for the other. No camera calls, so it runs on the computer too. */
#ifndef CAMERA_QUEUE_H
#define CAMERA_QUEUE_H
#include <stdint.h>

enum {
    QUEUE_SIZE = 16000000,   /* from OUT_BASE; after it the pieces of sound, then the 14-bit buffer ends. A multiple of 512, as is everything in it */
    QUEUE_SLACK = 400000,    /* free bytes after a frame's room: should the encoder run past the end of a plane, nothing else is hit */
    FRAME_HEAD = 512,
    FRAME_SAMPLES = 64,
    FRAME_MAGIC = 0x31575243, /* "CRW1" */
};

/* What stands before the four planes of a frame, in memory and in the file. */
typedef struct {
    uint32_t magic, total;    /* bytes to the next head */
    uint32_t frame;           /* number since the start; a gap = left out */
    uint32_t counter;         /* live view's own frame counter */
    uint32_t w, h, bits;
    uint32_t at[4], size[4];  /* where each plane starts, from the head, and its exact size */
    uint32_t us;              /* time since the start */
    uint32_t sample[FRAME_SAMPLES]; /* words of the uncompressed frame, read after it was compressed */
    uint32_t rate, per;       /* rate / per frames per second */
    uint32_t y;               /* lines left out above the picture */
    uint32_t state[12];       /* what else was going on, for a look back after a crash. Order: see frame_state() */
    uint32_t zero[FRAME_HEAD / 4 - 31 - FRAME_SAMPLES];
} frame_head_t;

/* Where sample i lies in the uncompressed frame, in bytes. */
uint32_t sample_at(int i, uint32_t pitch, uint32_t h);

/* Room for each plane, from the sizes of the frame before. roomy: an eighth and 32 KB more, else a sixteenth and 16 KB.
 * The spare room goes to the card too, so it can't be generous. most: never more than this, a multiple of 64. */
void plane_rooms(uint32_t room[4], const uint32_t last[4], int roomy, uint32_t most);

typedef struct { volatile uint32_t head, tail, wrap; } queue_t; /* head and wrap belong to the task that adds, tail to the one that writes */

/* Where a frame that may need this many bytes can go, or -1 if there is no room now. */
int queue_room(const queue_t *q, uint32_t need);
/* The frame at this place is there, with this many bytes. */
void queue_add(queue_t *q, uint32_t at, uint32_t total);
uint32_t queue_used(const queue_t *q);

/* The next piece for the card: its size, or 0 if less than `least` is waiting. What is left before the end of the buffer goes whatever its size;
 * last: so does everything. */
uint32_t queue_next(queue_t *q, uint32_t *at, uint32_t least, uint32_t most, int last);
void queue_done(queue_t *q, uint32_t n);
#endif
