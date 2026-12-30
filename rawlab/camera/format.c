#include "format.h"
#include "queue.h"
#include <stddef.h>

const rate_t rate_table[RATES] = {
    {"23.98", 24000, 1001, 24, 7}, {"25", 25, 1, 25, 5}, {"29.97", 30000, 1001, 30, 4}, {"50", 50, 1, 50, 2}, {"59.94", 60000, 1001, 60, 1},
};

const rate_t *rate_from_us(uint32_t us)
{
    for (int i = 0; i < RATES; i++) {
        uint32_t want = 1000000 * rate_table[i].den / rate_table[i].num;
        if (us > want - want * 19 / 1000 && us < want + want * 19 / 1000) return &rate_table[i];
    }
    return NULL;
}

const source_t source_hd = {2000, 1126, 1130}, source_4k = {3848, 2166, 2176};

/* 2000 x 840 is 2.38:1, the parts of 4K 2.35:1. Even places keep the colour pattern; 4K has one line more above, so there an odd y starts with red too. The encoder's half
 * height is a multiple of 4 as in Canon's own pictures, and every part begins on a multiple of 16 bytes from the start of the buffer, with 10 and with 12 bits. */
static const format_t slow[] = {{12, 2000, 1120, 0, 0, "1120"}, {10, 2000, 1120, 0, 0, "1120"}},
    fast[] = {{12, 2000, 840, 0, 144, "840"}, {10, 2000, 840, 0, 144, "840"}, {10, 2000, 1120, 0, 0, "1120"}, {12, 2000, 1120, 0, 0, "1120"} /* more than the card takes, but for simple scenes */},
    four[] = {{10, 3200, 1360, 328, 399, "3200X1360"}, {10, 3520, 1496, 168, 339, "3520X1496"}, {10, 3840, 1632, 8, 271, "3840X1632"}, {10, 3072, 1304, 392, 431, "3072X1304"},
              {12, 3072, 1304, 392, 431, "3072X1304"}};

static const format_t *formats(const source_t *s, const rate_t *r, int *n)
{
    if (s->w == source_4k.w) { *n = (int)(sizeof four / sizeof *four); return four; }
    if (r->fps > 30) { *n = (int)(sizeof fast / sizeof *fast); return fast; }
    *n = (int)(sizeof slow / sizeof *slow);
    return slow;
}

int format_count(const source_t *s, const rate_t *r) { int n; formats(s, r, &n); return n; }
format_t format_get(const source_t *s, const rate_t *r, int i) { int n; const format_t *f = formats(s, r, &n); return f[i % n]; }
uint32_t format_pitch(const source_t *s, int bits) { return (uint32_t)(s->w * bits / 8); }
uint32_t format_start(const source_t *s, const format_t *f) { return (uint32_t)f->y * format_pitch(s, f->bits) + (uint32_t)(f->x * f->bits / 8); }

uint32_t format_sample(const source_t *s, const format_t *f, int i)
{
    uint32_t pitch = (uint32_t)(f->w * f->bits / 8), at = sample_at(i, pitch, (uint32_t)f->h);
    return at / pitch * format_pitch(s, f->bits) + at % pitch;
}

int format_room(const uint32_t *d) { return d[5] >= d[2] && d[5] + POOL_NEED + POOL_LEFT <= d[2] + d[3]; }

typedef struct { uint32_t from, to, sum; } part_t;
static int parts_ok(const uint8_t *rom, const part_t *part, unsigned parts)
{
    for (unsigned p = 0; p < parts; p++) {
        uint32_t sum = 2166136261u;
        for (uint32_t i = part[p].from; i < part[p].to; i++) sum = (sum ^ rom[i]) * 16777619u;
        if (sum != part[p].sum) return 0;
    }
    return 1;
}

int depth_rom_ok(const uint8_t *rom)
{
    static const part_t part[] = {
        {0x54B912, 0x54B9F8, 0xFBB22B01u}, /* the pack unit */
        {0x54A9BA, 0x54AAF4, 0xFB87D419u}, /* the DMA's size */
        {0x844494, 0x8445A8, 0x2ED45B85u}, /* the driver: which port */
        {0x844B5E, 0x844E7C, 0x0CF0F621u}, /* its settings: what depth_settings() repeats */
        {0xDD7A70, 0xDD7F00, 0x361D3D11u}, /* what each port can do */
        {0xF7C7BC, 0xF7C7CC, 0x2671FA04u}, /* Canon's depth for this path: 2 = 12 bits */
    };
    return parts_ok(rom, part, sizeof part / sizeof *part);
}

int preview_rom_ok(const uint8_t *rom)
{
    static const part_t part[] = {
        {0x54A9BA, 0x54AAF4, 0xFB87D419u}, /* the DMA's size */
        {0x54B912, 0x54B9F8, 0xFBB22B01u}, /* the pack unit */
        {0x54BA44, 0x54BAA2, 0xDC2D5A14u}, /* the same for reading */
        {0xDD7A70, 0xDD7FBC, 0xB34DF1E1u}, /* what each port can do */
        {0x1C5AAC, 0x1C5B7A, 0xA437D3A5u}, /* the preview's DMA size from its depth */
        {0x1C6BD6, 0x1C6C3E, 0x3D3A4A6Du}, /* its start: port and depth */
        {0x1C6D66, 0x1C6D94, 0x33A26B6Eu}, /* its unpack unit for 10, 12, 14 bits */
        {0x1C6FF2, 0x1C702A, 0x1901F652u}, /* each frame's address, from the same depth */
        {0x162204, 0x162232, 0x7088B872u}, /* a frame is done: one less */
        {0x16239A, 0x1623CA, 0x775A6923u}, /* a frame is started: one more */
        {0x162254, 0x16225C, 0x233C4C5Au}, /* who is told when a frame is done: PREVIEW_DONE */
        {0x134744, 0x1347C0, 0x0FC31603u}, /* and what that does: only a message, the next frame starts later */
    };
    return parts_ok(rom, part, sizeof part / sizeof *part);
}

