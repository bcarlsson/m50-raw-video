#include "lvmem.h"
#include <string.h>
#ifdef MODULE
extern int snprintf(char *, size_t, const char *, ...);
#else
#include <stdio.h>
#endif

/* On the camera snprintf is Canon's: no %u, no widths on %s. */
#define EVF     0xD1C0u     /* live view: +8 RAW buffer, +24 frame counter, +64 what the buffer slot holds */
#define COMMAND 0x12458u    /* Canon's lv_ commands: +4 switch, +8 counter mode */
#define MVRAW   0x124F0u    /* MvRawProPath: +12 running, +32 mode, +48 and +52 addresses */
#define SAP     0x126E0u    /* +20 size row */
#define MEM1    0x12748u    /* RAW path: +16 width, +20 height, +64 switch, +80 running, +88 address, +100 pack settings */
#define PATH    0xA367Cu    /* parameters of a frame: +4 and +8 modes, +0x8C RAW address, +0x90 and +0x94 MvRawPro */

const lvmem_range_t lvmem_range[LVMEM_RANGES] = {
    {"evf", EVF, 18}, {"cmd", COMMAND, 16}, {"mvraw", MVRAW, 16}, {"sap", SAP, 8}, {"mem1", MEM1, 32}, {"path", PATH, 40},
};

static int same(const uint8_t *rom, uint32_t at, const uint16_t *want, unsigned n)
{
    for (unsigned i = 0; i < n; i++, at += 2)
        if (rom[at] != (want[i] & 255) || rom[at + 1] != want[i] >> 8) return 0;
    return 1;
}

int lvmem_rom_ok(const uint8_t *rom)
{
    /* Canon's own getters (ldr r0,=address; ldr r0,[r0,#n]; bx lr) and the constants they load. */
    static const uint16_t evf[] = {0x48C1, 0x6880, 0x4770}, evf_p[] = {0xD1C0, 0x0000};
    static const uint16_t cmd[] = {0x4861, 0x6840, 0x4770}, cmd_p[] = {0x2458, 0x0001};
    static const uint16_t mem1[] = {0x482A, 0x6D80, 0x4770}, mem1_p[] = {0x2748, 0x0001};
    static const uint16_t mvraw[] = {0x481C, 0x6B00, 0x4770}, mvraw_p[] = {0x24F0, 0x0001};
    static const uint16_t sap[] = {0x49A4, 0x6148, 0x4770}, sap_p[] = {0x26E0, 0x0001};
    /* push; movs; ldr r4,=0xa35d4; movs; adds r4,#168 */
    static const uint16_t path[] = {0xB570, 0x2601, 0x4CDD, 0x2500, 0x34A8}, path_p[] = {0x35D4, 0x000A};
    static const uint16_t mv0[] = {2008, 0, 804, 0}, mv1[] = {3848, 0, 2166, 0}, mv4[] = {2000, 0, 1126, 0}; /* MvRawPro sizes */
    return same(rom, 0x086326, evf, 3) && same(rom, 0x08662C, evf_p, 2) &&
           same(rom, 0x0DC7B4, cmd, 3) && same(rom, 0x0DC93C, cmd_p, 2) &&
           same(rom, 0x80D4EC, mem1, 3) && same(rom, 0x80D598, mem1_p, 2) &&
           same(rom, 0x80C128, mvraw, 3) && same(rom, 0x80C19C, mvraw_p, 2) &&
           same(rom, 0x80C328, sap, 3) && same(rom, 0x80C5BC, sap_p, 2) &&
           same(rom, 0x0DCE5C, path, 5) && same(rom, 0x0DD1D8, path_p, 2) &&
           same(rom, 0x123D304, mv0, 4) && same(rom, 0x123D31C, mv1, 4) && same(rom, 0x123D364, mv4, 4);
}

uint32_t lvmem_at(const lvmem_t *m, uint32_t addr)
{
    unsigned at = 0;
    for (int r = 0; r < LVMEM_RANGES; at += lvmem_range[r++].words)
        if (addr >= lvmem_range[r].addr && addr < lvmem_range[r].addr + 4 * lvmem_range[r].words)
            return m->w[at + (addr - lvmem_range[r].addr) / 4];
    return 0xFFFFFFFFu;
}

