/* test_craw [ROM]: the settings for Canon's encoder against what the camera had in memory after a RAW photo. */
#include "camera/craw.h"
#include "camera/queue.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, fails;
#define CHECK(ok, ...) do { checks++; if (!(ok)) { fails++; printf("line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)

static uint8_t *load(const char *name, size_t *n)
{
    FILE *f = fopen(name, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); rewind(f);
    uint8_t *p = malloc(*n);
    if (p && fread(p, 1, *n, f) != *n) { free(p); p = NULL; }
    fclose(f);
    return p;
}

int main(int argc, char **argv)
{
    /* the driver after a photo, as logged on the camera */
    static const uint32_t driver[12] = {0xE024C971, 0x75206425, 0x0082FC40, 0x00010000, 0x1000, 0x00834BA0, 0x65120600, 1, 0, 0, 0x0082FC80, 0x00657474};
    uint32_t d[12], flags[18] = {1, 1, 0, 0, 0, 0, 1};
    CHECK(!craw_refused(driver, flags), "refused: %s", craw_refused(driver, flags));
    static const uint32_t bad[][2] = {{0, 0}, {2, 0}, {2, 0x40000000}, {3, 0x8000}, {4, 0x1001}, {4, 0x2000}, {4, 0}, {5, 0x0082FC80}, {5, 0x83F000}, {6, 0x65110600}, {7, 0}, {10, 0}};
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
        memcpy(d, driver, sizeof d);
        d[bad[i][0]] = bad[i][1];
        CHECK(craw_refused(d, flags), "word %u = %X must be refused", bad[i][0], bad[i][1]);
    }
    flags[CRAW_SLOT] = 1;
    CHECK(craw_refused(driver, flags), "a used slot must be refused");

    /* our settings for Canon's small picture must be what Canon had: words 512/4 on of slot 1. Bytes that Canon leaves undefined are masked. */
    static const uint32_t canon[22] = {0x04380658, 0x04380658, 0x0022FB0E, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0x10, 8, 0xE024D310, 0x899, 0, 0x0082F884, 0xE024C9F7, 0xE024C98B, 0, 0x00820B28};
    craw_setup_t s;
    craw_setup(&s, 1624, 1080, 14, 1, 1632 * 14 / 8, 0xE024C9F7, 0xE024C98B);
    for (int i = 0; i < 22; i++) {
        uint32_t mask = i == 2 ? 0xFF : i == 21 ? 0xFFFF : i == 14 || i == 15 || i == 17 ? 0 : ~0u; /* 14 to 17: only read in another mode */
        CHECK((s.w[i] & mask) == (canon[i] & mask), "setting %d: %08X, Canon has %08X", i, s.w[i], canon[i]);
    }
    craw_setup(&s, 2000, 1120, 12, 0, 3000, 1, 2);
    CHECK(s.w[0] == (1120u << 16 | 2000) && s.w[2] == 12 && s.w[21] == 3000, "our frame's settings");

    /* The driver's own conditions for the pieces (0xE02AB1BC to 0xE02AB230), and nothing may lie outside the 14-bit buffer. */
    enum { AREA = 0x6DCE7518, SIZE = 4368 * 2202 / 4 * 7, BASE = 0x6DCE7540 };
    craw_piece_t p[8];
    uint32_t rooms[4], last[4] = {503336, 492112, 491984, 461920};
    plane_rooms(rooms, last, 0, 1200000);
    CHECK(craw_pieces(p, BASE + FRAME_HEAD, rooms) == rooms[0] + rooms[1] + rooms[2] + rooms[3], "room in all");
    uint32_t end = BASE + FRAME_HEAD;
    for (int i = 0; i < 8; i += 2) {
        CHECK(!((p[i].start + p[i].size) & 15) && !(p[i].start & 7) && !(p[i].at & 7) && !(p[i + 1].start & 7), "piece %d isn't aligned", i);
        CHECK(p[i].at == p[i].start && !p[i + 1].start, "piece %d", i);
        CHECK(p[i].start == end && p[i].size == rooms[i / 2] && p[i].size > last[i / 2] * 17 / 16 + 16000, "piece %d overlaps", i);
        end = p[i].start + p[i].size;
    }
    CHECK(BASE + QUEUE_SIZE <= (uint32_t)AREA + SIZE, "the queue is too big");

    /* slot 1 after the photo passes with one tile; slot 0 (two tiles) doesn't */
    uint32_t slot[162] = {0};
    slot[3] = 0x832A20; slot[4] = 0x832A60; slot[5] = 0x832B80; slot[6] = 0x832B60; slot[7] = 0x832BB0;
    slot[624 / 4] = 0x00010000; slot[628 / 4] = 0x00650004; slot[632 / 4] = 4;
    CHECK(!craw_slot_wrong(slot, driver), "slot 1: %s", craw_slot_wrong(slot, driver));
    slot[624 / 4] = 0x00020000;
    CHECK(craw_slot_wrong(slot, driver), "two tiles must be wrong");
    slot[624 / 4] = 0x00010000; slot[6] = 0;
    CHECK(craw_slot_wrong(slot, driver), "a null pointer must be wrong");
    uint32_t size[4] = {400000, 400000, 400000, 400000};
    CHECK(!craw_result_wrong(0, 4, size, rooms) && craw_result_wrong(1, 4, size, rooms) && craw_result_wrong(2, 4, size, rooms) && craw_result_wrong(0, 1, size, rooms), "result");
    size[2] = rooms[2];
    CHECK(craw_result_wrong(0, 4, size, rooms), "a full plane must be wrong");

    size_t n;
    uint8_t *rom = argc > 1 ? load(argv[1], &n) : NULL;
    if (rom) {
        CHECK(craw_rom_ok(rom), "the ROM check fails on the M50's own ROM");
        rom[0x2AB106] ^= 1;
        CHECK(!craw_rom_ok(rom), "a change goes unnoticed");
        free(rom);
    } else puts("  (no ROM)");
    printf("%s: %d checks, %d failed\n", fails ? "FAIL" : "PASS", checks, fails);
    return fails != 0;
}
