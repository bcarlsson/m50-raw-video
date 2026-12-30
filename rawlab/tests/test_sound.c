/* test_sound [ROM]: the sound's way from Canon's task to the file (camera/sound.c). */
#include "camera/queue.h"
#include "camera/ring.h"
#include "camera/sound.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, fails;
#define CHECK(ok, ...) do { checks++; if (!(ok)) { fails++; if (fails < 20) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } } while (0)

static int done(void) { printf("%s: %d checks, %d failed\n", fails ? "FAIL" : "PASS", checks, fails); return fails != 0; }

int main(int argc, char **argv)
{
    CHECK(sizeof(sound_head_t) == SOUND_HEAD, "head");
    CHECK((long long)SOUND_BUFFER * 1000000 / (SOUND_BYTES * 1000) > SOUND_KEPT_US + 1000000, "kept too long for Canon's buffer");
    CHECK(sound_total(96096) == 96768 && sound_total(512) == 1024 && sound_total(4) == 1024, "total");

    CHECK(!sound_refused(4, 0x10) && sound_refused(4, 0x11) && sound_refused(4, 0) && sound_refused(5, 0x10) && sound_refused(1, 0) && sound_refused(2, 0x10) &&
          sound_refused(3, 2) && sound_refused(0xFFFFFFFF, 0x10), "refused");
    sound_param_t p;
    sound_param(&p, 5, 1, 2, 3, 4, 5);
    static const uint32_t want[15] = {48000, 16, 2, 1, 0, 0, 5, 1, 2, 3, 0, 4, 0, 5, 0};
    CHECK(!memcmp(p.w, want, sizeof want), "settings");

    uint32_t e[57] = {0}, from[2], size[2];
    e[0] = 1; e[1] = 96096; e[0xD4 / 4] = 0x2C000000; e[0xD8 / 4] = 500000; e[0xDC / 4] = 0x2B000000;
    CHECK(sound_parts(e, from, size) == 96096 && from[0] == 0x2C000000 && size[0] == 96096 && !size[1], "one part");
    e[0xD8 / 4] = 40000;
    CHECK(sound_parts(e, from, size) == 96096 && size[0] == 40000 && size[1] == 56096 && from[1] == 0x2B000000, "two parts");
    e[0xDC / 4] = 0; CHECK(!sound_parts(e, from, size), "no second address");
    e[0xD8 / 4] = 96096; CHECK(sound_parts(e, from, size) == 96096, "second address not needed");
    e[1] = SOUND_MOST + 4; CHECK(!sound_parts(e, from, size), "too big");
    e[1] = 0; CHECK(!sound_parts(e, from, size), "empty");
    CHECK(overlap(0x6C4CC350, 100, 0x2C4CC3B0, 100) && !overlap(0x6C4CC350, 100, 0x2C4CC3B4, 100) && !overlap(100, 10, 90, 10) && overlap(0, 1000, 5, 1), "overlap");

    /* Any mix of coming and going: in order, numbers and bytes right, the lost ones counted. */
    sound_t s;
    memset(&s, 0, sizeof s);
    s.in = s.out = 0xFFFFFFFEu - 0xFFFFFFFEu % SOUND_SLOTS; /* over the end of the counter */
    uint32_t bytes = 0, number = 0, lost = 0, held = 0, seed = 1, wait_number[SOUND_SLOTS], wait_before[SOUND_SLOTS];
    for (int i = 0; i < 100000; i++) {
        seed = seed * 1103515245 + 12345;
        if (seed >> 16 & 1) {
            uint32_t n = (seed >> 17 & 0x3FFF) * 4 + 4;
            const uint32_t at[2] = {number, ~number}, part[2] = {n - 4, 4};
            int ok = sound_put(&s, n, at, part, (uint64_t)i);
            CHECK(ok == (held < SOUND_SLOTS), "room with %u", held);
            if (!ok) lost++;
            else { wait_number[held] = number; wait_before[held++] = bytes; }
            number++; bytes += n;
        } else {
            int slot = sound_waiting(&s);
            CHECK((slot < 0) == !held, "waiting with %u", held);
            if (slot < 0) continue;
            sound_head_t h;
            sound_head(&h, &s, slot, 1u << 20);
            CHECK(h.number == wait_number[0] && h.before == wait_before[0] && h.total % 512 == 0 && h.total >= h.size + SOUND_HEAD && h.us < 0, "head");
            CHECK(s.slot[slot].from[0] == h.number && s.slot[slot].from[1] == ~h.number && s.slot[slot].part[0] + s.slot[slot].part[1] == h.size, "parts");
            sound_taken(&s);
            held--;
            memmove(wait_number, wait_number + 1, held * 4); memmove(wait_before, wait_before + 1, held * 4);
        }
    }
    CHECK(s.lost == lost && s.bytes == bytes && s.number == number && lost, "counts");

    if (argc > 1) {
        static uint8_t rom[0x1000000];
        FILE *f = fopen(argv[1], "rb");
        CHECK(f && fread(rom, 1, sizeof rom, f) == sizeof rom, "can't read the ROM");
        if (f) fclose(f);
        CHECK(sound_rom_ok(rom), "ROM");
        rom[0x4FA0FA] ^= 1;
        CHECK(!sound_rom_ok(rom), "changed ROM");
    }
    return done();
}
