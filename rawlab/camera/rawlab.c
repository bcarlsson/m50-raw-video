/*
 * rawlab.mo - records compressed RAW clips with sound on the Canon EOS M50, firmware 1.1.0, at Canon's own frame rates, in 12 or 10 bits.
 *   once per visit to a video mode: is everything as expected, is the 14-bit buffer unused, how fast do the frames come
 *   INFO: the next format (format.c), after the last one whether Canon's icons are hidden during a clip (M.Fn changes it)
 *   M.Fn: starts a clip, RAW001A.MMR and on, and ends it. It also ends by itself: CLIP_SECONDS, FOUR_SECONDS
 * Full HD: Canon's frames rotate over three buffers in its own memory (ring.c), each one goes through Canon's CR3 encoder (craw.c) into a queue in
 *   the unused 14-bit buffer (queue.c), and a second task writes the queue to the card. A frame without room waits for as long as Canon leaves it alone.
 * 4K, 1:1 pixels at 2.35:1: three frames don't fit in memory, but the encoder is faster than Canon: each frame is compressed where it lies, in the
 *   time between its last line and the next frame.
 * 10 bits: only during a clip the pack unit and the DMA of Canon's 12-bit RAW are set to 10 bits, and memory shows whether that worked.
 * Sound: Canon's own sound code records it as for its movies; the pieces go through the same queue. Without it the clip goes on.
 * Screen: the format, the time and the frames lost, or what went wrong, and which part of the picture a clip has. On layer 2 of the display.
 * A plane that didn't fit is compressed again with more room, as Canon's photo code does.
 */
#include "internals.h"
#include "internals-common.h"
#include "features.h"
#include "consts.h"
#include <dryos.h>
#include <module.h>
#include <fio-ml.h>
#include <propvalues.h>
#include <tasks.h>
#include <timer.h>
#include <bmp.h>
#include <gui.h>
#include <gui-common.h>
#include <mem.h>
#include "lvmem.h"
#include "ring.h"
#include "craw.h"
#include "queue.h"
#include "label.h"
#include "sound.h"
#include "format.h"

extern int ml_started;
extern int XimrExe(void *);
extern int display_idle(void);
extern struct semaphore *winsys_sem;
extern void dcache_clean(uint32_t, uint32_t);
extern void dcache_clean_multicore(uint32_t, uint32_t);

#define LOG "ML/RAWLAB.LOG"
#define TRY "ML/RAWLAB.TRY"  /* there while a test is going on; left over = it didn't finish */
#define ROM ((const uint8_t *)0xE0000000)

