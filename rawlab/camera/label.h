/* One line of text for the camera's screen: what it says and how it is drawn. No camera calls, so it runs on the computer too. */
#ifndef CAMERA_LABEL_H
#define CAMERA_LABEL_H
#include <stdint.h>

enum {
    LABEL_W = 720, LABEL_H = 480,   /* the layer */
    LABEL_Y = 372,                  /* the line's box: above Canon's row at the bottom */
    LABEL_SCALE = 4,
    LABEL_BOX = 7 * LABEL_SCALE + 16,
    LABEL_MOST = 28,                /* letters that fit */
};

/* "REC 1:05" and, once a frame was lost, "REC 1:05  LOST 3". text: at least LABEL_MOST + 1 bytes. */
void label_recording(char *text, int frames, int per_second, int lost);

/* What of the picture is recorded, as places on the layer: from x0, y0 up to but without x1, y1. edge: the colour around it, 0 = none; wide: how wide that is. */
typedef struct { int x0, y0, x1, y1, wide; uint32_t edge; } part_t;
enum { PICTURE_Y = 38, PICTURE_H = 405 }; /* 16:9 on a screen of 3:2 */
#define SHADE 0xA0000000u /* what isn't recorded gets darker */

/* The part of a picture of w x h that a clip of cw x ch from x, y has. */
part_t part_of(int w, int h, int x, int y, int cw, int ch);

/* Draws the shade and the edge on the whole layer, but not in the line's box; NULL: clears it. label_draw() with the same part does the box. */
void part_draw(volatile uint32_t *layer, const part_t *part);

/* Draws the line in the middle of its box and clears the rest of the box. Letters, digits and : . - only; small letters become big ones.
 * dot: a red dot before the text. */
void label_draw(volatile uint32_t *layer, const char *text, uint32_t colour, int dot, const part_t *part);
#endif