const lvmode_t lvmode[LVMODES] = {
    {"PHO", 0, 25, 2096, 838, 2008, 804, 0}, {"FHD", 3, 3, 2096, 1164, 2000, 1126, 1},
    {"4K", 1, 0, 4368, 2202, 3848, 2166, 0}, {"HD", 3, 7, 2096, 1164, 2000, 1126, 1},
};

int lvmem_same_size(const lvmem_t *m, const lvmode_t *mode)
{
    return lvmem_at(m, SAP + 20) == mode->row && lvmem_at(m, MVRAW + 56) == mode->mode &&
           lvmem_at(m, MEM1 + 24) == mode->w && lvmem_at(m, MEM1 + 28) == mode->h;
}

int lvmem_running(const lvmem_t *m) { return lvmem_at(m, MVRAW + 12) == 1 && lvmem_at(m, MEM1 + 80) == 1; }

const lvmode_t *lvmem_mode(const lvmem_t *m)
{
    if (!lvmem_running(m) || lvmem_at(m, MVRAW + 60) != 0) return NULL;
    for (int i = 0; i < LVMODES; i++)
        if (lvmem_same_size(m, &lvmode[i])) return &lvmode[i];
    return NULL;
}

uint32_t lvmem_mvraw_size(const lvmode_t *mode) { return mode->mw * mode->mh / 2 * 3; }

static uint32_t in_ram(uint32_t at, uint32_t size)
{
    return at >= 0x40000000u && at <= 0x80000000u - size && !(at & 3) ? at : 0;
}

uint32_t lvmem_buffer(const lvmem_t *m) { return in_ram(lvmem_at(m, EVF + 8), LVMEM_BUFFER_SIZE); }

uint32_t lvmem_mvraw(const lvmem_t *m, const lvmode_t *mode)
{
    uint32_t at = lvmem_at(m, MVRAW + 48);
    return at == lvmem_at(m, PATH + 0x90) ? in_ram(at, lvmem_mvraw_size(mode)) : 0;
}

const char *lvmem_switch_on(const lvmem_t *m)
{
    if (!lvmem_buffer(m)) return "no RAW buffer";
    if (lvmem_at(m, MEM1) != 0) return "other RAW type";
    if (lvmem_at(m, COMMAND + 4) || lvmem_at(m, MEM1 + 64)) return "switch is already on";
    if (lvmem_at(m, COMMAND + 8)) return "counter mode is on";
    return NULL;
}

int lvmem_line(const lvmem_t *m, unsigned line, char *buf, size_t size)
{
    #define V(a) (int)lvmem_at(m, a)
    switch (line) {
        case 0:
            snprintf(buf, size, "  buffer %08X (slot %X)  frame no %d  switch %X/%X  counter mode %X",
                     V(EVF + 8), V(EVF + 64), V(EVF + 24), V(COMMAND + 4), V(MEM1 + 64), V(COMMAND + 8));
            return 1;
        case 1:
            snprintf(buf, size, "  size row %d  modes %d %d  RAW: running %X type %d %dx%d at %08X, frame address %08X",
                     V(SAP + 20), V(PATH + 4), V(PATH + 8), V(MEM1 + 80), V(MEM1), V(MEM1 + 16), V(MEM1 + 20), V(MEM1 + 88), V(PATH + 0x8C));
            return 1;
        case 2:
            snprintf(buf, size, "  MvRawPro: running %X mode %d at %08X vect %08X, frame addresses %08X %08X",
                     V(MVRAW + 12), V(MVRAW + 32), V(MVRAW + 48), V(MVRAW + 52), V(PATH + 0x90), V(PATH + 0x94));
            return 1;
    }
    #undef V
    line -= 3;
    unsigned at = 0;
    for (int r = 0; r < LVMEM_RANGES; r++) {
        unsigned lines = (lvmem_range[r].words + 7) / 8;
        if (line >= lines) { line -= lines; at += lvmem_range[r].words; continue; }
        int n = snprintf(buf, size, "  %s %05X:", lvmem_range[r].what, (unsigned)lvmem_range[r].addr + 32 * line);
        for (unsigned i = 8 * line; i < 8 * line + 8 && i < lvmem_range[r].words && n > 0 && (size_t)n < size; i++)
            n += snprintf(buf + n, size - (size_t)n, " %08X", (unsigned)m->w[at + i]);
        return 1;
    }
    return 0;
}
