#include "sound.h"
#include <stddef.h>

/* The other processor core must see our writes in this order. */
#ifdef MODULE
#define SYNC() __asm__ volatile("dsb")
#else
#define SYNC() ((void)0)
#endif

int sound_rom_ok(const uint8_t *rom)
{
    static const struct { uint32_t from, to, sum; } part[] = {
        {0x04F9FB0, 0x04FA034, 0xD2C33D22u}, /* the upper layer: checks of the settings */
        {0x04FA034, 0x04FA126, 0xA0F26240u}, /* on, start */
        {0x04FA26C, 0x04FA31A, 0x12C5C999u}, /* stop, off, input on */
        {0x04FA758, 0x04FA7EC, 0x53047959u}, /* checks of the settings */
        {0x04FA8FC, 0x04FAA12, 0x50EC75ECu}, /* settings */
        {0x02BEB0A, 0x02BEB60, 0xE1CE0707u}, /* the lower layer: who uses the microphone */
        {0x02BEC24, 0x02BECC0, 0x8D35CF8Cu}, /* the state */
        {0x02BF514, 0x02BF688, 0x22E223A1u}, /* on */
        {0x02BF7B8, 0x02BF824, 0xE9E26134u}, /* off */
        {0x02BF964, 0x02BFA38, 0x366790A1u},
        {0x02BFB90, 0x02BFD32, 0xEE54A9AFu}, /* start, stop */
        {0x02BFE38, 0x02BFF9E, 0x4174B16Fu}, /* settings */
        {0x02EAEC0, 0x02EAF3A, 0x14E8F811u}, /* the number for the frame rate */
        {0x055938E, 0x055939E, 0xBB720FAAu}, /* the state */
    };
    for (unsigned p = 0; p < sizeof part / sizeof *part; p++) {
        uint32_t sum = 2166136261u;
        for (uint32_t i = part[p].from; i < part[p].to; i++) sum = (sum ^ rom[i]) * 16777619u;
        if (sum != part[p].sum) return 0;
    }
    return 1;
}

const char *sound_refused(uint32_t state, uint32_t users)
{
    if (state == 2 || state == 3) return "Canon plays sound";
    if (state == 5 || users & 1) return "Canon records sound";
    if (state != 4 || !users) return "the microphone isn't on";
    return NULL;
}

void sound_param(sound_param_t *p, uint32_t sync, uint32_t on_start, uint32_t on_piece, uint32_t on_stop, uint32_t on_error, uint32_t on_pause)
{
    for (int i = 0; i < 15; i++) p->w[i] = 0; /* 10 is handed to our functions, 14 would be mute */
    p->w[0] = SOUND_RATE;
    p->w[1] = SOUND_BITS;
    p->w[2] = SOUND_CHANNELS;
    p->w[3] = 1;                              /* not compressed; 0 = AAC */
    p->w[6] = sync;
    p->w[7] = on_start;
    p->w[8] = on_piece;
    p->w[9] = on_stop;
    p->w[11] = on_error;
    p->w[13] = on_pause;
}

uint32_t sound_parts(const volatile uint32_t *event, uint32_t from[2], uint32_t size[2])
{
    uint32_t total = event[1], to_end = event[0xD8 / 4];
    from[0] = event[0xD4 / 4];
    from[1] = event[0xDC / 4];
    size[0] = to_end < total ? to_end : total;
    size[1] = total - size[0];
    if (!total || total > SOUND_MOST || total & 3 || size[0] & 3) return 0;
    for (int i = 0; i < 2; i++)
        if (size[i] && (from[i] < 0x100000 || from[i] >= 0x80000000u - SOUND_MOST || from[i] & 3)) return 0;
    return total;
}

int overlap(uint32_t a, uint32_t a_size, uint32_t b, uint32_t b_size)
{
    a &= ~0x40000000u;
    b &= ~0x40000000u;
    return a < b + b_size && b < a + a_size;
}

int sound_put(sound_t *s, uint32_t size, const uint32_t from[2], const uint32_t part[2], uint64_t us)
{
    uint32_t in = s->in, i = in % SOUND_SLOTS;
    if (in - s->out >= SOUND_SLOTS || size > SOUND_MOST) {
        s->lost++;
        s->bytes += size;
        s->number++;
        return 0;
    }
    for (int k = 0; k < 2; k++) { s->slot[i].from[k] = from[k]; s->slot[i].part[k] = part[k]; }
    s->slot[i].number = s->number;
    s->slot[i].before = s->bytes;
    s->slot[i].size = size;
    s->slot[i].us = us;
    s->bytes += size;
    s->number++;
    SYNC();
    s->in = in + 1;
    SYNC();
    return 1;
}

int sound_waiting(const sound_t *s)
{
    uint32_t in = s->in, out = s->out;
    SYNC();
    return in == out ? -1 : (int)(out % SOUND_SLOTS);
}

uint32_t sound_total(uint32_t size) { return (SOUND_HEAD + size + 511) & ~511u; }

void sound_head(sound_head_t *h, const sound_t *s, int slot, uint64_t start)
{
    h->magic = SOUND_MAGIC;
    h->total = sound_total(s->slot[slot].size);
    h->number = s->slot[slot].number;
    h->before = s->slot[slot].before;
    h->size = s->slot[slot].size;
    h->rate = SOUND_RATE;
    h->channels = SOUND_CHANNELS;
    h->bits = SOUND_BITS;
    h->us = (int32_t)(s->slot[slot].us - start);
    for (unsigned i = 0; i < sizeof h->zero / 4; i++) h->zero[i] = 0;
}

void sound_taken(sound_t *s)
{
    SYNC();
    s->out++;
    SYNC();
}
