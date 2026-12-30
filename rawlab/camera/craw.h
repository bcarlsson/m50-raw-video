/* Canon's CR3 encoder, driven for one of our frames. In here: only what can be checked on the computer - Canon's code, the state
 * of the driver, and the settings. The calls themselves are in rawlab.c. */
#ifndef CAMERA_CRAW_H
#define CAMERA_CRAW_H
#include <stdint.h>

enum {
    CRAW_GLOBAL = 0x111B8,   /* where the driver keeps the address of its state */
    CRAW_SERVICE = 0x5A20,   /* and Canon's photo service of its object */
    CRAW_SETUP_DONE = 0xA260, /* the semaphore that the encoder's "settings taken over" interrupt gives */
    CRAW_SLOT_SIZE = 648,
    CRAW_SLOTS = 18,
    CRAW_SLOT = 17,          /* the encoder uses 0 to 5 and 10 to 13 (0xE024DB5E), the decoder 6 to 9, 14 and 16 (0xE024F534) */
    CRAW_PLANES = 4,
};

/* 1 if the ROM (mapped at rom) has exactly the driver that was read for this. */
int craw_rom_ok(const uint8_t *rom);

/* NULL if the driver is ready for photos, as Canon leaves it, and our slot was never used; else what differs.
 * driver: the 12 words of its state; flags: the service's 18 "slot is set up" words. */
const char *craw_refused(const uint32_t *driver, const uint32_t *flags);

/* Settings for the driver's init, as for Canon's small RAW picture but for the size, depth, colour layout and pitch. */
typedef struct { uint32_t w[22]; } craw_setup_t;
void craw_setup(craw_setup_t *s, int w, int h, int bits, int cfa, int pitch, uint32_t on_interrupt, uint32_t on_result);

/* The picture's place, for the driver's set. */
typedef struct { uint32_t w[6]; } craw_place_t;
void craw_place(craw_place_t *p, uint32_t address);

/* The output pieces: two per plane, the second unused. The planes lie one after the other from `at`, each with its own room (multiples of 16).
 * A plane that doesn't fit goes on at its own start again, says the driver's code; never tried. Returns the bytes of room in all. */
typedef struct { uint32_t start, size, at; } craw_piece_t;
uint32_t craw_pieces(craw_piece_t piece[2 * CRAW_PLANES], uint32_t at, const uint32_t room[CRAW_PLANES]);

/* NULL if our slot looks right after init (its 162 words), else what is wrong. */
const char *craw_slot_wrong(const uint32_t *slot, const uint32_t *driver);

/* NULL if a result can be a whole picture: status word, and the size of each plane against its room. */
const char *craw_result_wrong(uint32_t status, int planes, const uint32_t size[CRAW_PLANES], const uint32_t room[CRAW_PLANES]);
#endif
