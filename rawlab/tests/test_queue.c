/* test_queue [CRAW.MMR SIZE0 SIZE1 SIZE2 SIZE3 OUT] - the queue to the card (camera/queue.c) with simulated frames and cards. */
#include "camera/queue.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, fails;
#define CHECK(ok, ...) do { checks++; if (!(ok)) { fails++; if (fails < 20) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } } while (0)

enum { MB = 1 << 20, CELL = 512, CELLS = QUEUE_SIZE / CELL };
static int owner[CELLS]; /* which frame's data waits in each 512 bytes, 0 = free */
static unsigned seed;
static int rnd(int n) { seed = seed * 1103515245 + 12345; return (int)(seed >> 16 & 0x7FFF) % n; }

/* How long a frame can wait for room: it is ready 10 ms after the next buffer is taken, and too old when two more are taken. 0 = it doesn't wait. */
static int patience;

/* A camera with a frame every 40 ms and a card with a fixed cost of 17 ms, then `rate` bytes per ms. Returns the frames left out. */
static int run(int frames, int percent, int spread, int rate, int stall_every, int stall_ms, uint32_t *most)
{
    queue_t q = {0, 0, 0};
    memset(owner, 0, sizeof owner);
    uint32_t last[4] = {700000, 700000, 700000, 700000}, room[4], at = 0, n = 0;
    int lost = 0, expect = 1, writes = 0, busy = 0, until = 0;
    *most = 0;
    for (int ms = 0, f = 1; f <= frames || queue_used(&q) || busy; ms++) {
        if (ms > frames * 40 + 100000) { CHECK(0, "never empty"); break; }
        if (f <= frames && ms >= f * 40) {
            plane_rooms(room, last, queue_used(&q) < QUEUE_SIZE / 2, 1200000);
            uint32_t need = FRAME_HEAD + room[0] + room[1] + room[2] + room[3] + QUEUE_SLACK;
            int to = queue_room(&q, need);
            if (to < 0 && ms < f * 40 + patience) goto card; /* try again */
            if (to < 0) lost++;
            else {
                CHECK(to % CELL == 0 && to + need <= QUEUE_SIZE, "outside: %d", to);
                for (uint32_t c = to / CELL; c < (to + need + CELL - 1) / CELL && c < CELLS; c++) CHECK(!owner[c], "frame %d over frame %d", f, owner[c]);
                for (int i = 0; i < 4; i++) {
                    last[i] = (uint32_t)(8400 * (percent + rnd(spread + 1)));
                    if (last[i] > room[i] - 64) last[i] = room[i] - 64;
                }
                uint32_t total = (FRAME_HEAD + room[0] + room[1] + room[2] + last[3] + 511) & ~511u;
                for (uint32_t c = to / CELL; c < (to + total) / CELL; c++) owner[c] = f;
                queue_add(&q, (uint32_t)to, total);
                if (queue_used(&q) > *most) *most = queue_used(&q);
            }
            f++;
        }
    card:
        if (busy && ms >= until) {
            for (uint32_t c = at / CELL; c < (at + n) / CELL; c++) { /* the frames come out in order, and nothing was changed during the write */
                CHECK(owner[c] >= expect, "frame %d after %d", owner[c], expect);
                expect = owner[c];
                owner[c] = 0;
            }
            queue_done(&q, n);
            busy = 0;
        }
        if (!busy) {
            n = queue_next(&q, &at, 4 * MB, 6 * MB, f > frames);
            if (n) {
                CHECK(at % CELL == 0 && n % CELL == 0 && n <= 6 * MB && at + n <= QUEUE_SIZE, "piece %u at %u", n, at);
                busy = 1;
                writes++;
                until = ms + 17 + (int)(n / (unsigned)rate) + (stall_every && writes % stall_every == 0 ? stall_ms : 0);
            }
        }
    }
    for (int c = 0; c < CELLS; c++) CHECK(!owner[c], "frame %d never written", owner[c]);
    return lost;
}

int main(void)
{
    uint32_t most;
    CHECK(sizeof(frame_head_t) == FRAME_HEAD && QUEUE_SIZE % 512 == 0, "sizes");
    for (int i = 0; i < FRAME_SAMPLES; i++) CHECK(sample_at(i, 3000, 1120) % 4 == 0 && sample_at(i, 3000, 1120) < 3000 * 1120, "sample %d", i);
    /* The card as measured (85 MB/s after 14 to 20 ms). */
    for (patience = 0; patience <= 65; patience += 65) {
    printf("  a frame waits up to %d ms for room:\n", patience);
    for (int percent = 40; percent <= 80; percent += 5) {
        int lost = run(1500, percent, 3, 85000, 0, 0, &most);
        printf("  %d %%: %d of 1500 left out, the queue holds up to %.1f MB\n", percent, lost, most / 1e6);
        CHECK(lost == 0 || percent > 65, "%d %% must fit", percent);
    }
    for (int stall = 50; stall <= 400; stall += 50) printf("  58 %%, every 20th write %d ms longer: %d left out\n", stall, run(1500, 58, 3, 85000, 20, stall, &most));
    }
    for (seed = 1; seed < 400; seed += 7) patience = seed & 1 ? 65 : 0, run(200, 20 + rnd(70), rnd(30), 40000 + rnd(60000), rnd(10), rnd(500), &most); /* any mess: nothing may be damaged */
    printf("%s: %d checks, %d failed\n", fails ? "FAIL" : "PASS", checks, fails);
    return fails != 0;
}
