/* test_lvmem [ROM]: camera/lvmem.c, and its addresses against the ROM dump. */
#include "camera/lvmem.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)

int main(int argc, char **argv)
{
    unsigned words = 0;
    for (int r = 0; r < LVMEM_RANGES; r++) {
        words += lvmem_range[r].words;
        CHECK(!(lvmem_range[r].addr & 3) && lvmem_range[r].addr >= 0x1000 && lvmem_range[r].addr + 4 * lvmem_range[r].words < 0x100000,
              "range %d is not in low RAM", r);
    }
    CHECK(words <= LVMEM_WORDS, "%u words don't fit", words);

    static lvmem_t a, b;
    unsigned at = 0;
    for (int r = 0; r < LVMEM_RANGES; r++) /* every word holds its own address */
        for (unsigned i = 0; i < lvmem_range[r].words; i++) a.w[at++] = lvmem_range[r].addr + 4 * i;
    static const uint32_t some[] = {0xD1C8, 0xD200, 0x1245C, 0x12520, 0x126F4, 0x12748, 0x12788, 0x127A0, 0xA367C, 0xA3708, 0xA3710};
    for (unsigned i = 0; i < sizeof some / sizeof *some; i++) CHECK(lvmem_at(&a, some[i]) == some[i], "%X reads as %X", some[i], lvmem_at(&a, some[i]));
    CHECK(lvmem_at(&a, 0x20000) == 0xFFFFFFFF, "an address outside the ranges");

    #define SET(address, value) do { unsigned k = 0; while (a.w[k] != (address)) k++; b.w[k] = (value); } while (0)
    /* the states the camera was in, and one of them when things are missing or on */
    static const uint32_t seen[LVMODES][6] = {{0, 25, 2096, 838, 3073784, 2421648}, {3, 3, 2096, 1164, 4269552, 3378000}, {1, 0, 4368, 2202, 16832088, 12502152}, {3, 7, 2096, 1164, 4269552, 3378000}};
    for (int i = 0; i < LVMODES; i++) {
        const uint32_t *s = seen[i];
        memset(&b, 0, sizeof b);
        SET(0xD1C8, 0x6DCE7518); SET(0x12798, 1); SET(0x124FC, 1); SET(0x12520, 0x6C4CC350); SET(0xA370C, 0x6C4CC350);
        SET(0x126F4, s[0]); SET(0x12528, s[1]); SET(0x12760, s[2]); SET(0x12764, s[3]);
        const lvmode_t *mode = lvmem_mode(&b);
        CHECK(mode == &lvmode[i] && lvmem_mvraw_size(mode) == s[5], "mode %d", i);
        CHECK(lvmem_buffer(&b) == 0x6DCE7518 && lvmem_mvraw(&b, mode) == 0x6C4CC350, "buffers in mode %d", i);
        CHECK(!lvmem_switch_on(&b), "%s: %s", mode->name, lvmem_switch_on(&b));
        static const uint32_t nomode[][2] = {{0x124FC, 0}, {0x12798, 0}, {0x1252C, 1}, {0x126F4, 8}, {0x12528, 12}, {0x12760, 2000}, {0x12764, 714}};
        for (unsigned n = 0; n < sizeof nomode / sizeof *nomode; n++) {
            lvmem_t keep = b;
            SET(nomode[n][0], nomode[n][1]);
            CHECK(!lvmem_mode(&b), "%s with %X = %X", mode->name, nomode[n][0], nomode[n][1]);
            b = keep;
        }
        static const uint32_t nomv[][2] = {{0x12520, 0}, {0x12520, 0x6C4CC354}, {0xA370C, 0}};
        for (unsigned n = 0; n < sizeof nomv / sizeof *nomv; n++) {
            lvmem_t keep = b;
            SET(nomv[n][0], nomv[n][1]);
            CHECK(!lvmem_mvraw(&b, mode), "MvRawPro with %X = %X", nomv[n][0], nomv[n][1]);
            b = keep;
        }
        static const uint32_t noswitch[][2] = {{0xD1C8, 0}, {0xD1C8, 0x7FF00000}, {0xD1C8, 0x6DCE7519}, {0xD1C8, 0x1000}, {0x12748, 20}, {0x1245C, 1}, {0x12788, 1}, {0x12460, 1}};
        for (unsigned n = 0; n < sizeof noswitch / sizeof *noswitch; n++) {
            lvmem_t keep = b;
            SET(noswitch[n][0], noswitch[n][1]);
            CHECK(lvmem_switch_on(&b), "%X = %X must be refused", noswitch[n][0], noswitch[n][1]);
            b = keep;
        }
    }

    char buf[200];
    unsigned lines = 0, hex = 0;
    memset(&b, 0xFF, sizeof b); /* the longest numbers */
    while (lvmem_line(&b, lines, buf, sizeof buf)) { CHECK(strlen(buf) < sizeof buf - 1, "line %u is cut", lines); lines++; }
    for (unsigned l = 3; lvmem_line(&a, l, buf, sizeof buf); l++)
        for (char *p = strchr(buf, ':') + 1; *p; p += 9) { CHECK(lvmem_at(&a, (uint32_t)strtoul(p, NULL, 16)) != 0xFFFFFFFF, "%s", buf); hex++; }
    CHECK(hex == words, "%u of %u words in the log", hex, words);
    for (unsigned l = 0; l < 4; l++) { lvmem_line(&a, l, buf, sizeof buf); puts(buf); }

    if (argc > 1) {
        FILE *f = fopen(argv[1], "rb");
        size_t n = 0x1300000;
        uint8_t *rom = malloc(n);
        if (!f || fread(rom, 1, n, f) != n) { printf("can't read %s\n", argv[1]); return 1; }
        fclose(f);
        CHECK(lvmem_rom_ok(rom), "the ROM check fails on the M50's own ROM");
        static const uint32_t guarded[] = {0x086326, 0x08662C, 0x0DC7B4, 0x0DC93C, 0x80D4EC, 0x80D598, 0x80C128, 0x80C19C, 0x80C328, 0x80C5BC, 0x0DCE5C, 0x0DD1D8, 0x123D304, 0x123D31C, 0x123D368};
        for (unsigned i = 0; i < sizeof guarded / sizeof *guarded; i++) {
            rom[guarded[i]] ^= 1;
            CHECK(!lvmem_rom_ok(rom), "a change at %X goes unnoticed", guarded[i]);
            rom[guarded[i]] ^= 1;
        }
        free(rom);
    } else puts("  (no ROM given: addresses not checked against it)");
    printf("%s: %d checks, %d failed\n", fails ? "FAIL" : "PASS", checks, fails);
    return fails != 0;
}
