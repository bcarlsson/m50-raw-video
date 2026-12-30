/* The blocks: modules/raw_video/mlv_rec/mlv.h and src/raw.h in Magic Lantern. All little endian, times in microseconds. */
#include "mlv.h"
#include <stdlib.h>
#include <string.h>

enum { RATE = 48000, BLACK = 512,
       WHITE = 3760 }; /* all four colours stop at 3770 in a clip with blown highlights; both for 12 bits */

typedef struct { uint8_t b[256]; uint32_t n; } block_t;
static void put(block_t *b, uint64_t v, int bytes) { while (bytes--) { b->b[b->n++] = (uint8_t)v; v >>= 8; } }
static void begin(block_t *b, const char *type) { memset(b, 0, sizeof *b); memcpy(b->b, type, 4); b->n = 8; }
static void words(block_t *b, const int32_t *v, int n) { while (n--) put(b, (uint32_t)*v++, 4); }

/* extra: bytes that follow and belong to the block */
static void end(mlv_t *m, block_t *b, uint32_t extra)
{
    uint32_t n = b->n;
    b->n = 4;
    put(b, n + extra, 4);
    if (fwrite(b->b, 1, n, m->f) != n) m->failed = 1;
}

static void file_head(mlv_t *m, uint32_t sound_blocks)
{
    block_t b;
    begin(&b, "MLVI");
    memcpy(b.b + b.n, "v2.0", 4); b.n += 8;
    put(&b, 0x4D35300000000001u, 8);          /* a number for the clip; only matters for clips in several files */
    put(&b, 0, 2); put(&b, 1, 2);             /* file 0 of 1 */
    put(&b, m->copies ? 2 : 0, 4);            /* 2: frames were lost */
    put(&b, 1, 2); put(&b, sound_blocks ? 1 : 0, 2);
    put(&b, m->frames, 4); put(&b, sound_blocks, 4);
    put(&b, m->num, 4); put(&b, m->den, 4);
    end(m, &b, 0);
}

static size_t size_of(const mlv_t *m) { return (size_t)m->w * m->h * m->bits / 8; }
static uint64_t time_of(const mlv_t *m, uint32_t frame) { return (uint64_t)frame * 1000000 * m->den / m->num; }

int mlv_open(mlv_t *m, const char *name, uint32_t w, uint32_t h, uint32_t bits, uint32_t num, uint32_t den)
{
    memset(m, 0, sizeof *m);
    m->w = w; m->h = h; m->bits = bits; m->num = num; m->den = den;
    m->last = malloc(size_of(m));
    m->f = fopen(name, "wb");
    if (!m->f || !m->last) return 0;
    file_head(m, 0);

    /* Colours: Adobe's matrix for the M50 (as in LibRaw), for D65, as it is for photos: clips have the same ratios between the colours. */
    static const int32_t matrix[9] = {8532, -701, -1167, -4095, 11879, 2508, -797, 2424, 7010};
    int32_t sw = (int32_t)w, sh = (int32_t)h;
    block_t b;
    begin(&b, "RAWI");
    put(&b, 0, 8);
    put(&b, w, 2); put(&b, h, 2);
    words(&b, (int32_t[]){1, 0, sh, sw, sw * (int32_t)bits / 8, (int32_t)size_of(m), (int32_t)bits, BLACK >> (12 - bits), WHITE >> (12 - bits)}, 9);
    words(&b, (int32_t[]){0, 0, sw, sh, 0, 0, sh, sw}, 8);       /* the whole picture, no borders */
    words(&b, (int32_t[]){0, 1, 0x02010100, 21}, 4);             /* no exposure bias, RGGB, D65 */
    for (int i = 0; i < 9; i++) words(&b, (int32_t[]){matrix[i], 10000}, 2);
    words(&b, (int32_t[]){1100}, 1);
    end(m, &b, 0);

    begin(&b, "RAWC");                         /* every third pixel and line of the sensor, so the pixels are square */
    put(&b, 0, 8);
    put(&b, 6000, 2); put(&b, 4000, 2); put(&b, 161, 2); put(&b, 0, 2);
    put(&b, 3, 1); put(&b, 0, 1); put(&b, 3, 1); put(&b, 0, 1);
    put(&b, 0x8000, 2); put(&b, 0x8000, 2);    /* place on the sensor: not known */
    end(m, &b, 0);

    begin(&b, "IDNT");
    put(&b, 0, 8);
    memcpy(b.b + b.n, "Canon EOS M50", 13); b.n += 32;
    put(&b, 0x412, 4);
    b.n += 32;
    end(m, &b, 0);
    return !m->failed;
}

static void one_frame(mlv_t *m, const uint8_t *packed)
{
    uint32_t size = (uint32_t)size_of(m);
    block_t b;
    begin(&b, "VIDF");
    put(&b, time_of(m, m->frames), 8);
    put(&b, m->frames, 4);
    b.n += 12;                                 /* place, and room before the data: 0 */
    end(m, &b, size);
    if (fwrite(packed, 1, size, m->f) != size) m->failed = 1;
    m->frames++;
}

void mlv_frame(mlv_t *m, uint32_t number, const uint8_t *packed)
{
    if (!m->frames) m->first = number;
    while (m->frames && !m->failed && m->first + m->frames < number) { one_frame(m, m->last); m->copies++; }
    one_frame(m, packed);
    memcpy(m->last, packed, size_of(m));
}

int mlv_close(mlv_t *m, const uint8_t *pcm, uint32_t size)
{
    enum { SECOND = RATE * 4 }; /* one piece per frame: ffmpeg stops at the end of the shorter list */
    uint32_t blocks = 0;
    block_t b;
    if (pcm) {
        begin(&b, "WAVI");
        put(&b, 0, 8);
        put(&b, 1, 2); put(&b, 2, 2); put(&b, RATE, 4); put(&b, SECOND, 4); put(&b, 4, 2); put(&b, 16, 2);
        end(m, &b, 0);
        for (uint32_t at = 0, n; at < size; at += n, blocks++) {
            uint32_t to = (uint32_t)((uint64_t)(blocks + 1) * RATE * m->den / m->num) * 4;
            n = (to < size ? to : size) - at;
            begin(&b, "AUDF");
            put(&b, time_of(m, blocks), 8);
            put(&b, blocks, 4); put(&b, 0, 4);
            end(m, &b, n);
            if (fwrite(pcm + at, 1, n, m->f) != n) m->failed = 1;
        }
    }
    if (fseek(m->f, 0, SEEK_SET)) m->failed = 1;
    file_head(m, blocks);
    if (fclose(m->f)) m->failed = 1;
    free(m->last);
    return !m->failed;
}

void mlv_pack(uint8_t *to, const uint16_t *px, uint32_t n, uint32_t bits)
{
    uint32_t have = 0, held = 0;
    while (n--) {
        held = held << bits | *px++;
        for (have += bits; have >= 16; have -= 16) {
            uint16_t word = (uint16_t)(held >> (have - 16));
            *to++ = (uint8_t)word;
            *to++ = (uint8_t)(word >> 8);
        }
    }
}