uint32_t preview_port(const uint8_t *rom, uint32_t port)
{
    if (port >= 76) return 0; /* the table's end */
    const uint32_t *info = (const uint32_t *)(rom + 0xDD7BA0) + 2 * port, *unit = (const uint32_t *)(rom + 0xDD7A70);
    if (!(info[1] & 2) || unit[port] >= 37) return 0; /* reads; 37 means no unit */
    return rom[0xDD7E00 + unit[port] * 12 + 8] & 1 ? info[0] : 0;
}

static int whole(int32_t v, int from, int to, uint32_t *out) /* to / from of v; Canon's registers take even numbers only */
{
    if (v * to % from) return 0;
    *out = (uint32_t)(v * to / from);
    return !(*out & 1);
}

const char *preview_settings(const source_t *s, const uint32_t reg[PREVIEW_REGS], int from, int to, uint32_t pack[4], uint32_t dma[15])
{
    /* What 0xE054A9BA was given, back from what it wrote: 0 to 2 the way to the next line, 3 to 6 to the next part, 7 to 9 bytes per line of a part, 10 to 12 its last line,
     * 13 and 14 how many more parts side by side and one above the other. On ports with the bytes twice reg[5] repeats them. */
    uint32_t pitch = format_pitch(s, from), more = reg[3] & 0xFFFF;
    uint32_t is[15] = {reg[4], reg[6], reg[8], reg[5], reg[7], reg[9], reg[10], reg[0] & 0xFFFF, reg[1] & 0xFFFF, reg[2] & 0xFFFF, reg[0] >> 16, reg[1] >> 16, reg[2] >> 16, more, reg[3] >> 16};
    if (is[3] == is[9]) is[3] = 0;
    /* 4K has two and two: the upper ones have [10] + 1 lines and their own way to the next part, [6] is the way back up from the upper to the lower ones. */
    if (is[14] > 1 || is[4] || is[11]) return "three parts one above the other";
    if (is[14]) {
        uint32_t back = 0u - is[6], lines = is[10] + is[12] + 2;
        if (!is[10] || !more || back % pitch || back / pitch > is[10] || lines - back / pitch > (uint32_t)s->preview) return "upper parts of another size";
        int32_t rest = -(int32_t)is[3] - (int32_t)(is[10] * pitch);
        if (rest >= (int32_t)pitch || rest <= -(int32_t)pitch) return "another way to the next upper part";
    } else if (is[3] || is[6] || is[10]) return "upper parts without lower ones";
    if (!is[9] || is[9] + is[2] != pitch || !is[12] || is[12] >= (uint32_t)s->preview) return "another size";
    if (more ? !is[7] || is[7] + is[0] != pitch : is[0] || is[7] || is[5]) return "parts of another size";
    if (more > 1 ? !is[8] || is[8] + is[1] != pitch : is[1] || is[8]) return "middle parts of another size";
    if (more) { /* back to the first line, next part: minus all lines but one, give or take less than a line */
        int32_t rest = -(int32_t)is[5] - (int32_t)(is[12] * pitch);
        if (rest >= (int32_t)pitch || rest <= -(int32_t)pitch) return "another way to the next part";
    }
    for (int i = 0; i < 4; i++) pack[i] = 0;
    pack[1] = to == 10 ? 0 : 1;
    pack[2] = 1;
    for (int i = 0; i < 15; i++) {
        dma[i] = is[i];
        if (i < 10 && !whole((int32_t)is[i], from, to, &dma[i])) return "a width that doesn't fit";
    }
    return NULL;
}

int timer_rom_ok(const uint8_t *rom)
{
    static const part_t part[] = {{0x732A22, 0x732BDE, 0x9B6E855Du}}; /* Canon's timer in microseconds: a new one, up to SetHPTimerAfterNow */
    return parts_ok(rom, part, sizeof part / sizeof *part);
}

int preview_reads(uint32_t at, uint32_t base, uint32_t size)
{
    at |= 0x40000000; /* the register has it without: 2C4CC350 for 6C4CC350 */
    return at >= base && at - base < size;
}

void depth_settings(const source_t *s, int bits, uint32_t pack[5], uint32_t dma[15])
{
    for (int i = 0; i < 5; i++) pack[i] = 0;
    for (int i = 0; i < 15; i++) dma[i] = 0;
    pack[2] = bits == 10 ? 0 : 1;
    pack[3] = 1;
    dma[9] = format_pitch(s, bits); /* bytes per line; 4810 in 4K with 10 bits, as Canon's own formula gives it (0xE0844E6C) */
    dma[12] = (uint32_t)s->lines - 1;
}

uint32_t mark_at(const source_t *s, int i, int beyond)
{
    uint32_t end = format_pitch(s, 10) * (uint32_t)s->lines, room = beyond ? format_pitch(s, 12) * (uint32_t)s->lines - end : 65536;
    return (beyond ? end : end - room) + ((room / MARKS * (uint32_t)i + 64) & ~3u);
}

int depth_seen(int inside, int beyond)
{
    if (inside) return 0;
    return beyond == MARKS ? 10 : beyond ? 0 : 12;
}
