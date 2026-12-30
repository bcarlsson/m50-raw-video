/* test_ring [ROM]: camera/ring.c against a copy of Canon's memory manager (0xE055261E allocate, 0xE055267E free, 0xE05526CE get). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "camera/ring.h"

static int checks, fails;
#define CHECK(ok, ...) do { checks++; if (!(ok)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)

static uint32_t obj[0x600 / 4];
static uint8_t *bytes(void) { return (uint8_t *)obj; }
static void canon_fill(void)
{
    memset(obj, 0, sizeof obj);
    obj[0] = 2; obj[3] = 0x65730000; obj[7] = 0xE0A9341C;
    obj[0x16C / 4] = 2; obj[0x170 / 4] = 0x6D9C350; obj[0x174 / 4] = 12502152; obj[0x178 / 4] = 1;
    obj[0xBC / 4] = 2; obj[0xC0 / 4] = 0x85B7518; obj[0xC4 / 4] = 16832088; obj[0xC8 / 4] = 1;
    bytes()[0x46] = 7; bytes()[0x47] = 9; /* the neighbour's numbers must not matter */
}
static uint32_t canon_address(int n) { return obj[1 + obj[0x16C / 4]] + obj[0x170 / 4] + obj[0x174 / 4] * n; }
static uint32_t canon_write(void) { return canon_address(bytes()[0x45]); }
static uint32_t canon_read(void) { return canon_address(bytes()[0x44]); }
static void canon_free(void) { bytes()[0x44] = bytes()[0x45]; bytes()[0x45] = (uint8_t)((bytes()[0x45] + 1) % obj[0x178 / 4]); }

