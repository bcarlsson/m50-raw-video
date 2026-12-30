#include "ring.h"
#include <stddef.h>

/* The other processor core must see our writes in this order. */
#ifdef MODULE
#define SYNC() __asm__ volatile("dsb")
#else
#define SYNC() ((void)0)
#endif

/* Words of the memory manager's object: */
enum {
    TYPE = 0,           /* 2 = live view's memory map */
    TOP = 3,            /* start of memory area 2 */
    FUNCTIONS = 7,
    INDEX = 0x44 / 4,   /* bytes: 0x44 the buffer being read, 0x45 being written, then the next type's two */
    BASE = 0x16C / 4, OFFSET, SIZE, COUNT, /* the entry of memory type 0x10012 */
    AREA_INDEX = 0x2C / 4, /* its upper two bytes: the same for type 0x10007, the 14-bit buffer, */
    AREA = 0xBC / 4,       /* and that type's entry */
    TOP_ADDRESS = 0x65730000,
};

int ring_rom_ok(const uint8_t *rom)
{
    static const struct { uint32_t from, to, sum; } part[] = {
        {0x0864F0, 0x08650A, 0x62A94192u}, /* the first buffer when live view starts */
        {0x086C02, 0x086C18, 0xB5C35BEFu}, /* the reader */
        {0x086E3A, 0x086E46, 0xEB61356Fu}, /* the next buffer, every frame */
        {0x0DCCFE, 0x0DCD88, 0x18914E65u}, /* free, allocate, get: type 0x10012 */
        {0x551928, 0x551996, 0xCFBE7736u}, /* change of memory map */
        {0x551D0A, 0x551F34, 0xA56E724Cu}, /* dispatchers */
        {0x55241A, 0x552760, 0x54F02563u}, /* live view: fill in the table, allocate, free, get */
        {0x5527D4, 0x552840, 0xD60F4102u}, /* the numbers in the table */
        {0xA933E4, 0xA934FC, 0x0694F118u}, /* the functions of each memory map */
    };
    for (unsigned p = 0; p < sizeof part / sizeof *part; p++) {
        uint32_t sum = 2166136261u;
        for (uint32_t i = part[p].from; i < part[p].to; i++) sum = (sum ^ rom[i]) * 16777619u;
        if (sum != part[p].sum) return 0;
    }
    return 1;
}

int ring_writing(const volatile uint32_t *obj) { return obj[INDEX] >> 8 & 0xFF; }
int ring_reading(const volatile uint32_t *obj) { return obj[INDEX] & 0xFF; }

/* What never changes while live view's table is in place, ours or Canon's. */
static const char *not_live_view(const volatile uint32_t *obj, uint32_t select)
{
    if (select == 1 || select == 2) return "another table is in use";
    if (obj[TYPE] != 2 || obj[FUNCTIONS] != 0xE0A933E4u + 2 * 28) return "not live view's memory map";
    if (obj[BASE] != 2 || obj[TOP] != TOP_ADDRESS || obj[OFFSET] != RING_BASE - TOP_ADDRESS) return "the buffer is somewhere else";
    return NULL;
}

const char *ring_refused(const volatile uint32_t *obj, uint32_t select)
{
    const char *no = not_live_view(obj, select);
    if (no) return no;
    if (obj[SIZE] != RING_SIZE || obj[COUNT] != 1) return "size or count isn't Canon's";
    if (ring_writing(obj) || ring_reading(obj)) return "a buffer other than 0 is in use";
    if (obj[AREA] != 2 || obj[AREA + 1] != AREA_BASE - TOP_ADDRESS || obj[AREA + 2] != AREA_SIZE || obj[AREA + 3] != 1 || obj[AREA_INDEX] >> 16)
        return "the 14-bit buffer isn't as expected";
    return NULL;
}

void ring_on(volatile uint32_t *obj)
{
    obj[SIZE] = RING_FRAME; /* no effect while the number is 0 */
    SYNC();
    obj[COUNT] = RING_SLOTS;
    SYNC();
}

int ring_ours(const volatile uint32_t *obj, uint32_t select)
{
    return !not_live_view(obj, select) && obj[SIZE] == RING_FRAME && obj[COUNT] == RING_SLOTS;
}

/* Neither of these looks at the memory map or the table selector: those can change without Canon filling the table in again. */
void ring_stop(volatile uint32_t *obj)
{
    if (obj[COUNT] == RING_SLOTS) obj[COUNT] = 1; /* Canon's own is always 1 */
    SYNC();
}

int ring_restore(volatile uint32_t *obj)
{
    if (obj[COUNT] != 1 || ring_writing(obj) || ring_reading(obj)) return 0;
    if (obj[SIZE] == RING_FRAME) obj[SIZE] = RING_SIZE;
    SYNC();
    return obj[SIZE] == RING_SIZE;
}

int ring_taken(int estimate, int writing)
{
    int off = (writing - estimate % RING_SLOTS + RING_SLOTS) % RING_SLOTS;
    int taken = estimate + (off > RING_SLOTS / 2 ? off - RING_SLOTS : off);
    return taken < 0 ? taken + RING_SLOTS : taken;
}

int frame_ready(int f, int taken) { return taken >= f + 1; }
int frame_late(int f, int taken) { return taken > f + 2; }
uint32_t frame_address(int f) { return RING_BASE + (uint32_t)(f % RING_SLOTS) * RING_FRAME; }
