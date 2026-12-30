/* craw_clip [-m OUT.mlv] [-o OUT] [-n EVERY] [-w OUT.wav] FILE.MMR [FILE.MMR ...]
 * Unpacks a compressed clip, all its files in order, and compares 64 words of every frame with the ones the camera read from the uncompressed
 * frame. -o: all unpacked frames in one file, 16-bit little endian, for ffmpeg (-f rawvideo -pix_fmt gray16le -s 2000x1120, or the size it prints); -n: only every n-th.
 * -w: the sound, from the first frame to the last; lost pieces are silent.
 * -m: frames and sound as an MLV file for MLV App. A lost frame is replaced by the one before, so that picture and sound stay together. */
#include "camera/queue.h"
#include "camera/sound.h"
#include "crawunpack.h"
#include "mlv.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char **name;
static int names;
static FILE *in;
static size_t take(void *to, size_t n) /* across the end of a file: the camera changes files in the middle of a frame */
{
    size_t got = 0;
    while (got < n) {
        if (!in) {
            if (!names) break;
            in = fopen(*name, "rb");
            if (!in) { fprintf(stderr, "can't open %s\n", *name); exit(2); }
            name++; names--;
        }
        size_t k = fread((uint8_t *)to + got, 1, n - got, in);
        got += k;
        if (!k) { fclose(in); in = NULL; }
    }
    return got;
}

/* The sound as it came: where each piece belongs, from the bytes before it. */
static uint8_t *pcm;
static size_t pcm_size, pcm_room;
static int pieces, pieces_lost;
static double heard_first, heard_last;      /* when the first and the last piece were complete, in us */
static size_t end_first, end_last;          /* and how much sound there was by then */

static int keep(const sound_head_t *s, const uint8_t *data)
{
    static uint32_t next;
    size_t end = (size_t)s->before + s->size;
    if (s->rate != SOUND_RATE || s->channels != SOUND_CHANNELS || s->bits != SOUND_BITS || s->size > s->total - sizeof *s || s->size % 4 || s->before % 4 || end > 1u << 30) return 0;
    if (end > pcm_room) {
        size_t room = end * 2;
        uint8_t *more = realloc(pcm, room);
        if (!more) return 0;
        memset(more + pcm_room, 0, room - pcm_room);
        pcm = more; pcm_room = room;
    }
    memcpy(pcm + s->before, data, s->size);
    if (!pieces) { heard_first = s->us; end_first = end; next = s->number; pieces_lost = (int)s->number; }
    pieces_lost += (int)(s->number - next);
    next = s->number + 1;
    heard_last = s->us; end_last = end;
    if (end > pcm_size) pcm_size = end;
    pieces++;
    return 1;
}

/* The sound of the clip; from, length: in us on the frames' clock. A piece arrives when it is complete, so its first sample is as old as it is long. */
static uint8_t *cut_sound(double from, double length, uint32_t *size)
{
    double began = heard_first - end_first / (SOUND_BYTES / 1000.0);
    long skip = (long)((from - began) * SOUND_RATE / 1e6) * 4;
    *size = (uint32_t)(length * SOUND_RATE / 1e6) * 4;
    uint8_t *to = calloc(1, *size);
    if (!to) exit(2);
    for (long i = 0; i < (long)*size; i += 4) if (skip + i >= 0 && skip + i + 4 <= (long)pcm_size) memcpy(to + i, pcm + skip + i, 4);
    return to;
}

static void put32(uint8_t *to, uint32_t v) { for (int i = 0; i < 4; i++) to[i] = (uint8_t)(v >> 8 * i); }

static int write_wav(const char *to, const uint8_t *data, uint32_t size)
{
    uint8_t head[44] = "RIFF....WAVEfmt ";
    put32(head + 4, size + 36);
    put32(head + 16, 16);
    put32(head + 20, SOUND_CHANNELS << 16 | 1);
    put32(head + 24, SOUND_RATE);
    put32(head + 28, SOUND_BYTES * 1000);
    put32(head + 32, SOUND_BITS << 16 | SOUND_CHANNELS * SOUND_BITS / 8);
    memcpy(head + 36, "data", 4);
    put32(head + 40, size);
    FILE *f = fopen(to, "wb");
    int ok = f && fwrite(head, 1, sizeof head, f) == sizeof head && fwrite(data, 1, size, f) == size;
    if (f) ok &= fclose(f) == 0;
    if (!ok) fprintf(stderr, "can't write %s\n", to);
    return ok;
}

