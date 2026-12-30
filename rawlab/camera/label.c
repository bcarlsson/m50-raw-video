#include "label.h"

/* 5 x 7 dots, one byte per column, lowest bit on top */
static const uint8_t digit[10][5] = {
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00}, {0x42, 0x61, 0x51, 0x49, 0x46}, {0x21, 0x41, 0x45, 0x4B, 0x31}, {0x18, 0x14, 0x12, 0x7F, 0x10},
    {0x27, 0x45, 0x45, 0x45, 0x39}, {0x3C, 0x4A, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03}, {0x36, 0x49, 0x49, 0x49, 0x36}, {0x06, 0x49, 0x49, 0x29, 0x1E}};
static const uint8_t letter[26][5] = {
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36}, {0x3E, 0x41, 0x41, 0x41, 0x22}, {0x7F, 0x41, 0x41, 0x22, 0x1C}, {0x7F, 0x49, 0x49, 0x49, 0x41},
    {0x7F, 0x09, 0x09, 0x09, 0x01}, {0x3E, 0x41, 0x49, 0x49, 0x7A}, {0x7F, 0x08, 0x08, 0x08, 0x7F}, {0x00, 0x41, 0x7F, 0x41, 0x00}, {0x20, 0x40, 0x41, 0x3F, 0x01},
    {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40}, {0x7F, 0x02, 0x0C, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F}, {0x3E, 0x41, 0x41, 0x41, 0x3E},
    {0x7F, 0x09, 0x09, 0x09, 0x06}, {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46}, {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01},
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, {0x1F, 0x20, 0x40, 0x20, 0x1F}, {0x3F, 0x40, 0x38, 0x40, 0x3F}, {0x63, 0x14, 0x08, 0x14, 0x63}, {0x07, 0x08, 0x70, 0x08, 0x07},
    {0x61, 0x51, 0x49, 0x45, 0x43}};
static const uint8_t colon[5] = {0, 0x36, 0x36, 0, 0}, point[5] = {0, 0x60, 0x60, 0, 0}, dash[5] = {8, 8, 8, 8, 8};

static const uint8_t *shape(char c)
{
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c >= '0' && c <= '9') return digit[c - '0'];
    if (c >= 'A' && c <= 'Z') return letter[c - 'A'];
    return c == ':' ? colon : c == '.' ? point : c == '-' ? dash : 0;
}

static char *put(char *to, const char *s) { while (*s) *to++ = *s++; return to; }
static char *number(char *to, int n, int digits)
{
    char d[10];
    int k = 0;
    do d[k++] = (char)('0' + n % 10); while ((n /= 10) && k < 10);
    while (k < digits) d[k++] = '0';
    while (k) *to++ = d[--k];
    return to;
}

void label_recording(char *text, int frames, int per_second, int lost)
{
    int s = frames / per_second;
    text = put(text, "REC ");
    text = number(text, s / 60, 1);
    *text++ = ':';
    text = number(text, s % 60, 2);
    if (lost) text = number(put(text, "  LOST "), lost, 1);
    *text = 0;
}

part_t part_of(int w, int h, int x, int y, int cw, int ch)
{
    part_t p = {x * LABEL_W / w, PICTURE_Y + y * PICTURE_H / h, (x + cw) * LABEL_W / w, PICTURE_Y + (y + ch) * PICTURE_H / h, 0, 0};
    return p;
}

static uint32_t behind(const part_t *p, int x, int y)
{
    if (!p || y < PICTURE_Y || y >= PICTURE_Y + PICTURE_H) return 0; /* not on the black bars */
    if (x >= p->x0 && x < p->x1 && y >= p->y0 && y < p->y1) /* the edge lies inside, so that it is seen at full size too */
        return p->edge && (x < p->x0 + p->wide || x >= p->x1 - p->wide || y < p->y0 + p->wide || y >= p->y1 - p->wide) ? p->edge : 0;
    return SHADE;
}

void part_draw(volatile uint32_t *layer, const part_t *part)
{
    for (int y = 0; y < LABEL_H; y++) {
        if (y == LABEL_Y) y += LABEL_BOX;
        for (int x = 0; x < LABEL_W; x++) layer[y * LABEL_W + x] = behind(part, x, y);
    }
}

void label_draw(volatile uint32_t *layer, const char *text, uint32_t colour, int dot, const part_t *part)
{
    enum { S = LABEL_SCALE, STEP = 6 * S };
    int n = 0;
    while (text[n] && n < LABEL_MOST) n++;
    int left = (LABEL_W - (n + 2 * !!dot) * STEP) / 2, from = left - 12, to = LABEL_W - left + 12;
    for (int y = 0; y < LABEL_BOX; y++) {
        volatile uint32_t *row = layer + (LABEL_Y + y) * LABEL_W;
        int line = (y - 8) / S, inside = n && y >= 8 && line < 7;
        for (int x = 0; x < LABEL_W; x++) {
            uint32_t c = n && x >= from && x < to ? 0xFF000000u : behind(part, x, LABEL_Y + y);
            if (inside && x >= left && x < LABEL_W - left) {
                int at = (x - left) / STEP, column = (x - left) % STEP / S;
                if (dot && at < 2) {
                    int dx = 2 * (x - left) - 6 * S, dy = 2 * (y - 8) - 7 * S;
                    if (dx * dx + dy * dy <= 36 * S * S) c = 0xFFFF2020u;
                } else {
                    const uint8_t *s = shape(text[at - 2 * !!dot]);
                    if (s && column < 5 && s[column] >> line & 1) c = colour;
                }
            }
            row[x] = c;
        }
    }
}
