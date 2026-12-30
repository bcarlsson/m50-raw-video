/* Writes a clip as MLV, Magic Lantern's format for RAW video: 12 or 10 bits, not compressed, in one file. Only what MLV App and mlv_dump need. */
#ifndef MLV_H
#define MLV_H
#include <stdint.h>
#include <stdio.h>

typedef struct {
    FILE *f;
    uint32_t w, h, bits, num, den, first, frames, copies; /* copies: frames that stand in for lost ones */
    uint8_t *last;
    int failed;
} mlv_t;

/* w: a multiple of 8; num / den frames per second. Returns 0 if the file can't be made. */
int mlv_open(mlv_t *m, const char *name, uint32_t w, uint32_t h, uint32_t bits, uint32_t num, uint32_t den);
/* number: counting on; for each number left out the frame before is written again. */
void mlv_frame(mlv_t *m, uint32_t number, const uint8_t *packed);
/* pcm: 48 kHz, 16 bits, two channels, beginning with the first frame; NULL = none. Returns 0 if anything couldn't be written. */
int mlv_close(mlv_t *m, const uint8_t *pcm, uint32_t size);
/* Values as MLV has them: 16-bit little endian words, first value in the highest bits. n: a multiple of 8. */
void mlv_pack(uint8_t *to, const uint16_t *px, uint32_t n, uint32_t bits);
#endif
