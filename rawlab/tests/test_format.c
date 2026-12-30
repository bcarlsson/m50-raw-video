/* test_format [ROM]: the frame rates, formats and depth settings (camera/format.c), and how mlv.c packs values. */
#include "camera/format.h"
#include "camera/queue.h"
#include "mlv.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, fails;
#define CHECK(ok, ...) do { checks++; if (!(ok)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)

int main(int argc, char **argv)
{
    static const struct { uint32_t us; int rate; } time[] = {{41708, 0}, {41666, 0}, {40000, 1}, {39800, 1}, {40300, 1}, {40750, 1}, {40850, -1}, {41000, 0}, {16990, 4}, {33366, 2}, {20000, 3}, {16683, 4}, {16700, 4},
                                                             {0, -1}, {20500, -1}, {18000, -1}, {30000, -1}, {50000, -1}, {8341, -1}};
    for (unsigned i = 0; i < sizeof time / sizeof *time; i++)
        CHECK(rate_from_us(time[i].us) == (time[i].rate < 0 ? NULL : &rate_table[time[i].rate]), "%u us", time[i].us);
    static const int sound[RATES] = {7, 5, 4, 2, 1};
    for (int r = 0; r < RATES; r++) {
        const rate_t *rate = &rate_table[r];
        CHECK(rate->sound == sound[r] && rate->fps == (int)((rate->num + rate->den / 2) / rate->den), "%s", rate->name);
        CHECK(format_get(&source_hd, rate, 0).bits == 12 && format_count(&source_hd, rate) >= 2, "12 bits first");
        for (int k = 0; k < 2; k++) {
            const source_t *src = k ? &source_4k : &source_hd;
            for (int i = 0; i < format_count(src, rate); i++) {
                format_t f = format_get(src, rate, i);
                uint32_t pitch = format_pitch(src, f.bits), own = (uint32_t)(f.w * f.bits / 8);
                CHECK(f.w % 32 == (k ? 0 : 16) && f.h % 8 == 0 && f.x % 8 == 0 && f.y % 2 == k && f.x + f.w <= src->w && f.y + f.h + (k ? 8 : 0) < src->lines, "%s %d", rate->name, i);
                CHECK(format_start(src, &f) % 16 == 0 && own % 4 == 0 && pitch % 2 == 0 && pitch * (uint32_t)src->lines % 4 == 0, "%s %d: alignment", rate->name, i);
                CHECK(!k || (abs(2 * f.x + f.w - src->w) <= 16 && abs(2 * f.y + f.h - src->lines) <= 16), "%s %d: not the middle", rate->name, i);
                CHECK((uint32_t)atoi(f.name) == (uint32_t)(k ? f.w : f.h) && strlen(f.name) < 10, "%s", f.name);
                for (int n = 0; n < FRAME_SAMPLES; n++) {
                    uint32_t at = format_sample(src, &f, n), as = sample_at(n, own, (uint32_t)f.h);
                    CHECK(at % 2 == 0 && at % pitch + 4 <= own && at / pitch < (uint32_t)f.h && at % pitch == as % own && at / pitch == as / own && (k || at == as), "sample %d", n);
                }
            }
        }
    }

    uint32_t pack[5], dma[15], sum = 0;
    depth_settings(&source_hd, 12, pack, dma);
    CHECK(!pack[0] && !pack[1] && pack[2] == 1 && pack[3] == 1 && !pack[4] && dma[9] == 3000 && dma[12] == 1125, "12 bits as Canon has them");
    depth_settings(&source_hd, 10, pack, dma);
    CHECK(!pack[0] && !pack[1] && pack[2] == 0 && pack[3] == 1 && !pack[4] && dma[9] == 2500 && dma[12] == 1125, "10 bits");
    for (int i = 0; i < 15; i++) sum += dma[i];
    CHECK(sum == 2500 + 1125, "nothing else");
    depth_settings(&source_4k, 12, pack, dma);
    CHECK(dma[9] == 5772 && dma[12] == 2165, "4K with 12 bits as Canon has it");
    depth_settings(&source_4k, 10, pack, dma);
    CHECK(pack[2] == 0 && pack[3] == 1 && dma[9] == 4810 && dma[12] == 2165, "4K with 10 bits");
    for (int i = 0; i < MARKS; i++) {
        uint32_t in = mark_at(&source_4k, i, 0), out = mark_at(&source_4k, i, 1);
        CHECK(!(in & 3) && !(out & 3) && in + 4 <= 10418460 && in > 10350000 && out >= 10418460 && out + 4 <= 12502152, "mark %d in 4K", i);
    }
    for (int i = 0; i < MARKS; i++) {
        uint32_t in = mark_at(&source_hd, i, 0), out = mark_at(&source_hd, i, 1);
        CHECK(!(in & 3) && !(out & 3) && in + 4 <= 2815000 && in > 2740000 && out >= 2815000 && out + 4 <= 3378000, "mark %d", i);
        CHECK(!i || (in > mark_at(&source_hd, i - 1, 0) && out > mark_at(&source_hd, i - 1, 1)), "mark %d twice", i);
    }
    CHECK(depth_seen(0, MARKS) == 10 && depth_seen(0, 0) == 12 && !depth_seen(MARKS, MARKS) && !depth_seen(0, 5) && !depth_seen(1, MARKS), "which depth");

    /* The preview's registers as Canon's code would set them for the whole width, for a part of it, and on a port that has the bytes twice. */
    uint32_t reg[PREVIEW_REGS] = {[2] = 3000 | 1119u << 16}, up[4];
    CHECK(!preview_settings(&source_hd, reg, 12, 10, up, dma) && !up[0] && !up[1] && up[2] == 1 && !up[3] && dma[9] == 2500 && !dma[2] && dma[12] == 1119, "preview");
    CHECK(preview_reads(0x2C4CC350, 0x6C4CC350, 12502152) && preview_reads(0x6C4CC350, 0x6C4CC350, 12502152), "the address seen on the camera");
    CHECK(!preview_reads(0x2C4CC34C, 0x6C4CC350, 12502152) && !preview_reads(0x2C4CC350 + 12502152, 0x6C4CC350, 12502152) && !preview_reads(0, 0x6C4CC350, 12502152), "other addresses");
    reg[2] = 0x04690BB8; /* as read on the camera */
    CHECK(!preview_settings(&source_hd, reg, 12, 10, up, dma) && dma[9] == 2500 && dma[12] == 1129, "preview, on the camera");
    reg[2] = 2500 | 1129u << 16;
    CHECK(!preview_settings(&source_hd, reg, 10, 12, up, dma) && dma[9] == 3000 && dma[12] == 1129, "and back, on the camera");
    reg[2] = 3000 | 1130u << 16;
    CHECK(preview_settings(&source_hd, reg, 12, 10, up, dma) != NULL, "too many lines");
    reg[2] = 2976 | 1119u << 16; reg[5] = 2976; reg[8] = 24;
    CHECK(!preview_settings(&source_hd, reg, 12, 10, up, dma) && dma[9] == 2480 && dma[2] == 20, "preview, a part");
    reg[2] = 2480 | 1119u << 16; reg[5] = 2480; reg[8] = 20;
    CHECK(!preview_settings(&source_hd, reg, 10, 12, up, dma) && up[1] == 1 && dma[9] == 2976 && dma[2] == 24, "and back");
    CHECK(preview_settings(&source_hd, reg, 12, 10, up, dma) != NULL, "10 bits taken for 12");
    for (int i = 0; i < PREVIEW_REGS; i++) {
        uint32_t odd[PREVIEW_REGS];
        memcpy(odd, reg, sizeof odd);
        odd[i] += i == 2 ? 6u : 2u;
        CHECK(preview_settings(&source_hd, odd, 10, 12, up, dma) != NULL, "register %d goes unnoticed", i);
    }

    /* 4K as Canon's code would set it (0xE01C5AAC): in one piece, in two and in three parts side by side that overlap */
    for (int parts = 1; parts <= 3; parts++) {
        uint32_t set[2][PREVIEW_REGS];
        for (int k = 0; k < 2; k++) {
            int d = k ? 10 : 12, first = 1936, middle = 1296, last = parts == 1 ? 3848 : 1944, step = 1904, lines = 2170;
            uint32_t a[15] = {0};
            a[2] = (uint32_t)((3848 - last) * d / 8); a[9] = (uint32_t)(last * d / 8); a[12] = (uint32_t)lines - 1; a[13] = (uint32_t)parts - 1;
            if (parts > 1) { a[0] = (uint32_t)((3848 - first) * d / 8); a[7] = (uint32_t)(first * d / 8); a[5] = (uint32_t)-((3848 * (lines - 1) + (parts == 2 ? step : -step)) * d / 8); }
            if (parts > 2) { a[1] = (uint32_t)((3848 - middle) * d / 8); a[8] = (uint32_t)(middle * d / 8); }
            uint32_t to[PREVIEW_REGS] = {a[7] | a[10] << 16, a[8] | a[11] << 16, a[9] | a[12] << 16, a[13] | a[14] << 16, a[0], a[3], a[1], a[4], a[2], a[5], a[6]};
            memcpy(set[k], to, sizeof to);
        }
        for (int k = 0; k < 2; k++) {
            const char *no = preview_settings(&source_4k, set[k], k ? 10 : 12, k ? 12 : 10, up, dma);
            CHECK(!no, "4K, %d parts: %s", parts, no);
            uint32_t to[PREVIEW_REGS] = {dma[7] | dma[10] << 16, dma[8] | dma[11] << 16, dma[9] | dma[12] << 16, dma[13] | dma[14] << 16, dma[0], dma[3], dma[1], dma[4], dma[2], dma[5], dma[6]};
            CHECK(!memcmp(to, set[!k], sizeof to) && up[1] == (uint32_t)k && up[2] == 1, "4K, %d parts, from %d bits", parts, k ? 10 : 12);
        }
        CHECK(preview_settings(&source_4k, set[1], 12, 10, up, dma) && preview_settings(&source_hd, set[0], 12, 10, up, dma), "wrong depth or source");
    }

    /* 4K as the camera showed it: two and two parts */
    const uint32_t seen[PREVIEW_REGS] = {0x04570B94, 0, 0x045B0BA0, 0x00010001, 0xAF8, 0xFF9E25C4, 0, 0, 0xAEC, 0xFF9DCB94, 0xFFFAE448};
    CHECK(!preview_settings(&source_4k, seen, 12, 10, up, dma), "4K, two and two");
    CHECK(dma[7] == 2470 && dma[9] == 2480 && dma[7] + dma[0] == 4810 && dma[9] + dma[2] == 4810 && dma[10] == 1111 && dma[12] == 1115 && dma[13] == 1 && dma[14] == 1
        && dma[3] == 0u - (1111 * 4810 + 140) && dma[5] == 0u - (1115 * 4810 + 140) && dma[6] == 0u - 58 * 4810, "4K, two and two: scaled");
    {
        const uint32_t ten[PREVIEW_REGS] = {dma[7] | dma[10] << 16, 0, dma[9] | dma[12] << 16, 0x00010001, dma[0], dma[3], 0, 0, dma[2], dma[5], dma[6]};
        CHECK(!preview_settings(&source_4k, ten, 10, 12, up, dma) && dma[3] == seen[5] && dma[5] == seen[9] && dma[6] == seen[10] && dma[7] == 2964 && dma[9] == 2976, "and back");
        for (int i = 0; i < PREVIEW_REGS; i++) {
            uint32_t odd[PREVIEW_REGS];
            memcpy(odd, seen, sizeof odd);
            odd[i] += i == 5 || i == 9 ? 0x10000 : 4;
            CHECK(preview_settings(&source_4k, odd, 12, 10, up, dma) != NULL, "two and two: register %d goes unnoticed", i);
        }
    }

    uint32_t driver[12] = {[2] = 0x82E000, [3] = 0x10000, [5] = 0x8333E0};
    int more = 0;
    for (; format_room(driver); driver[5] += 0xC40) more++; /* what an init took on the camera */
    CHECK(more >= 5 && more < 12 && driver[5] < driver[2] + driver[3] - POOL_LEFT, "%d more inits", more);
    printf("  %d more formats after the first\n", more);

    static uint16_t px[2000];
    static uint8_t packed[4000];
    for (uint32_t bits = 10; bits <= 12; bits += 2) {
        for (int i = 0; i < 2000; i++) px[i] = (uint16_t)(rand() & ((1 << bits) - 1));
        mlv_pack(packed, px, 2000, bits);
        for (uint32_t i = 0; i < 2000; i++) { /* bit by bit: the first value in the highest bits of 16-bit words */
            uint32_t v = 0;
            for (uint32_t b = i * bits; b < (i + 1) * bits; b++) v = v << 1 | (uint32_t)((packed[b / 16 * 2 + (b % 16 < 8)] >> (7 - b % 8)) & 1);
            CHECK(v == px[i], "value %u with %u bits", i, bits);
        }
    }

    if (argc > 1) {
        FILE *f = fopen(argv[1], "rb");
        static uint8_t rom[0x1000000];
        CHECK(f && fread(rom, 1, sizeof rom, f) == sizeof rom, "can't read the ROM");
        if (f) fclose(f);
        CHECK(depth_rom_ok(rom), "the ROM isn't the one that was read");
        CHECK(timer_rom_ok(rom), "the timer's code isn't the one that was read");
        CHECK(preview_rom_ok(rom), "the preview's code isn't the one that was read");
        CHECK(!preview_port(rom, 2) && !preview_port(rom, 76) && !preview_port(rom, 0xFFFFFFFF), "a port that writes, or none");
        int ports = 0;
        for (uint32_t p = 0; p < 76; p++) {
            uint32_t at = preview_port(rom, p);
            CHECK(!at || at >> 20 == 0xD04 || at >> 20 == 0xD05, "port %u at %08X", p, at);
            ports += at != 0;
        }
        CHECK(ports > 0 && ports < 40, "%d ports", ports);
        printf("  %d ports read and unpack\n", ports);
        rom[0x1C6D80] ^= 1;
        CHECK(!preview_rom_ok(rom), "a changed ROM goes unnoticed");
        rom[0x1C6D80] ^= 1;
        rom[0x54B9D0] ^= 1;
        CHECK(!depth_rom_ok(rom), "a changed ROM goes unnoticed");
    }
    printf("%s: %d checks, %d failed\n", fails ? "FAIL" : "PASS", checks, fails);
    return fails != 0;
}