int main(int argc, char **argv)
{
    CHECK(RING_FRAME == 3378000 && RING_SIZE == 12502152 && RING_FRAME * RING_SLOTS <= RING_SIZE, "sizes");
    /* On and off again at every point of the rotation, with Canon taking a step between any two of our writes. */
    for (int when = 0; when < 9; when++) for (int mid = 0; mid < 2; mid++) {
        canon_fill();
        uint32_t before[sizeof obj / 4];
        memcpy(before, obj, sizeof obj);
        CHECK(!ring_refused(obj, 0) && !ring_refused(obj, 3) && canon_write() == RING_BASE, "refused");
        ring_on(obj);
        uint32_t last = canon_write();
        for (int i = 0; i < when; i++) {
            canon_free();
            CHECK(canon_read() == last, "the reader doesn't follow");
            last = canon_write();
            CHECK(last == RING_BASE + (uint32_t)((i + 1) % 3) * RING_FRAME && last + RING_FRAME <= RING_BASE + RING_SIZE, "address %X", last);
            CHECK(ring_ours(obj, 0) && ring_refused(obj, 0), "state while on");
        }
        CHECK(!ring_restore(obj), "restored while on");
        ring_stop(obj);
        int n = 0;
        while (!ring_restore(obj) && n < 5) {
            CHECK(canon_write() + RING_FRAME <= RING_BASE + RING_SIZE && canon_read() + RING_FRAME <= RING_BASE + RING_SIZE, "outside");
            canon_free(); n++;
            CHECK(canon_write() == RING_BASE, "still writing to %X", canon_write());
        }
        CHECK(n <= 2, "took %d frames", n);
        if (mid) canon_free();
        CHECK(!memcmp(before, obj, sizeof obj), "not as before");
        CHECK(!ring_refused(obj, 0), "can't run twice");
    }
    /* Anything unusual: hands off. */
    static const struct { unsigned word; uint32_t value; } odd[] = {
        {0, 3}, {3, 0x65000000}, {7, 0xE0A933E4}, {0x44 / 4, 1}, {0x44 / 4, 0x100}, {0x16C / 4, 6}, {0x170 / 4, 0}, {0x174 / 4, 3378000}, {0x178 / 4, 2}, {0x178 / 4, 0},
        {0xBC / 4, 6}, {0xC0 / 4, 0x85B7540}, {0xC4 / 4, 1}, {0xC8 / 4, 2}, {0x2C / 4, 0x10000}, {0x2C / 4, 0x1000000}};
    for (unsigned i = 0; i < sizeof odd / sizeof *odd; i++) {
        canon_fill(); obj[odd[i].word] = odd[i].value;
        CHECK(ring_refused(obj, 0), "word %X = %X accepted", odd[i].word * 4, odd[i].value);
    }
    canon_fill(); CHECK(ring_refused(obj, 1) && ring_refused(obj, 2), "other tables accepted");
    canon_fill(); ring_on(obj); canon_fill(); /* Canon filled the table in while ours was on */
    CHECK(!ring_ours(obj, 0), "Canon's new table taken for ours");
    ring_stop(obj);
    CHECK(ring_restore(obj) && !ring_refused(obj, 0), "touched Canon's new table");
    /* The memory map or the selector changes and Canon does not fill the table in: ours must go all the same. */
    canon_fill(); ring_on(obj); canon_free(); obj[0] = 1; obj[7] = 0xE0A93400;
    CHECK(!ring_ours(obj, 0), "another memory map not noticed");
    ring_stop(obj); CHECK(obj[0x178 / 4] == 1 && !ring_restore(obj), "count left behind");
    canon_free(); canon_free(); CHECK(ring_restore(obj) && obj[0x174 / 4] == RING_SIZE, "size left behind");
    canon_fill(); ring_on(obj); CHECK(!ring_ours(obj, 1), "another selector not noticed");
    ring_stop(obj); CHECK(obj[0x178 / 4] == 1 && ring_restore(obj) && !ring_refused(obj, 0), "not cleaned up with another selector");

    /* Canon's free in its three steps (0xE05526A2 reading, 0xE05526A8 count, 0xE05526AE writing), with each of our writes at every point in between,
     * and all orders of on, stop and the steps. Every address must stay inside the buffer. */
    for (int first = 0; first < 3; first++) for (int on1 = 0; on1 <= 3; on1++) for (int on2 = on1; on2 <= 3; on2++)
        for (int frames = 0; frames < 5; frames++) for (int stop = 0; stop <= 3; stop++) {
            canon_fill();
            for (int i = 0; i < first; i++) canon_free();
            for (int f = 0; f < frames + 4; f++) {
                uint32_t old = bytes()[0x45], count = 0;
                for (int step = 0; step <= 3; step++) {
                    if (f == 0 && step == on1) obj[0x174 / 4] = RING_FRAME; /* ring_on(), split */
                    if (f == 0 && step == on2) obj[0x178 / 4] = RING_SLOTS;
                    if (f == frames + 1 && step == stop) ring_stop(obj);
                    if (step == 0) bytes()[0x44] = (uint8_t)old;
                    if (step == 1) count = obj[0x178 / 4];
                    if (step == 2) bytes()[0x45] = (uint8_t)((old + 1) % count);
                    CHECK(canon_write() - RING_BASE + RING_FRAME <= RING_SIZE && canon_read() - RING_BASE + RING_FRAME <= RING_SIZE,
                          "outside: on %d %d frames %d stop %d", on1, on2, frames, stop);
                }
            }
            int n = 0; /* two frames have passed since the stop */
            while (!ring_restore(obj) && n < 5) { canon_free(); n++; }
            CHECK(!ring_refused(obj, 0) && canon_write() == RING_BASE, "not as before: on %d %d frames %d stop %d", on1, on2, frames, stop);
        }

    /* Counting: from any estimate up to 1 off. */
    for (int real = 0; real < 300; real++) for (int off = -1; off <= 1; off++)
        if (real + off >= 0) CHECK(ring_taken(real + off, real % 3) == real, "%d from %d", ring_taken(real + off, real % 3), real + off);
    /* Frame f may be read from the moment it is ready until it is late: Canon must be writing to another buffer all that time. */
    for (int f = 1; f < 50; f++) for (int taken = f - 1; taken < f + 6; taken++)
        if (frame_ready(f, taken) && !frame_late(f, taken)) CHECK(frame_address(taken) != frame_address(f), "frame %d while %d is written", f, taken);
    CHECK(frame_ready(5, 6) && !frame_ready(5, 5) && !frame_late(5, 7) && frame_late(5, 8), "ready, late");

    if (argc > 1) {
        FILE *f = fopen(argv[1], "rb");
        uint8_t *rom = malloc(0x2000000);
        CHECK(f && rom && fread(rom, 1, 0x2000000, f) > 0x1400000, "can't read the ROM");
        if (f) fclose(f);
        CHECK(ring_rom_ok(rom), "the ROM check fails on the M50's own ROM");
        static const uint32_t at[] = {0x0864F0, 0x086E3A, 0x0DCD84, 0x551928, 0x551EA4, 0x55265C, 0x5526AA, 0x552818, 0xA9341C};
        for (unsigned i = 0; i < sizeof at / sizeof *at; i++) { rom[at[i]] ^= 1; CHECK(!ring_rom_ok(rom), "a change at %X goes unnoticed", at[i]); rom[at[i]] ^= 1; }
        /* The constants above are the ones in the ROM. */
        uint32_t offset, size;
        memcpy(&offset, rom + 0x552818, 4); memcpy(&size, rom + 0x55281C, 4);
        CHECK(offset == 0x6D9C350 && size == RING_SIZE, "table constants");
        free(rom);
    } else puts("  (no ROM given)");
    printf("%s: %d checks, %d failed\n", fails ? "FAIL" : "PASS", checks, fails);
    return fails != 0;
}
