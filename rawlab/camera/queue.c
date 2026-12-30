#include "queue.h"

/* The other processor core must see our writes in this order. */
#ifdef MODULE
#define SYNC() __asm__ volatile("dsb")
#else
#define SYNC() ((void)0)
#endif

uint32_t sample_at(int i, uint32_t pitch, uint32_t h)
{
    return (h * (uint32_t)i / FRAME_SAMPLES + 5) * pitch + (uint32_t)i * 1156 % pitch;
}

void plane_rooms(uint32_t room[4], const uint32_t last[4], int roomy, uint32_t most)
{
    for (int i = 0; i < 4; i++) {
        room[i] = (last[i] + (last[i] >> (roomy ? 3 : 4)) + (roomy ? 32768 : 16384) + 63) & ~63u;
        if (room[i] > most) room[i] = most;
    }
}

/* head == tail means empty, so head never catches up with tail from behind. */
int queue_room(const queue_t *q, uint32_t need)
{
    uint32_t head = q->head, tail = q->tail;
    if (head < tail) return tail - head > need ? (int)head : -1;
    if (QUEUE_SIZE - head >= need) return (int)head;
    return tail > need ? 0 : -1;
}

void queue_add(queue_t *q, uint32_t at, uint32_t total)
{
    if (!at && q->head) q->wrap = q->head;
    SYNC();
    q->head = at + total;
    SYNC();
}

uint32_t queue_used(const queue_t *q)
{
    uint32_t head = q->head, tail = q->tail;
    return head >= tail ? head - tail : q->wrap - tail + head;
}

uint32_t queue_next(queue_t *q, uint32_t *at, uint32_t least, uint32_t most, int last)
{
    uint32_t head = q->head, tail = q->tail, n;
    SYNC();
    if (head < tail && tail == q->wrap) {
        q->tail = tail = 0;
        SYNC();
    }
    if (head >= tail) {
        n = head - tail;
        if (n < least && !last) return 0;
    } else n = q->wrap - tail;
    *at = tail;
    return n < most ? n : most;
}

void queue_done(queue_t *q, uint32_t n)
{
    SYNC();
    q->tail += n;
    SYNC();
}