/* A frame on its way through the unpacker; several are unpacked at the same time. */
enum { BATCH = 16 };
typedef struct {
    frame_head_t h;
    uint8_t *data;          /* what follows the head */
    uint16_t *px;
    uint8_t *packed;        /* for the MLV file */
    int err, differ;
} job_t;

static void unpack(job_t *j)
{
    const frame_head_t *h = &j->h;
    const uint8_t *plane[4];
    for (int p = 0; p < 4; p++) plane[p] = j->data + (h->at[p] - sizeof *h);
    j->err = craw_unpack(plane, h->size, (int)h->w, (int)h->h, (int)h->bits, 0, j->px);
    j->differ = 0;
    uint32_t bits = h->bits, pitch = h->w * bits / 8;
    for (int s = 0; s < FRAME_SAMPLES; s++) { /* 32 bits that hold one, two or three whole values */
        uint32_t byte = sample_at(s, pitch, h->h), bit = byte % pitch * 8, row = byte / pitch;
        for (uint32_t x = (bit + bits - 1) / bits; (x + 1) * bits <= bit + 32; x++) j->differ += (h->sample[s] >> (x * bits - bit) & ((1u << bits) - 1)) != j->px[row * h->w + x];
    }
    if (j->packed) mlv_pack(j->packed, j->px, h->w * h->h, h->bits);
}

