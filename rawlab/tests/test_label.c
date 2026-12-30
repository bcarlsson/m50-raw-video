/* test_label [OUT.ppm] - the line on the camera's screen: what it says, and that it stays inside its box. */
#include "camera/label.h"
#include <stdio.h>
#include <string.h>

static int checks, fails;
#define CHECK(ok, ...) do { checks++; if (!(ok)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)
static uint32_t layer[LABEL_W * LABEL_H];

int main(int argc, char **argv)
{
    static const struct { int frames, lost; const char *text; } say[] = {{0, 0, "REC 0:00"}, {24, 0, "REC 0:00"}, {25, 0, "REC 0:01"}, {1499, 1, "REC 0:59  LOST 1"},
        {1500, 0, "REC 1:00"}, {3000, 1234, "REC 2:00  LOST 1234"}};
    char text[LABEL_MOST + 1];
    for (unsigned i = 0; i < sizeof say / sizeof *say; i++) {
        label_recording(text, say[i].frames, 25, say[i].lost);
        CHECK(!strcmp(text, say[i].text), "\"%s\" instead of \"%s\"", text, say[i].text);
    }
    FILE *f = argc > 1 ? fopen(argv[1], "wb") : NULL;
    static const char *const show[] = {"", "RAW READY - M.FN", "REC 0:59  LOST 1", "ABCDEFGHIJKLMNOPQRSTUVWXYZ01", "23456789:.-", "more letters than there is any room for", ""};
    enum { SHOW = sizeof show / sizeof *show };
    if (f) fprintf(f, "P6\n%d %d\n255\n", LABEL_W, LABEL_BOX * SHOW);
    for (int i = 0; i < SHOW; i++) {
        for (int k = 0; k < LABEL_W * LABEL_H; k++) if (k < LABEL_Y * LABEL_W || k >= (LABEL_Y + LABEL_BOX) * LABEL_W) layer[k] = 0x12345678;
        label_draw(layer, show[i], 0xFFFFFFFFu, i == 2, 0);
        int outside = 0, lit = 0;
        for (int k = 0; k < LABEL_W * LABEL_H; k++) {
            if (k < LABEL_Y * LABEL_W || k >= (LABEL_Y + LABEL_BOX) * LABEL_W) outside += layer[k] != 0x12345678;
            else lit += layer[k] != 0;
        }
        CHECK(!outside && !lit == !show[i][0], "\"%s\": %d outside, %d lit", show[i], outside, lit);
        if (f) for (int k = LABEL_Y * LABEL_W; k < (LABEL_Y + LABEL_BOX) * LABEL_W; k++) { fputc(layer[k] >> 16 & 255, f); fputc(layer[k] >> 8 & 255, f); fputc(layer[k] & 255, f); }
    }
    if (f) fclose(f);

    /* the part of 4K that a clip has, with the line in it, and the whole picture */
    part_t p = part_of(3848, 2166, 328, 399, 3200, 1360), all = part_of(2000, 1126, 0, 0, 2000, 1120);
    CHECK(p.x0 == 61 && p.x1 == 660 && p.y0 == 112 && p.y1 == 366, "%d %d %d %d", p.x0, p.x1, p.y0, p.y1);
    CHECK(!all.x0 && all.x1 == LABEL_W && all.y0 == PICTURE_Y && all.y1 >= PICTURE_Y + PICTURE_H - 3, "all of it");
    p.edge = 0xFFFF2020u; p.wide = 4;
    for (int k = 0; k < LABEL_W * LABEL_H; k++) layer[k] = 0x12345678;
    part_draw(layer, &p);
    label_draw(layer, "REC 0:01", 0xFFFFFFFFu, 1, &p);
    int left = 0, shade = 0, edge = 0;
    for (int k = 0; k < LABEL_W * LABEL_H; k++) { left += layer[k] == 0x12345678; shade += layer[k] == SHADE; edge += layer[k] == p.edge && k < LABEL_Y * LABEL_W; }
    CHECK(!left && edge == 2 * 4 * (599 + 254 - 8) && !layer[PICTURE_Y * LABEL_W - 1] && layer[PICTURE_Y * LABEL_W] == SHADE && !layer[200 * LABEL_W + 360] && shade > 100000, "%d left, %d shade, %d edge", left, shade, edge);
    if (argc > 2 && (f = fopen(argv[2], "wb"))) { /* over a grey picture */
        fprintf(f, "P6\n%d %d\n255\n", LABEL_W, LABEL_H);
        for (int k = 0; k < LABEL_W * LABEL_H; k++) for (int b = 16; b >= 0; b -= 8) {
            uint32_t a = layer[k] >> 24, y = (uint32_t)k / LABEL_W, under = y < PICTURE_Y || y >= PICTURE_Y + PICTURE_H ? 0 : 170;
            fputc((int)(((layer[k] >> b & 255) * a + under * (255 - a)) / 255), f);
        }
        fclose(f);
    }
    part_draw(layer, 0);
    label_draw(layer, "", 0, 0, 0);
    for (int k = left = 0; k < LABEL_W * LABEL_H; k++) left += layer[k] != 0;
    CHECK(!left, "%d not cleared", left);
    printf("%s: %d checks, %d failed\n", fails ? "FAIL" : "PASS", checks, fails);
    return fails != 0;
}