static int say(const char *fmt, ...)
{
    char text[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    FILE *f = FIO_CreateFileOrAppend(LOG);
    if (!f) return 0;
    my_fprintf(f, "%7d %s\n", get_ms_clock(), text);
    FIO_CloseFile(f);
    return 1;
}

static int touch(const char *name)
{
    FILE *f = FIO_CreateFile(name);
    if (!f) return 0;
    FIO_WriteFile(f, "1\n", 2);
    FIO_CloseFile(f);
    return 1;
}

static void read_memory(lvmem_t *m)
{
    unsigned n = 0;
    for (int r = 0; r < LVMEM_RANGES; r++)
        for (unsigned i = 0; i < lvmem_range[r].words; i++)
            m->w[n++] = *(volatile const uint32_t *)(lvmem_range[r].addr + 4 * i);
}

static void log_memory(const char *when, const lvmem_t *m)
{
    char buf[200];
    FILE *f = FIO_CreateFileOrAppend(LOG);
    if (!f) return;
    my_fprintf(f, "%7d %s: lv %d zoom %d mode %d res %d fps %d\n",
               get_ms_clock(), when, lv, lv_dispsize, shooting_mode, video_mode_resolution, video_mode_fps);
    for (unsigned i = 0; lvmem_line(m, i, buf, sizeof(buf)); i++)
        my_fprintf(f, "%s\n", buf);
    FIO_CloseFile(f);
}

/* What clips are made of now. Only rawlab_task changes them, never during a clip. */
static const source_t *source = &source_hd; /* what Canon delivers in this mode: set in prepare() */
static const rate_t *rate;                  /* measured in prepare() */
static int pick;                            /* the chosen format */
static format_t fmt;                        /* and what it is */

static int is_four(void) { return source == &source_4k; } /* clips out of 4K: from Canon's one buffer */
static const source_t *source_of(const lvmode_t *mode) { return mode->full ? &source_hd : mode->row == 1 ? &source_4k : NULL; }

/* A checksum of `words` words spread over a piece of memory: tells whether it changed. */
static uint32_t probe(uint32_t from, uint32_t size, int words)
{
    uint32_t sum = 0;
    for (int i = 0; i < words; i++)
        sum = (sum << 5 | sum >> 27) ^ *(volatile const uint32_t *)(from + (size / words * i & ~3u));
    return sum;
}

static volatile uint32_t *manager(void) { return *(volatile uint32_t * volatile *)RING_OBJECT; }
static uint32_t table(void) { return *(volatile const uint32_t *)RING_SELECT; }

static void log_table(const char *when)
{
    const volatile uint32_t *o = manager();
    say("%s: table %d map %d entry %08X %08X %d x %d, writing %d reading %d, frame address %08X", when, (int)table(), (int)o[0],
        o[0x16C / 4], o[0x170 / 4], (int)o[0x178 / 4], (int)o[0x174 / 4], ring_writing(o), ring_reading(o), *(volatile const uint32_t *)0xA370C);
}

/* Canon's own GUI state: 0 = no video is being recorded (setter 0xE051A548, getter 0xE051A542). ML's RECORDING is always 0 on this camera. */
static int canon_records(void) { return *(volatile const int *)0x7C40; }

/* 1 while live view is on in this mode. Not lvmem_mvraw(): the two addresses it compares differ for part of a frame while buffers rotate. */
static int still(const lvmode_t *mode, lvmem_t *m)
{
    read_memory(m);
    return lv && lvmem_running(m) && lvmem_same_size(m, mode);
}

/* NULL if live view is as expected and the 14-bit buffer isn't switched on. */
static const char *not_now(const lvmode_t *mode)
{
    static lvmem_t m;
    read_memory(&m);
    if (!lv || lvmem_mode(&m) != mode || lvmem_mvraw(&m, mode) != RING_BASE || lvmem_buffer(&m) != AREA_BASE) return "live view isn't as expected";
    const char *no = lvmem_switch_on(&m); /* is the 14-bit RAW switch off? */
    return no ? no : ring_refused(manager(), table());
}

/* NULL while the ring is on, or Canon's one buffer in use as always for 4K, and live view goes on in this mode. m: room to work in, each task its own. */
static const char *disturbed(const volatile uint32_t *o, const lvmode_t *mode, lvmem_t *m)
{
    if (manager() != o || (is_four() ? ring_refused(o, table()) != NULL : !ring_ours(o, table()))) return "Canon changed the table";
    if (canon_records()) return "Canon records a video";
    return still(mode, m) ? NULL : "live view changed";
}

/* Canon's size back once buffer 0 is the only one in use. Returns the milliseconds it took, or -1. */
static int set_back(void)
{
    for (int t = 100; t < 5000; t += 50) {
        msleep(t == 100 ? 100 : 50); /* first: longer than two frames, see ring_restore() */
        ring_stop(manager());
        if (ring_restore(manager())) return t;
    }
    return -1;
}

/* 1 if everything is as it was before the ring, and live view runs. */
static int back_to_normal(const lvmode_t *mode, int back)
{
    if (back < 0) { say("NOT SET BACK: turn the camera off"); return 0; }
    msleep(200);
    log_table("after");
    int frame = *(volatile const int *)0xD1D8;
    msleep(1000);
    frame = *(volatile const int *)0xD1D8 - frame;
    const char *no = not_now(mode);
    say("set back after %d ms, live view frames in a second: %d%s%s", back, frame, no ? ", NOT AS BEFORE, turn the camera off: " : "", no ? no : "");
    return !no && frame > rate->fps * 4 / 5 && frame < rate->fps * 7 / 5;
}

/* The line on the screen. A task of its own draws it, because Canon's display may keep it waiting; the others only say what it shows. */
static volatile enum { SHOW_NOTHING, SHOW_READY, SHOW_REC, SHOW_TEXT } show;
static const char * volatile show_text;
static volatile int hidden;                 /* a menu or something else of Canon's is on the screen */
static volatile int frames_seen, frames_lost;
static volatile enum { OFFER_CLIP, OFFER_ICONS } offer; /* what M.Fn does: INFO chooses */
static volatile int icons_hide;             /* chosen with INFO and M.Fn: no icons of Canon's during a clip */
static volatile int icons_off;              /* a clip is on and they should be hidden */

typedef int (*layer_fn)(void *, int, int);
static const layer_fn layer_visible = (layer_fn)0xE011B857, layer_color = (layer_fn)0xE011B979;
static int (*const layer_source)(void *, int, const struct MARV *) = (void *)0xE011B88F;
static int (*const layer_alpha)(void *, int, const struct MARV *, int) = (void *)0xE011B9CF;
static int (*const layer_place)(void *, int, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) = (void *)0xE011B8FF;
enum { LAYER = 2 };

static int screen_rom_ok(const uint8_t *rom)
{
    static const struct { uint32_t from, to, sum; } part[] = {
        {0x11B856, 0x11B872, 0xB1F24B47}, {0x11B88E, 0x11B99C, 0x3204F881}, {0x11B9CE, 0x11BA24, 0x8A85D353}, {0x11BCB4, 0x11BCC8, 0x2E08D274},
        {0x51A542, 0x51A55E, 0x5E509015}, {0x51A8EC, 0x51A8F0, 0xA4D09DD8} /* canon_records() */};
    for (int p = 0; p < COUNT(part); p++) {
        uint32_t sum = 2166136261u;
        for (uint32_t i = part[p].from; i < part[p].to; i++) sum = (sum ^ rom[i]) * 16777619u;
        if (sum != part[p].sum) return 0;
    }
    return 1;
}

/* Tried on this camera since 2026-12-20: our own layer over Canon's, which stays as it is. */
static void layer_show(const struct MARV *marv, int on)
{
    void *context = (void *)XIMR_CONTEXT;
    take_semaphore(winsys_sem, 0);
    uint16_t x = *(const volatile uint16_t *)(XIMR_CONTEXT + 0xD0), y = *(const volatile uint16_t *)(XIMR_CONTEXT + 0xD2);
    if (x > 2048) x = 0;
    if (y > 2048) y = 0;
    int bad = layer_source(context, LAYER, marv) | layer_color(context, LAYER, 0) | layer_alpha(context, LAYER, marv, 1) |
              layer_place(context, LAYER, 0, 0, LABEL_W, LABEL_H, x, y);
    layer_visible(context, LAYER, on && !bad);
    XimrExe(context);
    give_semaphore(winsys_sem);
}

/* Canon's own layer, 0, during a clip. Canon switches it on again when it draws, hence once a second. Only screen_task calls this. */
static void icons_follow(void)
{
    static int off, again;
    int want = icons_off && lv && !gui_menu_shown() && DISPLAY_IS_ON;
    if (want == off && (!off || ++again < 10)) return;
    again = 0;
    take_semaphore(winsys_sem, 0);
    layer_visible((void *)XIMR_CONTEXT, 0, !want);
    XimrExe((void *)XIMR_CONTEXT);
    give_semaphore(winsys_sem);
    off = want;
}

static void screen_task(void *unused)
{
    static struct MARV marv;
    enum { BYTES = LABEL_W * LABEL_H * 4 };
    static part_t part, part_was;           /* what a clip has of the picture; all 0: nothing drawn */
    char text[LABEL_MOST + 1], was[LABEL_MOST + 1] = "";
    int drawn = 0, again = 0, stay = 0;
    uint32_t raw = (uint32_t)malloc(BYTES + 256), at = (raw + 255) & ~255u;
    if (!raw) return;
    dcache_clean(at, BYTES);
    dcache_clean_multicore(at, BYTES);
    volatile uint32_t *layer = (volatile uint32_t *)UNCACHEABLE(at);
    for (int i = 0; i < LABEL_W * LABEL_H; i++) layer[i] = 0;
    marv.signature = 0x5652414D;
    marv.bitmap_data = (uint8_t *)layer;
    marv.flags = 0x5040100; /* RGBA */
    marv.width = LABEL_W;
    marv.height = LABEL_H;
    for (;; msleep(100)) {
        icons_follow();
        int what = hidden ? SHOW_NOTHING : show;
        const char *from = show_text;
        text[0] = 0;
        if (what == SHOW_READY && offer == OFFER_ICONS) snprintf(text, sizeof(text), "%s ICONS IN CLIPS - M.FN", icons_hide ? "SHOW" : "HIDE");
        else if (what == SHOW_READY && rate) snprintf(text, sizeof(text), "%s %dBIT %s - M.FN", rate->name, fmt.bits, fmt.name);
        if (what == SHOW_REC) label_recording(text, frames_seen, rate->fps, frames_lost);
        if (what == SHOW_TEXT && from) snprintf(text, sizeof(text), "%s", from);
        /* The recorded part: from the offer to the end of the clip, everything else darker. White edge: ready, red and wide: recording. */
        const format_t now = fmt;
        int cropped = now.w && (source->w > now.w || source->lines > now.h + 16), rec = what == SHOW_REC;
        if (what != SHOW_TEXT) stay = rec || (what == SHOW_READY && offer == OFFER_CLIP);
        memset(&part, 0, sizeof(part));
        if (rec || (cropped && stay && what != SHOW_NOTHING)) {
            part = part_of(source->w, source->lines, now.x, now.y, now.w, now.h);
            part.edge = rec ? 0xFFFF2020 : 0xFFFFFFFF;
            part.wide = rec ? 4 : 1;
        }
        if (!DISPLAY_IS_ON) continue;
        int moved = memcmp(&part, &part_was, sizeof(part)) != 0;
        if (streq(text, was) && !moved) { /* every 5 seconds once more, should Canon have switched the layer off */
            if (text[0] && ++again >= 50) { again = 0; layer_show(&marv, 1); }
            continue;
        }
        again = 0;
        if (moved) part_draw(layer, part.wide ? &part : NULL);
        part_was = part;
        label_draw(layer, text, what == SHOW_REC && frames_lost ? 0xFFFFC020 : 0xFFFFFFFF, what == SHOW_REC, part.wide ? &part : NULL);
        if (text[0] || drawn) layer_show(&marv, text[0] != 0);
        drawn = text[0] != 0;
        snprintf(was, sizeof(was), "%s", text);
    }
}

/* M.Fn starts and stops, INFO chooses the format while a clip could start. From the start until the clip is on the card the buttons that would leave live
 * view do nothing; the shutter button and the dial still work, and Canon gets every release. busy: set here with the press that starts, cleared by rawlab_task. */
static volatile int ready, busy, start_wanted, stop_wanted, next_wanted;
static volatile struct { int ms; short code, arg; } keys[48];
static volatile int keys_seen;

static unsigned int rawlab_key(unsigned int ctx)
{
    static int last;
    const struct event *event = (const struct event *)ctx;
    if (!event) return 1;
    if (keys_seen < COUNT(keys)) {
        keys[keys_seen].ms = get_ms_clock();
        keys[keys_seen].arg = event->arg;
        keys[keys_seen++].code = event->param;
    }
    if (event->param == BGMT_TRASH && (busy || ready)) { /* M.Fn */
        int now = get_ms_clock();
        if (now - last < 500) return 0;
        last = now;
        if (busy) stop_wanted = 1;
        else { stop_wanted = 0; busy = 1; start_wanted = 1; }
        return 0;
    }
    if (event->param == BGMT_INFO && ready && !busy) { next_wanted = 1; return 0; }
    if (!busy) return 1;
    switch (event->param) {
        case BGMT_PRESS_SET: case BGMT_MENU: case BGMT_INFO: case BGMT_PLAY:
        case BGMT_PRESS_LEFT: case BGMT_PRESS_RIGHT: case BGMT_PRESS_UP: case BGMT_PRESS_DOWN:
            return 0;
    }
    return 1;
}

static void log_keys(void)
{
    static int logged;
    if (logged >= keys_seen) return;
    char line[200];
    int n = 0;
    for (; logged < keys_seen && n < 160; logged++) n += snprintf(line + n, sizeof(line) - n, " %d:%02X/%d", keys[logged].ms, keys[logged].code, keys[logged].arg);
    say("keys%s", line);
}

/* The driver's functions. All of them are in what craw_rom_ok() checks. */
static void (*const enc_init)(int slot, const craw_setup_t *) = (void *)0xE02AACD1;
static void (*const enc_set)(int slot, const craw_place_t *) = (void *)0xE02AAE51;
static void (*const enc_start)(int slot, const void *pieces, void *user) = (void *)0xE02AB107;
static void (*const enc_result)(void) = (void *)0xE02AB517; /* calls on_result() if the encoder has finished */

static void *finished;                      /* given by the encoder's interrupt */
static volatile const uint8_t *signals;     /* our slot's byte 629: the interrupt's bits until enc_result() takes them: 2 finished, 0x80 error */
static volatile int answers;                /* how often the interrupt came */
static uint32_t interrupts;                 /* the bits of the last picture */
static uint64_t encoder_began;              /* when Canon's start function came back */
static volatile struct { int calls, slot, planes; uint32_t status, size[CRAW_PLANES], word[8]; } result;

/* Runs as an interrupt: nothing but this. It gets no arguments: r0 is its own address (0xE02AB50A). */
static void on_interrupt(void)
{
    answers++;
    give_semaphore(finished);
}

/* Called by enc_result(), in our own task. */
static void on_result(int slot, int tile, int tiles, const uint32_t *r, const uint32_t *status, void *user)
{
    result.slot = slot;
    result.planes = r[0];
    result.status = status[0];
    for (int i = 0; i < CRAW_PLANES; i++) result.size[i] = ((const uint32_t *)r[2])[i];
    for (int i = 0; i < 8; i++) result.word[i] = status[i];
    result.calls++;
}

/* Bit 0x80: the encoder has power. Canon's own test before it switches it on (0xE05AE384). */
static uint32_t power(void) { return *(volatile const uint32_t *)0xD7302018; }

/* Registers that Canon's driver reads itself; only while the encoder has power. */
static void log_hardware(void)
{
    const volatile uint32_t *off = (const volatile uint32_t *)0xD7302194;
    say("power %08X, off switches %d %d %d %d %d %d", power(), off[0], off[1], off[2], off[3], off[4], off[5]);
    if (power() & 0x80)
        say("encoder registers %08X %08X %08X %08X", *(volatile const uint32_t *)0xD0601000, *(volatile const uint32_t *)0xD0601008,
            *(volatile const uint32_t *)0xD060101C, *(volatile const uint32_t *)0xD0601024);
}

static const uint32_t *driver(void) { return *(const uint32_t * volatile *)CRAW_GLOBAL; }

/* NULL if the encoder may be used right now. After that nobody else's use can be excluded, only not expected: nobody takes a photo. */
static const char *encoder_busy(void)
{
    const uint32_t *d = driver();
    uint32_t service = *(volatile const uint32_t *)CRAW_SERVICE, own[12], flags[CRAW_SLOTS];
    if ((uint32_t)d < 0x1000 || (uint32_t)d >= 0x40000000 || (uint32_t)d & 3) return "the driver has no memory";
    if (service < 0x1000 || service >= 0x40000000 || service & 3) return "the photo service isn't there";
    if (!*(volatile const uint32_t *)CRAW_SETUP_DONE) return "the encoder's semaphore isn't there";
    if (!(power() & 0x80)) return "the encoder has no power";
    for (int i = 0; i < 12; i++) own[i] = d[i];
    for (int i = 0; i < CRAW_SLOTS; i++) flags[i] = *(volatile const uint32_t *)(service + 264 + 4 * i);
    return craw_refused(own, flags);
}

/* One picture. NULL if it is there, else what went wrong; *hang: the encoder may still be running. */
static const char *compress(const craw_place_t *place, const craw_piece_t *piece, const uint32_t *room, int *us, int *hang)
{
    static struct { uint32_t count; const craw_piece_t *piece; } pieces;
    pieces.count = 2 * CRAW_PLANES;
    pieces.piece = piece;
    interrupts = 0;
    answers = 0;
    result.calls = 0;
    *hang = 1;
    uint64_t start = get_us_clock();
    enc_set(CRAW_SLOT, place);
    enc_start(CRAW_SLOT, &pieces, NULL);
    encoder_began = get_us_clock();
    /* As Canon does after its own start: otherwise the next photo would find the semaphore given already. */
    int taken_over = !(take_semaphore(*(void * volatile *)CRAW_SETUP_DONE, 100) & 1);
    while (!(*signals & 2))
        if (take_semaphore(finished, 500) & 1) { interrupts = *signals; if (interrupts & 2) break; return "NO ANSWER from the encoder: turn the camera off"; }
    interrupts = *signals;
    *us = (int)(get_us_clock() - start);
    *hang = 0;
    enc_result();
    if (result.calls != 1 || result.slot != CRAW_SLOT) return "no result";
    if (!taken_over) return "the encoder didn't say that it took the settings over";
    if (interrupts & 0x80) return "the encoder reports an error interrupt";
    uint32_t size[CRAW_PLANES];
    for (int i = 0; i < CRAW_PLANES; i++) size[i] = result.size[i];
    return craw_result_wrong(result.status, result.planes, size, room);
}

/* Sound. Canon's functions, as its movie recorder calls them (0xE02EE982 to 0xE02EE9A6, 0xE02F0D6A, 0xE02F14DE). All are in what sound_rom_ok()
 * checks. An odd result is an error. The volume and the filters stay as they are set in the menu. */
static int (*const mic_on)(int, int, int sync, int format) = (void *)0xE04FA035;
static int (*const mic_param)(const sound_param_t *) = (void *)0xE04FA8FD;
static int (*const mic_start)(int) = (void *)0xE04FA0D3;
static int (*const mic_input)(void) = (void *)0xE04FA2FD;
static int (*const mic_stop)(int) = (void *)0xE04FA279;
static int (*const mic_off)(int) = (void *)0xE04FA2B5;

typedef char queue_fits[OUT_BASE - AREA_BASE + QUEUE_SIZE <= AREA_SIZE ? 1 : -1];
static sound_t sound;
static volatile int sound_open;             /* Canon's tasks may fill the slots */
static volatile int sound_started, sound_stopped, sound_errors, sound_odd;
static int sound_ok;                        /* 0: the clips go without */
static uint32_t sound_users;                /* the bits of who uses the microphone, before we do */
static volatile int sound_copy_us, sound_queue_us, sound_old; /* the longest time in Canon's task and copy in ours; pieces that waited too long */
static volatile uint32_t sound_first[6];    /* the first piece: words 0 and 1, where it lies */

static uint32_t mic_users(void)
{
    const uint32_t *o = *(const uint32_t * volatile *)SOUND_CONTROL;
    return (uint32_t)o < 0x1000 || (uint32_t)o >= 0x40000000 || (uint32_t)o & 3 ? 0 : *(volatile const uint32_t *)(o + 0xB8 / 4);
}

/* 1 at rest, 2 and 3 while playing, 4 ready to record, 5 recording; -1 unknown. */
static int mic_state(void)
{
    const uint32_t *o = *(const uint32_t * volatile *)SOUND_CONTROL;
    if ((uint32_t)o < 0x1000 || (uint32_t)o >= 0x40000000 || (uint32_t)o & 3) return -1;
    if (o[1] < 0x1000 || o[1] >= 0x40000000 || o[1] & 3) return -1;
    return ((int (*)(uint32_t))0xE055938F)(o[1]);
}

/* Sound recording in Canon's menu: 2 = off (0xE02C0B72); -1 unknown. */
static int mic_menu(void)
{
    const uint32_t *o = *(const uint32_t * volatile *)SOUND_CONTROL;
    return (uint32_t)o < 0x1000 || (uint32_t)o >= 0x40000000 || (uint32_t)o & 3 ? -1 : *(volatile const int *)(o + 0x9C / 4);
}

/* These five are called by Canon's tasks. */
static void on_sound_start(void *ctx, uint32_t error)
{
    if (error & 1) { sound_errors++; return; }
    mic_input();
    sound_started = 1;
}

/* Only where the piece lies: copying it here took up to 11 ms, before our task got on. Canon's buffer keeps it for some seconds. */
static void on_sound(void *ctx, const volatile uint32_t *event)
{
    uint64_t now = get_us_clock();
    uint32_t from[2], size[2];
    if (!event || !sound_open) return;
    if (!sound.number) {
        sound_first[0] = event[0];
        sound_first[1] = event[1];
        for (int i = 0; i < 4; i++) sound_first[2 + i] = event[0xD4 / 4 + i];
    }
    uint32_t n = sound_parts(event, from, size);
    if (!n) { sound_odd++; return; }
    sound_put(&sound, n, from, size, now);
    int took = (int)(get_us_clock() - now);
    if (took > sound_copy_us) sound_copy_us = took;
}

static void on_sound_stop(void *ctx, const volatile uint32_t *event)
{
    if (event && event[1]) on_sound(ctx, event); /* the rest, as in Canon's own (0xE02EE636) */
    sound_stopped = 1;
}

static void on_sound_error(void *ctx, uint32_t code) { sound_errors++; }
static void on_sound_pause(void *ctx, const volatile uint32_t *event) { }

/* NULL if sound is being recorded, else why not; then nothing of it is left on. */
static const char *sound_start(void)
{
    static sound_param_t param;
    const uint32_t *area = *(const uint32_t * volatile *)SOUND_AREA;
    if ((uint32_t)area < 0x1000 || (uint32_t)area >= 0x40000000 || (uint32_t)area & 3) return "Canon's sound buffer isn't there";
    uint32_t at = area[0], bytes = 0x241380; /* one block for all of its parts (0xE02EA830); the samples go to the part at word 4 */
    int state = mic_state(), menu = mic_menu();
    sound_users = mic_users();
    say("sound: state %d, users %02X, menu %d, Canon's memory %08X, samples at %08X, %d bytes", state, sound_users, menu, at, area[4], area[5]);
    if (!at || !area[4] || area[5] < SOUND_BUFFER) return "Canon's sound buffer isn't there or too small";
    if (overlap(at, bytes, RING_BASE, RING_SIZE) || overlap(at, bytes, AREA_BASE, AREA_SIZE)) return "Canon's sound buffer is in our memory";
    if (menu == 2) return "sound is switched off in Canon's menu";
    const char *no = sound_refused(state, sound_users);
    if (no) return no;
    memset(&sound, 0, sizeof(sound));
    sound_started = sound_stopped = sound_errors = sound_odd = sound_copy_us = sound_queue_us = sound_old = 0;
    sound_param(&param, rate->sound, (uint32_t)on_sound_start, (uint32_t)on_sound, (uint32_t)on_sound_stop, (uint32_t)on_sound_error, (uint32_t)on_sound_pause);
    if (mic_on(1, 0, param.w[6], param.w[3]) & 1) no = "Canon's sound doesn't go on";
    else if (mic_param(&param) & 1) no = "Canon doesn't take the sound settings";
    else {
        sound_open = 1;
        mic_start(2); /* always says 0, and does nothing in the wrong state; so the state tells */
        if (mic_state() == 5) return NULL;
        sound_open = 0;
        no = "Canon's sound doesn't start";
    }
    mic_off(4);
    say("sound: after the failure state %d, users %02X", mic_state(), mic_users());
    sound_ok = 0; /* not tried again */
    return no;
}

static void sound_last(uint64_t start);

/* Ends it as the movie recorder does: stop, wait for the last piece, off. 0: Canon didn't answer, or its sound isn't as before.
 * The pieces that still wait are copied before Canon's sound goes off: they are in its memory. */
static int sound_stop(uint64_t start)
{
    int t = 0;
    mic_stop(3); /* it and mic_off always say 0 */
    while (!sound_stopped && t < 3000) { msleep(10); t += 10; }
    sound_open = 0;
    if (!sound_stopped) { say("NO ANSWER from Canon's sound, started %d, state %d", sound_started, mic_state()); return 0; }
    sound_last(start);
    mic_off(4);
    msleep(50);
    int state = mic_state(), users = mic_users();
    say("sound: %d pieces, %d bytes, %d lost, %d odd, %d errors, started %d, stopped after %d ms. State %d, users %02X", sound.number, sound.bytes, sound.lost, sound_odd,
        sound_errors, sound_started, t, state, users);
    say("sound: the first piece: %d parts, %d bytes at %08X %d, %08X %d", sound_first[0], sound_first[1], sound_first[2], sound_first[3], sound_first[4], sound_first[5]);
    say("sound: at most %d us in Canon's task, a copy in ours %d us, %d waited too long", sound_copy_us, sound_queue_us, sound_old);
    return state == 4 && users == (int)sound_users;
}

/* The way to the card. Its own task, so that the encoder's never waits for a write; that one runs first when both want to. */
enum { CLIP_SECONDS = 120, FOUR_SECONDS = 60 /* until 4K has shown that it lasts */, WRITE_LEAST = 4 << 20, WRITE_MOST = 6 << 20, FILE_MOST = 1900 * 1000 * 1000 };
static queue_t queue;
static volatile int writer_on, no_more; /* no_more: write what is left, then end */
static FILE *file[5];
static int files;
static const char * volatile writer_why; /* why it stopped before the end, or NULL */
static struct { int ms; short kb, took; } written[2000];
static volatile int writes;

static volatile int writing_since, writing_kb; /* 0: the card is idle */

static void writer_task(void *unused)
{
    int which = 0;
    uint32_t in_file = 0, at = 0;
    writer_on = 1;
    for (;;) {
        int last = no_more; /* before looking at the queue: nothing is added after it was set */
        uint32_t n = queue_next(&queue, &at, WRITE_LEAST, WRITE_MOST, last);
        if (!n) {
            if (last) break;
            msleep(5);
            continue;
        }
        if (in_file + n > FILE_MOST) { which++; in_file = 0; }
        if (which >= files) { writer_why = "the files are full"; break; }
        int start = get_ms_clock();
        writing_kb = n >> 10;
        writing_since = start;
        if (FIO_WriteFile(file[which], (const void *)(OUT_BASE + at), n) != (int)n) { writer_why = "the card refused"; break; }
        if (writes < COUNT(written)) {
            written[writes].ms = start;
            written[writes].kb = n >> 10;
            written[writes++].took = get_ms_clock() - start;
        }
        writing_since = 0;
        in_file += n;
        queue_done(&queue, n);
    }
    writer_on = 0;
}

static char name[5][16];

static void close_files(int keep)
{
    for (int i = 0; i < files; i++) {
        if (file[i]) FIO_CloseFile(file[i]);
        uint32_t size = 0;
        if (!keep || (FIO_GetFileSize(name[i], &size) == 0 && !size)) FIO_RemoveFile(name[i]);
    }
}

/* The next free number, all files open. 0: that didn't work. */
static int open_files(void)
{
    static int number = 1;
    for (;; number++) {
        if (number > 999) return 0;
        int there = 0;
        for (int i = 0; i < COUNT(file); i++) {
            snprintf(name[i], sizeof(name[i]), "RAW%03dA.MMR", number);
            name[i][6] += i; /* Canon's printf writes the letter over and over with %c */
            there |= is_file(name[i]);
        }
        if (!there) break;
    }
    int all = 1;
    files = COUNT(file);
    for (int i = 0; i < files; i++) {
        file[i] = FIO_CreateFile(name[i]);
        all &= file[i] != NULL;
    }
    if (!all) close_files(0);
    return all ? number : 0;
}

/* How many buffers Canon has taken since the start, in 4K how many frames it has begun; NULL while all is well. */
static int taken, counter;
static uint64_t looked, since;              /* the last look, and the last one before the counter moved: the frame began after that */
static const char *look(const volatile uint32_t *o, const lvmode_t *mode)
{
    static lvmem_t m;
    const char *why = writer_why ? writer_why : disturbed(o, mode, &m);
    uint64_t at = get_us_clock(); /* before the counter: if something comes in between, `since` is too early, never too late */
    int now = *(volatile const int *)0xD1D8;
    if (now != counter) since = looked;
    looked = at;
    taken = is_four() ? taken + now - counter : ring_taken(taken + now - counter, ring_writing(o));
    counter = now;
    return why;
}

/* Canon's sleep knows only steps of 10 ms: too coarse for the time between two frames of 4K, 8 ms and less. Its other timer counts microseconds and calls back
 * once, from an interrupt; an even answer is the timer's number, 0x15 = called back already, others are errors. A call that comes late only ends the next nap early. */
static void *nap_over;
static int timer_ok;
static volatile int naps_failed, naps_long; /* no timer; no call within 100 ms */
static void nap_ends(int now, void *unused) { give_semaphore(nap_over); }
static void nap(int us)
{
    int no = timer_ok && nap_over && !((uint32_t)nap_over & 1) ? SetHPTimerAfterNow(us, nap_ends, nap_ends, NULL) : 1;
    if ((no & 1) && no != 0x15) { naps_failed++; msleep(10); return; }
    if (take_semaphore(nap_over, 100) & 1) naps_long++;
}

/* 4K has one buffer. Canon writes the frame from top to bottom in about 30 ms and begins the next one 40 ms after it. The word a few lines below our part shows that our part
 * is written. A mark that comes too late, after Canon has passed that line, stays until the next frame begins, and the frame is left out. NULL: the frame can be compressed until the next one begins,
 * else how it was lost, or *why says what ends the clip. */
enum { FOUR_BELOW = 8, FOUR_START_US = 1500 };
static volatile uint32_t *four_mark(void) { return (volatile uint32_t *)(RING_BASE + (((fmt.y + fmt.h + FOUR_BELOW) * format_pitch(source, fmt.bits) + 3) & ~3u)); }
static const char *four_wait(const volatile uint32_t *o, const lvmode_t *mode, int f, const char **why)
{
    volatile uint32_t *mark = four_mark();
    int asked = get_ms_clock();
    while (!(*why = look(o, mode)) && taken < f) {
        if (get_ms_clock() - asked > 500) { *why = "no new frames"; break; }
        nap(1000);
    }
    if (*why) return "";
    if (taken > f) return "over before we looked";
    *mark = MARK;
    while (!(*why = look(o, mode)) && taken == f && *mark == MARK) {
        if (get_ms_clock() - asked > 1000) { *why = "the frame doesn't end"; break; }
        nap(1000);
    }
    return *why ? "" : taken != f ? "over before we saw its end" : NULL;
}

/* The frame isn't there any more, or in 4K: too late to begin with it. */
static int gone(int f) { return is_four() ? taken > f : frame_late(f, taken); }

/* NULL if our slot still looks as after its init, and the interrupt's bits are read from the right place. */
static const char *slot_wrong(void)
{
    const uint32_t *d = driver(), *slot = (const uint32_t *)(d[10] + CRAW_SLOT * CRAW_SLOT_SIZE);
    if (signals != (volatile const uint8_t *)slot + 629) return "the encoder's slot is somewhere else";
    return craw_slot_wrong(slot, d);
}

/* The waiting pieces of sound into the queue, by the same task that adds the frames. Those without room there wait for the next time. */
static void sound_to_queue(uint64_t start, const volatile uint32_t *o, const lvmode_t *mode)
{
    enum { STEP = 16384 };
    for (int slot; (slot = sound_waiting(&sound)) >= 0; sound_taken(&sound)) {
        uint32_t size = sound.slot[slot].size, total = sound_total(size);
        int at = queue_room(&queue, total + 512);
        if (at < 0) return;
        uint64_t now = get_us_clock();
        uint32_t to = OUT_BASE + at + SOUND_HEAD;
        sound_head((sound_head_t *)(OUT_BASE + at), &sound, slot, start);
        for (int p = 0; p < 2; p++)
            for (uint32_t i = 0, n; i < sound.slot[slot].part[p]; i += n, to += n) {
                n = sound.slot[slot].part[p] - i;
                if (n > STEP) n = STEP;
                memcpy((void *)to, UNCACHEABLE(sound.slot[slot].from[p] + i), n);
                if (o && is_four()) look(o, mode); /* so that we know when a frame began; the next look sees any trouble too */
            }
        if (get_us_clock() - sound.slot[slot].us > SOUND_KEPT_US) { sound_old++; continue; } /* Canon may have written over it: a gap in the numbers */
        queue_add(&queue, at, total);
        int took = (int)(get_us_clock() - now);
        if (took > sound_queue_us) sound_queue_us = took;
    }
}

/* What still waits, when Canon has given the last piece. */
static void sound_last(uint64_t start)
{
    for (int i = 0; i < 300 && writer_on && !no_more && sound_waiting(&sound) >= 0; i++) { sound_to_queue(start, NULL, NULL); if (sound_waiting(&sound) >= 0) msleep(10); }
}

/* Goes to the card with each frame, so that a crash leaves a trace. Only memory is read, no registers. */
static void frame_state(uint32_t s[12], int us)
{
    static const uint32_t from[] = {PREVIEW_BUSY, PREVIEW_ARMED, PREVIEW_QUEUED, PREVIEW_DEPTH, 0xD1D4 /* ticks per frame */,
        0xDF48, 0xDF4C, 0xDF20 /* shutter, aperture, ISO as set in Canon's menu: what 0xE053688A, 0xE05368A2 and 0xE0532AC6 return */};
    int since = writing_since;
    for (int i = 0; i < COUNT(from); i++) s[i] = *(volatile const uint32_t *)from[i];
    s[8] = us;                /* the encoder's time */
    s[9] = queue_used(&queue);
    s[10] = since ? get_ms_clock() - since + 1 : 0; /* the card has been writing for this long */
    s[11] = writing_kb;       /* this much, or the piece before */
}

/* In 4K with 10 bits every second line begins between two words. */
static uint32_t read_pair(uint32_t at) { return *(volatile const uint16_t *)at | (uint32_t)*(volatile const uint16_t *)(at + 2) << 16; }

/* The frames that a clip in 4K left out: which, why, how long after its start we got there, and how long Canon's start of the encoder took. */
static struct { int f, us, next, start_us; const char *why; } left_out[40]; /* next: the time counts from the start of this many frames later */
static int left_outs;
static void leave_out(int f, const char *why, int start_us)
{
    if (left_outs < COUNT(left_out)) {
        left_out[left_outs].f = f;
        left_out[left_outs].us = (int)(get_us_clock() - since);
        left_out[left_outs].next = taken - f;
        left_out[left_outs].start_us = start_us;
        left_out[left_outs].why = why;
    }
    left_outs++;
}

/* A clip, until M.Fn, `frames` frames or a problem. 1: it was ended on purpose, 0: by a problem; what is there is good in both cases.
 * -1: the encoder failed, or it or the card may still be busy, -2: Canon's table isn't back: in both cases nothing more until the camera is switched off. */
static int record(const lvmode_t *mode, int frames)
{
    static craw_place_t place;
    static craw_piece_t piece[2 * CRAW_PLANES];
    static char done[LABEL_MOST + 1];
    int stored = 0, late = 0, full = 0, waited = 0, again = 0, hang = 0, broken = 0, slowest = 0, total_us = 0, us = 0, f;
    uint32_t last[CRAW_PLANES], room[CRAW_PLANES], most_used = 0, kbytes = 0, biggest = 0;
    const uint32_t above = format_start(source, &fmt), plane = fmt.w * fmt.h / 4 * fmt.bits / 8; /* a plane uncompressed */
    const uint32_t most_room = is_four() ? (plane + (plane >> 4)) & ~63u : 1200000, first_room = is_four() ? plane * 5 / 8 : 900000;
    const char *torn = NULL;
    const int frame_us = (int)(rate->den * 1000000u / rate->num);
    int start_us = 0, longest_start = 0;
    left_outs = 0;
    for (int i = 0; i < CRAW_PLANES; i++) last[i] = first_room;
    volatile uint32_t *o = manager();
    const uint32_t *slot = (const uint32_t *)(driver()[10] + CRAW_SLOT * CRAW_SLOT_SIZE);
    const uint32_t *exact = *(const uint32_t * const *)(slot[4] + 8); /* 20 bytes per plane, always the same place with one tile */

    if ((uint32_t)exact < 0x1000 || (uint32_t)exact >= 0x40000000 || (uint32_t)exact & 3) { say("no place for the exact sizes"); show_text = "NOT STARTED"; return 0; }
    int number = open_files();
    if (!number) { say("can't create the files"); show_text = "CANNOT CREATE THE FILES"; return 0; }
    say("clip %d: %s frames per second, %d bits, %d x %d from %d, %d, at most %d frames, no more log lines until the end", number, rate->name, fmt.bits, fmt.w, fmt.h, fmt.x, fmt.y, frames);
    msleep(200); /* the card is idle again */
    queue.head = queue.tail = queue.wrap = 0;
    writer_why = NULL;
    writes = 0;
    writer_on = no_more = 0;
    writing_since = 0;
    task_create("rawwrite", 0x1f, 0x2000, writer_task, 0);
    for (int i = 0; i < 50 && !writer_on; i++) msleep(10);
    if (!writer_on) { say("the writer didn't start"); return -1; }
    const char *mute = sound_ok ? canon_records() ? "Canon records a video" : sound_start() : "the ROM or an earlier clip";
    if (mute) say("NO SOUND: %s", mute);
    const char *why = canon_records() ? "Canon records a video" : not_now(mode);
    if (!why) why = encoder_busy();
    if (!why) why = slot_wrong();
    if (why) {
        no_more = 1;
        for (int i = 0; i < 50 && writer_on; i++) msleep(10);
        if (writer_on) { say("the writer doesn't stop"); return -1; }
        close_files(0);
        say("not started: %s", why);
        if (!mute && !sound_stop(get_us_clock())) return -1;
        show_text = "NOT STARTED";
        return 0;
    }

    counter = *(volatile const int *)0xD1D8;
    taken = 0;
    looked = since = get_us_clock();
    naps_failed = naps_long = 0;
    int latest = 0;
    frames_seen = frames_lost = 0;
    uint64_t start = get_us_clock();
    int start_ms = get_ms_clock();
    if (!is_four()) ring_on(o);
    show = SHOW_REC;
    for (f = 1; f <= frames && !stop_wanted; f++) { /* frame 0 was on its way already */
        frames_seen = f;
        frames_lost = late + full;
        if (!mute) sound_to_queue(start, o, mode);
        if (is_four()) {
            const char *no = four_wait(o, mode, f, &why);
            if (why) break;
            if (no) { late++; leave_out(f, no, 0); continue; }
        } else {
            for (int asked = get_ms_clock(); !(why = look(o, mode)) && !frame_ready(f, taken); msleep(5))
                if (get_ms_clock() - asked > 500) { why = "no new frames"; break; }
            if (why) break;
            if (taken == f + 1) msleep(10); /* the last lines are written up to 5 ms after the next buffer is taken */
        }
        const uint32_t from = (is_four() ? RING_BASE : frame_address(f)) + above;
        int at = -1, repeated = 0, asked = 0;
        uint32_t before[CRAW_PLANES];
        for (int i = 0; i < CRAW_PLANES; i++) before[i] = last[i];
        start_us = 0;
        for (;;) {
            /* Room in the queue: wait for it as long as the frame stays where it is, about 70 ms. */
            for (int first = 1;; first = 0) {
                if (!first) { if (is_four()) nap(1000); else msleep(5); }
                why = look(o, mode);
                if (why || gone(f)) break;
                plane_rooms(room, last, rate->fps <= 30 && queue_used(&queue) < QUEUE_SIZE / 2, most_room); /* 50 and more: every byte counts */
                at = queue_room(&queue, FRAME_HEAD + room[0] + room[1] + room[2] + room[3] + QUEUE_SLACK);
                if (at >= 0) break;
                asked = 1;
            }
            if (why || gone(f)) break;
            craw_pieces(piece, OUT_BASE + at + FRAME_HEAD, room);
            craw_place(&place, from);
            if (is_four()) /* now, while the frame is whole: Canon may write its top anew while the encoder is further down */
                for (int i = 0; i < FRAME_SAMPLES; i++) ((frame_head_t *)(OUT_BASE + at))->sample[i] = read_pair(from + format_sample(source, &fmt, i));
            uint64_t begun = get_us_clock();
            if (is_four()) {
                *four_mark() = MARK;
                if (*(volatile const int *)0xD1D8 != counter) { taken++; counter++; since = looked; torn = "the next one began just then"; break; } /* the next one begins right now */
            }
            why = compress(&place, piece, room, &us, &hang);
            /* Canon mustn't have reached the end of our part, and the encoder must have begun before Canon came to its top, 3 ms and more after the next frame's start: from there on
             * the encoder is ahead, it is several times faster. `since` is before the frame's real start, so this errs on the safe side. */
            start_us = (int)(encoder_began - begun);
            if (start_us > longest_start) longest_start = start_us;
            if (is_four() && (int)(encoder_began - since) > latest) latest = (int)(encoder_began - since);
            torn = !is_four() ? NULL : *four_mark() != MARK ? "written over" : (int)(encoder_began - since) > frame_us + FOUR_START_US ? "the encoder began too late" : NULL;
            broken = why && (hang || result.calls != 1 || result.status != 2); /* Canon gives up on anything but "didn't fit" */
            if (!why || broken || repeated) break;
            /* A plane didn't fit. Canon's photo code puts such a picture back into its queue with more room (0xE024C072 to 0xE024C0C0). */
            why = NULL;
            repeated = 1;
            again++;
            for (int i = 0; i < CRAW_PLANES; i++) last[i] = is_four() ? plane : 1000000;
        }
        if (why) break;
        waited += asked;
        if (at < 0 || gone(f) || torn) {
            if (asked) full++; else late++;
            if (is_four()) leave_out(f, torn ? torn : asked ? "no room" : "over before the encoder", start_us);
            torn = NULL;
            if (is_four() && repeated) for (int i = 0; i < CRAW_PLANES; i++) last[i] = before[i] + before[i] / 4; /* whole planes would hardly ever find room */
            continue;
        }
        total_us += us;
        if (us > slowest) slowest = us;
        frame_head_t *head = (frame_head_t *)(OUT_BASE + at);
        if (!is_four()) for (int i = 0; i < FRAME_SAMPLES; i++) head->sample[i] = read_pair(from + format_sample(source, &fmt, i));
        const int its_counter = counter;
        why = look(o, mode);
        if (why) break;
        if (is_four() ? *four_mark() != MARK : frame_late(f, taken)) { late++; if (is_four()) leave_out(f, "written over at the end", start_us); continue; } /* perhaps written over meanwhile: not added, so the next frame takes its place */
        for (int i = 0; i < CRAW_PLANES; i++) {
            last[i] = result.size[i];
            head->at[i] = piece[2 * i].start - (OUT_BASE + at);
            head->size[i] = exact[5 * i];
        }
        uint32_t total = (head->at[3] + last[3] + 511) & ~511u;
        head->magic = FRAME_MAGIC;
        head->total = total;
        head->frame = f;
        head->counter = is_four() ? its_counter : counter;
        head->w = fmt.w;
        head->h = fmt.h;
        head->bits = fmt.bits;
        head->rate = rate->num;
        head->per = rate->den;
        head->y = fmt.y;
        head->us = (uint32_t)(get_us_clock() - start);
        frame_state(head->state, us);
        for (int i = 0; i < COUNT(head->zero); i++) head->zero[i] = 0;
        queue_add(&queue, at, total);
        stored++;
        kbytes += total >> 10;
        if (total > biggest) biggest = total;
        if (queue_used(&queue) > most_used) most_used = queue_used(&queue);
    }
    ring_stop(o);
    int back = is_four() ? 0 : set_back(), ms = get_ms_clock() - start_ms;
    show_text = "SAVING";
    show = SHOW_TEXT;
    int sound_back = 1;
    if (!mute) {
        sound_back = sound_stop(start);
        if (!sound.number || sound.lost || sound_old || sound_odd || sound_errors || sound_waiting(&sound) >= 0) mute = "not all of it", say("NOT ALL OF THE SOUND");
        if (!sound_back) sound_ok = 0;
    }
    no_more = 1;
    for (int i = 0; i < 1000 && writer_on; i++) msleep(10);
    if (writer_on) { say("NOT FINISHED: the card is still busy after 10 s. %s", why ? why : ""); return -1; }
    if (!why) why = writer_why;
    close_files(stored > 0);

    int slow = 0, sum = 0, lost = late + full;
    for (int i = 0; i < writes; i++) { sum += written[i].took; if (written[i].took > slow) slow = written[i].took; }
    if (is_four()) say("short waits: %d without a timer, %d too long; the encoder started at most %d us after the counter, its start took at most %d", naps_failed, naps_long, latest, longest_start);
    for (int i = 0; i < left_outs && i < COUNT(left_out); i++)
        say("left out %d: %s, %d us after the start of frame %d, the encoder's start took %d", left_out[i].f, left_out[i].why, left_out[i].us, left_out[i].f + left_out[i].next, left_out[i].start_us);
    say("RAW%03d: %d frames stored in %d ms: %s. Left out: %d too late, %d no room. %d waited for room, %d compressed again", number, stored, ms,
        why ? why : stop_wanted ? "stopped with M.Fn" : "full length", late, full, waited, again);
    say("a frame took %d us in the encoder, at most %d; %d KB on average, at most %d", stored ? total_us / stored : 0, slowest, stored ? kbytes / stored : 0, biggest >> 10);
    say("the queue held at most %d of %d KB. %d writes, %d KB, %d ms in all, at most %d", most_used >> 10, QUEUE_SIZE >> 10, writes, kbytes, sum, slow);
    if (why) {
        say("at frame %d: last encoder time %d us, interrupts %d with bits %08X, results %d, status %08X, sizes %d %d %d %d, room %d %d %d %d", f, us, answers, interrupts,
            result.calls, result.status, result.size[0], result.size[1], result.size[2], result.size[3], room[0], room[1], room[2], room[3]);
        log_hardware();
    }
    for (int i = 0; i < writes; i++)
        if (written[i].took > 110) say("slow write %d: %d KB in %d ms at %d", i, written[i].kb, written[i].took, written[i].ms);
    if (broken) { say("live view's table: %s", back < 0 ? "NOT SET BACK" : "set back"); return -1; }
    int normal = back_to_normal(mode, back); /* also not if live view was left during the clip */
    if (back < 0) return -2;
    if (!sound_back) { say("CANON'S SOUND IS NOT AS BEFORE"); return -1; }
    if (!normal && !why) why = "live view isn't as before";
    snprintf(done, sizeof(done), !stored ? "NOTHING RECORDED" : why ? "RAW%03d ENDED EARLY LOST %d" : mute ? "RAW%03d LOST %d - CHECK SOUND" : "RAW%03d SAVED LOST %d", number, lost);
    show_text = done;
    return !why;
}

/* The encoder's slot for the chosen format. Every init takes about 3 KB of the driver's memory for good, so there is one only when the format
 * is another, and Canon keeps a reserve. Not while the encoder works. */
static const char *set_slot(const lvmode_t *mode, int w, int h, int bits, int pitch)
{
    static craw_setup_t setup;
    static int is_w, is_h, is_bits, is_pitch;
    if (is_w == w && is_h == h && is_bits == bits && is_pitch == pitch) return slot_wrong();
    const char *no = not_now(mode);
    if (!no) no = encoder_busy();
    if (no) return no;
    if (!format_room(driver())) return "too many formats since power-on";
    say("the encoder's init, slot %d: %d bits, %d x %d, %d bytes per line", CRAW_SLOT, bits, w, h, pitch);
    craw_setup(&setup, w, h, bits, 0, pitch, (uint32_t)on_interrupt, (uint32_t)on_result);
    is_w = 0; /* until it is known to be good */
    enc_init(CRAW_SLOT, &setup);
    signals = (volatile const uint8_t *)(driver()[10] + CRAW_SLOT * CRAW_SLOT_SIZE + 629);
    no = slot_wrong();
    say("init: %s, driver's memory used up to %08X", no ? no : "as expected", driver()[5]);
    if (!no) { is_w = w; is_h = h; is_bits = bits; is_pitch = pitch; }
    return no;
}
static const char *set_format(const lvmode_t *mode) { return set_slot(mode, fmt.w, fmt.h, fmt.bits, format_pitch(source, fmt.bits)); }

/* The depth of Canon's 12-bit RAW. Its own functions, with its own settings but for the depth; both are in what depth_rom_ok() checks. */
static void (*const pack_set)(int port, const uint32_t *) = (void *)0xE054B99B;
static void (*const dma_size)(int port, const uint32_t *) = (void *)0xE054A9BB;
static int depth_ok;

static int marks(int beyond, int write)
{
    int kept = 0;
    for (int i = 0; i < MARKS; i++) {
        volatile uint32_t *at = (volatile uint32_t *)(RING_BASE + mark_at(source, i, beyond));
        if (write) *at = MARK;
        else kept += *at == MARK;
    }
    return kept;
}

/* What must be true while the depth is changed: live view runs in this mode, and port 2 is its. Canon uses that port for other things too (0xE0811052). */
static const char *not_ours(const lvmode_t *mode)
{
    static lvmem_t m;
    volatile const uint32_t *state = (volatile const uint32_t *)DEPTH_STATE;
    if (!still(mode, &m) || canon_records()) return "live view changed";
    return state[2] == 1 && state[12] == DEPTH_PORT ? NULL : "the picture comes another way";
}

/* Which depth arrives, from marks in memory: 10, 12, 0 = neither, -1 = live view changed. Only looks. */
static int depth_arriving(const lvmode_t *mode, int *inside, int *beyond)
{
    if (not_ours(mode)) return -1;
    marks(0, 1);
    marks(1, 1);
    msleep(150); /* at least two whole frames */
    if (not_ours(mode)) return -1;
    *inside = marks(0, 0);
    *beyond = marks(1, 0);
    return depth_seen(*inside, *beyond);
}

/* Waits until the last word of a frame, at this address, has just been written. *seen: Canon's microsecond timer then, *us: how long after the counter moved,
 * which it does right before the first line. */
static const char *wait_last_word(uint32_t word, uint32_t *seen, int *us)
{
    volatile const int *count = (volatile const int *)0xD1D8;
    volatile uint32_t *last = (volatile uint32_t *)word;
    for (int i = 0; i < 10; i++) {
        int was = *count;
        uint64_t start = get_us_clock(), before, at;
        while (*count == was) if (get_us_clock() - start > 100000) return "no new frames";
        before = start = get_us_clock();
        *last = MARK;
        for (;;) { /* the time first: if the mark is still there after it, the frame hadn't ended then */
            at = get_us_clock();
            if (*last != MARK) break;
            before = at;
            if (at - start > 60000) return "the last line doesn't come";
        }
        *seen = GET_DIGIC_TIMER();
        at = get_us_clock();
        if (at - before > 1000) continue; /* somebody else ran just then: it may have ended long ago */
        *us = (int)(at - start);
        while (get_us_clock() - at < 200);
        return NULL;
    }
    return "never undisturbed";
}

static void (*const unpack_set)(int port, const uint32_t *) = (void *)0xE054BA45;
static int preview_ok;

/* In 4K the next frame is started as soon as one is done, so no task ever sees the preview at rest. Canon's code calls a function when a frame is done, after it has
 * counted it, and that one only sends the message that starts the next (0xE0134776). For the change we are called first, and pass it on. */
enum { CANON_DONE = 0xE0134777 };
static struct { uint32_t pack[4], dma[15]; int port, from, to; volatile int wanted, calls; int armed, queued; } at_rest;

static int preview_rests(int port, int from)
{
    return !*(volatile const int *)PREVIEW_BUSY && !*(volatile const int *)PREVIEW_ABORT && *(volatile const uint32_t *)PREVIEW_DEPTH == (uint32_t)from
        && *(volatile const int *)PREVIEW_PORT == port;
}

static void preview_done(uint32_t a, uint32_t b)
{
    uint32_t old = cli();
    at_rest.calls++;
    if (at_rest.wanted && preview_rests(at_rest.port, at_rest.from)) {
        unpack_set(at_rest.port, at_rest.pack);
        dma_size(at_rest.port, at_rest.dma);
        *(volatile uint32_t *)PREVIEW_DEPTH = (uint32_t)at_rest.to;
        at_rest.armed = *(volatile const int *)PREVIEW_ARMED;
        at_rest.queued = *(volatile const int *)PREVIEW_QUEUED;
        at_rest.wanted = 0;
    }
    if (!at_rest.wanted && *(volatile uint32_t *)PREVIEW_DONE == (uint32_t)preview_done) *(volatile uint32_t *)PREVIEW_DONE = CANON_DONE;
    sei(old);
    ((void (*)(uint32_t, uint32_t))CANON_DONE)(a, b);
}

/* NULL: changed. Canon's function is back in its place in every case. */
static const char *set_at_rest(const lvmode_t *mode)
{
    volatile uint32_t *done = (volatile uint32_t *)PREVIEW_DONE;
    const char *no = not_ours(mode);
    if (no) return no;
    uint32_t old = cli(), was = *done;
    if (was == CANON_DONE) { at_rest.calls = 0; at_rest.armed = at_rest.queued = -1; at_rest.wanted = 1; *done = (uint32_t)preview_done; }
    sei(old);
    if (was != CANON_DONE) { say("preview: %08X is told", was); return "somebody else is told"; }
    for (int i = 0; i < 30 && at_rest.wanted; i++) msleep(10);
    old = cli();
    int late = at_rest.wanted;
    at_rest.wanted = 0;
    if (*done == (uint32_t)preview_done) *done = CANON_DONE;
    sei(old);
    say("preview: told %d times, %s, armed %d, queued %d", at_rest.calls, late ? "never at rest" : "changed", at_rest.armed, at_rest.queued);
    return late ? "never at rest" : NULL;
}

/* The preview's own depth, so that it reads our frames as they are. Canon reads its settings only when it starts a frame, so they change while no frame is being worked on.
 * Returns NULL if done. Otherwise nothing was changed: the screen looks wrong, the clip doesn't care. */
static const char *set_preview(const lvmode_t *mode, int bits)
{
    volatile const int *busy = (volatile const int *)PREVIEW_BUSY;
    volatile uint32_t *depth = (volatile uint32_t *)PREVIEW_DEPTH;
    uint32_t pack[4], dma[15], reg[PREVIEW_REGS];
    int from = (int)*depth, most = 0, was = 0, port = *(volatile const int *)PREVIEW_PORT;
    if (!preview_ok) return "the ROM differs";
    if (from == bits) return NULL;
    if (from != 10 && from != 12) { say("preview: depth %d", from); return "neither 10 nor 12 bits"; }
    volatile const uint32_t *io = (volatile const uint32_t *)preview_port(ROM, (uint32_t)port);
    if (!io) { say("preview: port %d", port); return "another kind of port"; }
    for (int i = 0; i < PREVIEW_REGS; i++) reg[i] = io[18 + i];
    uint32_t from_at = io[40];
    say("preview: port %d at %08X reads %08X, %d bits, %d at work; %08X %08X %08X %08X", port, (uint32_t)io, from_at, from, *busy, reg[0], reg[1], reg[2], reg[3]);
    say("preview: %08X %08X %08X %08X %08X %08X %08X", reg[4], reg[5], reg[6], reg[7], reg[8], reg[9], reg[10]);
    const char *no = preview_settings(source, reg, from, bits, pack, dma);
    if (no) return no;
    if (!preview_reads(from_at, RING_BASE, RING_SIZE)) return "it reads something else";
    if (is_four()) {
        memcpy(at_rest.pack, pack, sizeof pack);
        memcpy(at_rest.dma, dma, sizeof dma);
        at_rest.port = port; at_rest.from = from; at_rest.to = bits;
        no = set_at_rest(mode);
        if (no) return no;
        msleep(100);
        say("preview: now %d bits, %08X %08X, %d at work", *depth, io[20], io[26], *busy);
        return NULL;
    }
    uint64_t start = get_us_clock();
    while (get_us_clock() - start < 200000) {
        int now = *busy;
        if (now > most) most = now;
        int ended = was && !now; /* a frame has ended right now: that leaves the most time until the next one starts */
        was = now;
        if (!ended) continue;
        if (not_ours(mode)) return "live view changed";
        for (uint64_t at = get_us_clock(); get_us_clock() - at < 30; ); /* Canon starts the next one at once if it waits already (0xE0134748) */
        uint32_t old = cli();
        int armed = *(volatile const int *)PREVIEW_ARMED, queued = *(volatile const int *)PREVIEW_QUEUED;
        int idle = preview_rests(port, from);
        if (idle) {
            unpack_set(port, pack);
            dma_size(port, dma);
            *depth = (uint32_t)bits;
        }
        sei(old);
        if (!idle) { was = 0; continue; }
        int us = (int)(get_us_clock() - start);
        msleep(100);
        say("preview: %d bits after %d us, armed %d, queued %d; now %d bits, %08X %08X, %d at work", bits, us, armed, queued, *depth, io[20], io[26], *busy);
        return NULL;
    }
    say("preview: up to %d frames at work", most);
    return "never idle";
}

static int ten_used;
static int registers_written;               /* by the last set_depth() */

/* NULL if frames with this depth arrive. Only with one buffer in use. The registers are written in the rest between two frames, about 28 ms at 25 per
 * second and 6 to 12 at 50, and at most 3 ms after the last line. */
static const char *set_depth(const lvmode_t *mode, int bits)
{
    uint32_t pack[5], dma[15], seen = 0;
    int us = 0, inside = 0, beyond = 0;
    registers_written = 0;
    depth_settings(source, bits, pack, dma);
    int now = depth_arriving(mode, &inside, &beyond);
    if (now == bits) return NULL;
    if (now != 10 && now != 12) { say("depth: %d arrives, marks left %d and %d of %d", now, inside, beyond, MARKS); return "neither 10 nor 12 bits arrive"; }
    for (int i = 0; i < 10 && !registers_written; i++) {
        const char *no = wait_last_word(RING_BASE + format_pitch(source, now) * source->lines - 4, &seen, &us);
        int frame = *(volatile const int *)0xD1D8;
        if (!no) no = not_ours(mode);
        if (no) return no;
        uint32_t old = cli(); /* from here on nothing comes between the check and the registers */
        if (((GET_DIGIC_TIMER() - seen) & 0xFFFFF) < 2000 && *(volatile const int *)0xD1D8 == frame) {
            registers_written = 1;
            pack_set(DEPTH_PORT, pack);
            dma_size(DEPTH_PORT, dma);
        }
        sei(old);
    }
    if (!registers_written) return "always too late";
    msleep(150);
    now = depth_arriving(mode, &inside, &beyond);
    const volatile uint32_t *first = (const volatile uint32_t *)RING_BASE, *last = (const volatile uint32_t *)(RING_BASE + ((format_pitch(source, bits) * (source->lines - 1) + 3) & ~3u));
    say("depth: %d bits wanted, %d seen; marks left %d and %d of %d; last line %d us after the counter", bits, now, inside, beyond, MARKS, us);
    say("first line %08X %08X %08X %08X %08X, last %08X %08X %08X %08X %08X", first[0], first[1], first[2], first[3], first[4], last[0], last[1], last[2], last[3], last[4]);
    return now == bits ? NULL : "the depth isn't as wanted";
}

/* A clip in the chosen format; returns what record() does. If live view was left, Canon sets its own depth when it comes back; prepare() checks that.
 * After a change that didn't work the lines may lie anywhere, and the marks can't show it: nothing more until the camera is switched off. */
static int clip(const lvmode_t *mode, int frames)
{
    static lvmem_t m;
    const char *no = fmt.bits == 10 && !depth_ok ? "the ROM differs" : not_now(mode);
    int wrong = 0;
    if (!no && ten_used) { /* live view may have come back unnoticed during the clip before */
        int inside, beyond;
        wrong = depth_arriving(mode, &inside, &beyond) != 12;
        if (wrong) no = "Canon's picture isn't back to 12 bits";
    }
    if (!no) no = set_format(mode);
    if (no) {
        say("not started: %s", no);
        show_text = wrong || !format_room(driver()) ? "RESTART THE CAMERA FIRST" : "NOT STARTED";
        return 0;
    }
    if (fmt.bits != 10) return record(mode, frames);
    int ok = 0, failed = 0;
    ten_used = 1;
    no = set_depth(mode, 10);
    if (no) {
        say("no 10 bits: %s", no);
        show_text = "10 BIT NOT POSSIBLE";
        if (!registers_written) return 0;
        failed = 1;
    } else {
        no = set_preview(mode, 10);
        if (no) say("the preview stays at 12 bits: %s", no);
        ok = record(mode, frames);
    }
    if (ok == -2) return ok; /* more than one buffer may be in use */
    for (int i = 0; i < 3 && still(mode, &m); i++) {
        no = set_depth(mode, 12);
        if (no) failed |= registers_written;
        else if (preview_ok) no = set_preview(mode, 12);
        if (!no) return failed ? -2 : ok;
        say("back to 12 bits: %s", no);
        msleep(20);
    }
    return ok == -1 ? -1 : failed || still(mode, &m) ? -2 : ok;
}

/* Microseconds per frame, over about 50 of them; 0 if they don't come. */
static uint32_t frame_time(void)
{
    volatile const int *count = (volatile const int *)0xD1D8;
    int first = *count;
    uint64_t asked = get_us_clock(), start;
    while (*count == first) { msleep(1); if (get_us_clock() - asked > 200000) return 0; }
    first = *count;
    start = get_us_clock();
    while (*count - first < 50) { msleep(1); if (get_us_clock() - start > 4000000) return 0; }
    int n = *count - first;
    return (uint32_t)(get_us_clock() - start) / n;
}

/* Once per visit to Full HD: a photo or a menu in between may have changed anything. NULL if clips can be recorded. */
static const char *prepare(const lvmode_t *mode)
{
    static lvmem_t m;
    read_memory(&m);
    log_memory(mode->name, &m);
    uint32_t o = (uint32_t)manager();
    if (o < 0x1000 || o >= 0x40000000 || o & 3) return "no memory manager";
    log_hardware();
    say("Canon's recording state: %d", canon_records());
    const char *no = not_now(mode);
    if (!no) no = encoder_busy();
    if (no) return no;
    uint32_t sum = probe(AREA_BASE, AREA_SIZE, 8192);
    for (int i = 0; i < 20; i++) {
        msleep(50);
        if (probe(AREA_BASE, AREA_SIZE, 8192) != sum) return "the 14-bit buffer is in use";
    }
    if (!finished) finished = create_named_semaphore("rawenc", 0);
    if (!nap_over) nap_over = create_named_semaphore("rawnap", 0);
    if (!finished || (uint32_t)finished & 1) return "no semaphore";
    uint32_t us = frame_time();
    const rate_t *now = rate_from_us(us);
    say("%d us per frame: %s, Canon says %d", us, now ? now->name : "not a rate we know", video_mode_fps);
    uint32_t gmt = *(volatile const uint32_t *)0x6DE4; /* Canon's timing */
    if (gmt >= 0x1000 && gmt < 0x40000000 && !(gmt & 3))
        say("Canon's timing: state %d, movie rate %d, slow shutter setting %d, ticks per frame %d, preview %d bits", *(volatile const int *)(gmt + 0x880),
            *(volatile const int *)(gmt + 0x5D8), *(volatile const int *)(gmt + 0x3EC), *(volatile const int *)0xD1D4, *(volatile const int *)PREVIEW_DEPTH);
    if (!now) return "unknown frame rate";
    if (now != rate || source_of(mode) != source) pick = 0;
    rate = now;
    source = source_of(mode);
    fmt = format_get(source, rate, pick);
    if (ten_used) { /* live view may have been left while 10 bits were set */
        int inside, beyond;
        if (depth_arriving(mode, &inside, &beyond) != 12) return "Canon's picture isn't back to 12 bits";
    }
    return not_now(mode); /* the encoder's init comes with the first clip */
}

/* Frames that fit on the card, 0 = less than 10 seconds. If the camera doesn't tell how much is free, a full card just ends the clip. */
static int frames_that_fit(void)
{
    int mb = (int)get_free_space_32k(get_shooting_card()) / 32;
    say("%d MB free on the card", mb);
    int most = (is_four() ? FOUR_SECONDS : CLIP_SECONDS) * rate->fps;
    if (mb <= 0) return most;
    int n = (mb - 200) * 1000 / (fmt.w * fmt.bits / 8 * fmt.h / 1000 * 9 / 10);
    return n < 10 * rate->fps ? 0 : n < most ? n : most;
}

/* Nothing more until the camera is switched off. If the encoder or the card may be busy the try file stays, so that the next start stops at once and
 * the log gets read. Canon's table is only in RAM: switching off is all it needs. */
static void give_up(int keep_try)
{
    if (!keep_try) FIO_RemoveFile(TRY);
    say("NOT FINISHED: turn the camera off");
    ready = 0;
    show_text = "TURN THE CAMERA OFF";
    show = SHOW_TEXT;
    for (;; msleep(500)) hidden = 0;
}

static void rawlab_task(void *unused)
{
    static lvmem_t m;
    int steady = 0, prepared = 0, odd = 0, odd_seen = 0, canon_fps = 0;
    const lvmode_t *was = 0;
    while (!ml_started) msleep(100);
    if (!say("rawlab start")) return;
    if (!lvmem_rom_ok(ROM) || !ring_rom_ok(ROM) || !craw_rom_ok(ROM) || !screen_rom_ok(ROM)) { say("ROM differs: stop"); return; }
    sound_ok = sound_rom_ok(ROM);
    timer_ok = timer_rom_ok(ROM);
    depth_ok = depth_rom_ok(ROM);
    preview_ok = depth_ok && preview_rom_ok(ROM);
    task_create("rawshow", 0x1f, 0x1000, screen_task, 0);
    if (is_file(TRY)) {
        say("the last run didn't finish: read the log first");
        show_text = "LAST RUN DID NOT FINISH";
        show = SHOW_TEXT;
        for (;; msleep(200)) hidden = !lv || !display_idle() || gui_menu_shown();
    }
    for (;; msleep(100)) {
        log_keys();
        read_memory(&m);
        const lvmode_t *mode = lv ? lvmem_mode(&m) : 0;
        steady = mode && mode == was ? steady + 100 : 0;
        was = mode;
        odd = lv && !mode ? odd + 100 : 0;
        if (odd == 3000 && odd_seen++ < 5) log_memory("not a mode we know", &m);
        hidden = !display_idle() || gui_menu_shown();
        if (!mode || !source_of(mode) || steady < 3000) {
            ready = start_wanted = next_wanted = busy = prepared = 0;
            offer = OFFER_CLIP;
            show = SHOW_NOTHING;
            continue;
        }
        if (prepared && canon_fps != video_mode_fps) { prepared = ready = 0; offer = OFFER_CLIP; show = SHOW_NOTHING; } /* another frame rate from the menu */
        if (!prepared) {
            if (hidden) continue;
            canon_fps = video_mode_fps;
            if (!touch(TRY)) { say("can't write the try file: stop"); return; }
            const char *no = prepare(mode);
            FIO_RemoveFile(TRY);
            if (no) say("can't record: %s", no);
            prepared = no ? -1 : 1;
            show_text = "RAW NOT POSSIBLE";
            show = no ? SHOW_TEXT : SHOW_READY;
        }
        ready = prepared > 0 && !hidden && !canon_records();
        if (next_wanted) {
            if (ready) {
                /* After the last format come the icons, then the first format again. */
                if (offer == OFFER_CLIP && pick == format_count(source, rate) - 1) offer = OFFER_ICONS;
                else { offer = OFFER_CLIP; fmt = format_get(source, rate, pick = (pick + 1) % format_count(source, rate)); }
                show = SHOW_READY; /* instead of what became of the last clip */
            }
            next_wanted = 0;
        }
        if (!start_wanted || !ready) {
            if (start_wanted) start_wanted = busy = 0;
            continue;
        }
        ready = 0;
        if (offer == OFFER_ICONS) {
            icons_hide = !icons_hide;
            say("icons: %s during clips", icons_hide ? "hidden" : "shown");
            fmt = format_get(source, rate, pick = 0);
            offer = OFFER_CLIP;
            show = SHOW_READY;
            start_wanted = busy = 0;
            continue;
        }
        int frames = frames_that_fit(), ok = 0;
        show_text = frames ? "STARTING" : "CARD FULL";
        show = SHOW_TEXT;
        if (frames) {
            if (!touch(TRY)) {
                show_text = "CANNOT WRITE TO THE CARD";
                busy = 0;
                say("can't write the try file: stop");
                return;
            }
            icons_off = icons_hide;
            ok = clip(mode, frames);
            icons_off = 0; /* whatever happened */
            say("Canon's icons were %s", icons_hide ? "hidden" : "shown");
            if (ok < 0) give_up(ok == -1);
            FIO_RemoveFile(TRY);
            show = SHOW_TEXT;
        }
        say("%s", ok ? "clip done" : "CLIP NOT AS WANTED, see above");
        msleep(500);
        start_wanted = busy = 0; /* presses meanwhile don't count */
    }
}

static unsigned int rawlab_init(void)
{
    task_create("rawlab", 0x19, 0x2000, rawlab_task, 0); /* as Magic Lantern's own RAW recorder; at 0x1e Canon kept us waiting up to 60 ms */
    return 0;
}

static unsigned int rawlab_deinit(void)
{
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(rawlab_init)
    MODULE_DEINIT(rawlab_deinit)
MODULE_INFO_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_KEYPRESS_RAW, rawlab_key, 0)
MODULE_CBRS_END()
