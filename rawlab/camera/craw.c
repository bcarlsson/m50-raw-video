#include "craw.h"
#include <stddef.h>

int craw_rom_ok(const uint8_t *rom)
{
    static const struct { uint32_t from, to, sum; } part[] = {
        {0x02A9F88, 0x02A9FAE, 0x953CA026u}, /* the driver's state */
        {0x02AA040, 0x02AA208, 0xE87840BCu}, /* change of mode: power and interrupts */
        {0x02AA978, 0x02AB4FC, 0x1A395CFDu}, /* init, set, start */
        {0x02AB4FC, 0x02AB740, 0x09252100u}, /* interrupt, result */
        {0x02ABB1E, 0x02ABBA0, 0xAECDB291u}, /* quality, for each picture */
        {0x02D8A64, 0x02D8A88, 0xE2DBC43Fu}, /* caches */
        {0x02D8ADC, 0x02D8B8C, 0x2576179Fu}, /* power on */
        {0x02D8CC0, 0x02D8CE4, 0x579BC5E9u},
        {0x02D9236, 0x02D924C, 0xF83E92E6u},
        {0x02D95D4, 0x02D9768, 0xC2818AD1u}, /* the hardware's registers, upper layer */
        {0x02D9AB8, 0x02DB310, 0x7A9B5CC3u}, /* quality */
        {0x031C9C0, 0x031D1CA, 0x5980E8FBu}, /* the hardware's registers, lower layer */
        {0x024C970, 0x024C98A, 0xA7A3F708u}, /* gives CRAW_SETUP_DONE */
        {0x121D2A8, 0x121D3A0, 0x00CD5F0Au}, /* which register belongs to which plane */
    };
    for (unsigned p = 0; p < sizeof part / sizeof *part; p++) {
        uint32_t sum = 2166136261u;
        for (uint32_t i = part[p].from; i < part[p].to; i++) sum = (sum ^ rom[i]) * 16777619u;
        if (sum != part[p].sum) return 0;
    }
    return 1;
}

const char *craw_refused(const uint32_t *d, const uint32_t *flags)
{
    if (d[0] != 0xE024C971u || d[4] != 0x1000 || d[7] != 1) return "the encoder isn't in photo mode";
    if (d[2] < 0x1000 || d[2] >= 0x40000000u || d[3] != 0x10000 || (d[6] >> 16 & 0xFF) != CRAW_SLOTS) return "the driver's memory looks different";
    if (d[10] != ((d[2] + 79) & ~31u)) return "the slots are somewhere else";
    if (d[5] < d[10] + CRAW_SLOTS * CRAW_SLOT_SIZE || d[5] > d[2] + d[3] - 0x1000) return "the driver has too little memory left";
    if (flags[CRAW_SLOT]) return "our slot is in use";
    return NULL;
}

void craw_setup(craw_setup_t *s, int w, int h, int bits, int cfa, int pitch, uint32_t on_interrupt, uint32_t on_result)
{
    for (int i = 0; i < 22; i++) s->w[i] = 0;
    s->w[0] = s->w[1] = (uint32_t)h << 16 | (uint32_t)w; /* the picture, and one tile of the same size */
    s->w[2] = (uint32_t)bits;
    s->w[10] = (uint32_t)cfa; /* 0 = RGGB, as in the CR3 file */
    s->w[11] = 1;             /* from here to 13: as Canon has it, lossless */
    s->w[12] = 16;
    s->w[13] = 8;
    s->w[18] = on_interrupt;
    s->w[19] = on_result;
    s->w[21] = (uint32_t)pitch;
}

void craw_place(craw_place_t *p, uint32_t address)
{
    for (int i = 0; i < 6; i++) p->w[i] = 0;
    p->w[4] = address;
}

uint32_t craw_pieces(craw_piece_t piece[2 * CRAW_PLANES], uint32_t at, const uint32_t room[CRAW_PLANES])
{
    uint32_t start = at;
    for (int i = 0; i < CRAW_PLANES; i++) {
        piece[2 * i] = (craw_piece_t){at, room[i], at};
        piece[2 * i + 1] = (craw_piece_t){0, 0, 0};
        at += room[i];
    }
    return at - start;
}

const char *craw_slot_wrong(const uint32_t *s, const uint32_t *d)
{
    if ((s[628 / 4] & 0xFF) != CRAW_PLANES || s[632 / 4] != CRAW_PLANES) return "not four planes";
    if ((s[624 / 4] >> 16 & 0xFF) != 1 || s[624 / 4] >> 24) return "not one tile";
    static const uint8_t pointer[] = {12, 16, 20, 24, 28};
    for (unsigned i = 0; i < sizeof pointer; i++) {
        uint32_t at = s[pointer[i] / 4];
        if (at & 3 || at < d[10] + CRAW_SLOTS * CRAW_SLOT_SIZE || at >= d[2] + d[3]) return "its memory is outside the driver's";
    }
    return d[5] <= d[2] + d[3] ? NULL : "the driver's memory is full";
}

const char *craw_result_wrong(uint32_t status, int planes, const uint32_t size[CRAW_PLANES], const uint32_t room[CRAW_PLANES])
{
    if (status & 1) return "the encoder reports an error";
    if (status) return "a plane didn't fit";
    if (planes != CRAW_PLANES) return "not four planes";
    for (int i = 0; i < CRAW_PLANES; i++)
        if (size[i] < 1000 || size[i] > room[i] - 64) return "a plane's size can't be right";
    return NULL;
}