int main(int argc, char **argv)
{
    static job_t job[BATCH];
    static uint8_t sound[QUEUE_SIZE];
    const char *out = NULL, *wav = NULL, *mlv_name = NULL;
    double first_us = 0, frame_us = 40000, early_us = 0, late_us = 0;
    uint32_t early = 0, late = 0;
    int every = 1, i = 1;
    for (; i + 1 < argc && argv[i][0] == '-'; i += 2) {
        if (argv[i][1] == 'o') out = argv[i + 1];
        else if (argv[i][1] == 'm') mlv_name = argv[i + 1];
        else if (argv[i][1] == 'w') wav = argv[i + 1];
        else if (argv[i][1] == 'n') every = atoi(argv[i + 1]);
    }
    if (i >= argc || every < 1) { fprintf(stderr, "usage: craw_clip [-m OUT.mlv] [-o OUT] [-n EVERY] [-w OUT.wav] FILE.MMR [FILE.MMR ...]\n"); return 2; }
    name = argv + i; names = argc - i;
    FILE *o = NULL;
    if (out && !(o = fopen(out, "wb"))) { fprintf(stderr, "can't write %s\n", out); return 2; }
    mlv_t mlv = {0};
    uint32_t w = 0, height = 0, bits = 12, num = 25, den = 1, before = 0, count_before = 0;
    int frames = 0, bad = 0, gaps = 0, skipped = 0, more = 1;
    double net = 0, gross = 0, least = 1e9, most = 0;
    while (more) {
        int n = 0;
        while (n < BATCH) {
            job_t *j = &job[n];
            frame_head_t *h = &j->h;
            size_t got = take(h, sizeof *h);
            if (got != sizeof *h) {
                if (got) { printf("%zu bytes left over at the end\n", got); bad++; }
                more = 0; break;
            }
            if (h->magic == SOUND_MAGIC && h->total <= sizeof sound && h->total >= sizeof *h) {
                sound_head_t s;
                memcpy(&s, h, sizeof s);
                if (take(sound, h->total - sizeof *h) != h->total - sizeof *h) { printf("a piece of sound isn't whole\n"); bad++; more = 0; break; }
                if (!keep(&s, sound)) { printf("sound %u: makes no sense\n", s.number); bad++; }
                continue;
            }
            if (h->magic != FRAME_MAGIC || h->total > QUEUE_SIZE || h->total < sizeof *h || !h->w || !h->h || h->w > 4096 || h->h > 4096 || (h->bits != 12 && h->bits != 10)
                || h->w % 8 || h->h % 2 || h->rate > 120000 || h->per > 1001 || !h->rate != !h->per ||
                (w && (h->w != w || h->h != height || h->bits != bits || (h->rate ? h->rate != num || h->per != den : num != 25)))) {
                printf("after frame %u: no frame here (%08X), stopped\n", n ? job[n - 1].h.frame : before, h->magic); bad++; more = 0; break;
            }
            if (!w) {
                w = h->w; height = h->h; bits = h->bits;
                if (h->rate) { num = h->rate; den = h->per; }
                frame_us = 1e6 * den / num;
                for (int k = 0; k < BATCH; k++) {
                    job[k].data = malloc(QUEUE_SIZE); /* only what is used takes memory */
                    job[k].px = malloc((size_t)w * height * 2);
                    job[k].packed = mlv_name ? malloc((size_t)w * height * bits / 8) : NULL;
                    if (!job[k].data || !job[k].px || (mlv_name && !job[k].packed)) return 2;
                }
                if (mlv_name && !mlv_open(&mlv, mlv_name, w, height, bits, num, den)) { fprintf(stderr, "can't write %s\n", mlv_name); return 2; }
            }
            if (take(j->data, h->total - sizeof *h) != h->total - sizeof *h) { printf("frame %u isn't whole\n", h->frame); bad++; more = 0; break; }
            int inside = 1;
            for (int p = 0; p < 4; p++) inside &= h->at[p] >= sizeof *h && h->at[p] < h->total && h->size[p] <= h->total - h->at[p];
            if (!inside) { printf("frame %u: planes outside the frame\n", h->frame); bad++; continue; }
            n++;
        }
#pragma omp parallel for schedule(dynamic)
        for (int k = 0; k < n; k++) unpack(&job[k]);
        for (int k = 0; k < n; k++) {
            const frame_head_t *h = &job[k].h;
            if (job[k].err || job[k].differ) { printf("frame %u: unpack %d, %d of the compared values differ\n", h->frame, job[k].err, job[k].differ); bad++; }
            /* When number 1 was there: from the frame that came with the least delay. */
            double one = h->us - (h->frame - 1) * frame_us;
            if (!frames || one < first_us) first_us = one;
            /* The true time per frame: between the least delayed frames of the first and of the last ten seconds. */
            if (h->frame * frame_us < 10e6 && (!early || one < early_us)) { early = h->frame; early_us = one; }
            if (frames % 256 == 0 || one < late_us) { late = h->frame; late_us = one; }
            if (frames && h->frame != before + 1) { printf("after frame %u comes %u\n", before, h->frame); gaps += (int)(h->frame - before - 1); }
            if (frames && h->counter - count_before != h->frame - before) skipped++;
            before = h->frame; count_before = h->counter;
            double size = (double)h->size[0] + h->size[1] + h->size[2] + h->size[3], part = 100 * size / (w * height * (bits / 8.0));
            net += size; gross += h->total;
            if (part < least) least = part;
            if (part > most) most = part;
            if (o && frames % every == 0) fwrite(job[k].px, 2, (size_t)w * height, o);
            if (mlv_name) mlv_frame(&mlv, h->frame, job[k].packed);
            frames++;
        }
    }
    if (o && fclose(o)) { fprintf(stderr, "can't write %s\n", out); return 2; }
    if (!frames) { puts("no frames"); return 1; }
    double whole = w * height * (bits / 8.0);
    printf("%u x %u, %u bits, %.3f frames per second", w, height, bits, 1e6 / frame_us);
    if (late > early + 100) printf("; by the camera's clock %.3f", 1e6 / (frame_us + (late_us - early_us) / (late - early)));
    puts("");
    printf("%d frames, the last is number %u: %d missing, %d wrong. Live view's counter out of step %d times\n", frames, before, gaps, bad, skipped);
    printf("size: %.1f %% on average, %.1f to %.1f; with the gaps between planes %.1f %%\n", 100 * net / frames / whole, least, most, 100 * gross / frames / whole);
    uint8_t *cut = NULL;
    uint32_t cut_size = 0;
    if (pieces) {
        double drift = (end_last - end_first) / (SOUND_BYTES / 1000.0) - (heard_last - heard_first);
        printf("sound: %d pieces, %.2f s, %d missing. Its clock against the frames': %.0f ms over %.1f s\n", pieces, pcm_size / (SOUND_BYTES * 1000.0), pieces_lost, drift / 1000, (heard_last - heard_first) / 1e6);
        /* A frame's time is taken about 20 ms after its last line; the picture was taken in the 40 ms before that (measured at 25 per second). */
        cut = cut_sound(first_us - frame_us, before * frame_us, &cut_size);
        if (wav && !write_wav(wav, cut, cut_size)) return 2;
    } else if (wav) puts("no sound in this clip");
    if (mlv_name) {
        if (!mlv_close(&mlv, cut, cut_size)) { fprintf(stderr, "can't write %s: is the disk full?\n", mlv_name); return 2; }
        printf("%s: %u frames%s\n", mlv_name, mlv.frames, cut ? " and the sound" : ", no sound");
    }
    return bad || gaps || pieces_lost;
}
