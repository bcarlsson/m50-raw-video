/* Makes Canon rotate the MvRawPro frames over 3 buffers inside its own one. Works on Canon's table in RAM only; no camera calls, so it runs on the computer too. */
#ifndef RING_H
#define RING_H
#include <stdint.h>

enum {
    RING_OBJECT = 0x855C,          /* where Canon keeps the address of its memory manager's object, */
    RING_SELECT = 0x8564,          /* and which of three tables live view uses: 1 or 2 are not ours */
    RING_FRAME = 2000 * 1126 / 2 * 3, /* one Full HD frame, 12 bits */
    RING_SLOTS = 3,
    RING_SIZE = 3848 * 2166 / 2 * 3,  /* Canon's buffer: one 4K frame */
    AREA_SIZE = 4368 * 2202 / 4 * 7,  /* the 14-bit buffer, unused: our output goes there */
};
#define RING_BASE 0x6C4CC350u
#define AREA_BASE 0x6DCE7518u
#define OUT_BASE 0x6DCE7540u /* inside the 14-bit buffer, on a multiple of 64 */

/* 1 if the ROM (mapped at rom) has exactly the memory manager that was read for this. */
int ring_rom_ok(const uint8_t *rom);

/* NULL if the object is as Canon leaves it, with live view's table and one buffer in use; else what differs. */
const char *ring_refused(const volatile uint32_t *obj, uint32_t select);

/* Three buffers. Only after ring_refused() said NULL, right before. */
void ring_on(volatile uint32_t *obj);

/* 1 while everything is as ring_on() left it. */
int ring_ours(const volatile uint32_t *obj, uint32_t select);

/* Back to one buffer: the next frame goes to buffer 0 and stays there; 1 and 2 keep what they have. Whatever else has changed meanwhile, if our size
 * and count are still there they must go. Harmless at any time. */
void ring_stop(volatile uint32_t *obj);

/* The buffer that is being written, and the one Canon reads. */
int ring_writing(const volatile uint32_t *obj);
int ring_reading(const volatile uint32_t *obj);

/* Canon's own size back. Returns 1 if the size is Canon's (also if Canon put it back itself), 0 while a buffer other than 0 is in use.
 * Canon takes a buffer in three steps, so wait at least two frames after ring_stop() before the first try. */
int ring_restore(volatile uint32_t *obj);

/* How many buffers have been taken since ring_on(), from an estimate and the number being written. Right if the estimate is at most 1 off. */
int ring_taken(int estimate, int writing);

/* Frame f is in buffer f % 3. It is whole 5 ms after Canon has taken buffer f + 1, and Canon writes over it about 29 ms after taking buffer f + 3. */
int frame_ready(int f, int taken);
int frame_late(int f, int taken);
uint32_t frame_address(int f);
#endif
