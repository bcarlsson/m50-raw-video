/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * test_crx_level0.c - Comprehensive unit tests for CR3 CMT1-3/CTMD metadata and
 * Lossless CRX (image_levels == 0) streaming tile/row decoding across all modes.
 */

#include "cr3_lossless.h"
#include "cr3_synth.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct mem_io_ctx {
    const uint8_t *data;
    size_t size;
    size_t pos;
} mem_io_ctx_t;

static int mem_read(void *ctx, void *buf, size_t size, size_t *out_read)
{
    mem_io_ctx_t *m = (mem_io_ctx_t *)ctx;
    if (m->pos > m->size) return -1;
    size_t avail = m->size - m->pos;
    size_t n = size < avail ? size : avail;
    if (n > 0) memcpy(buf, m->data + m->pos, n);
    m->pos += n;
    *out_read = n;
    return 0;
}

static int mem_seek(void *ctx, uint64_t offset)
{
    mem_io_ctx_t *m = (mem_io_ctx_t *)ctx;
    if (offset > m->size) return -1;
    m->pos = (size_t)offset;
    return 0;
}

static uint64_t mem_size(void *ctx)
{
    return (uint64_t)((const mem_io_ctx_t *)ctx)->size;
}

static void *heap_alloc(void *ctx, size_t size)
{
    (void)ctx;
    return malloc(size);
}

static void heap_free(void *ctx, void *ptr)
{
    (void)ctx;
    free(ptr);
}

typedef struct capture_ctx {
    uint16_t *bayer;
    uint32_t width;
    uint32_t height;
    uint32_t rows_seen;
} capture_ctx_t;

static int on_decoded_row(void *ctx, uint32_t row, const uint16_t *bayer_row, uint32_t width)
{
    capture_ctx_t *c = (capture_ctx_t *)ctx;
    assert(row < c->height);
    assert(width == c->width);
    memcpy(c->bayer + (size_t)row * width, bayer_row, (size_t)width * sizeof(uint16_t));
    c->rows_seen++;
    return 0;
}

static void run_case(const cr3_synth_opts_t *opts, int expect_wb_delta)
{
    const uint32_t f_w = opts->width, f_h = opts->height;
    const uint32_t pw = f_w / 2u, ph = f_h / 2u;
    const uint32_t n_pix = pw * ph;

    int32_t *planes[4];
    int32_t *recon[4];
    for (int p = 0; p < 4; p++) {
        planes[p] = malloc(n_pix * sizeof(int32_t));
        recon[p] = malloc(n_pix * sizeof(int32_t));
        for (uint32_t y = 0; y < ph; y++) {
            for (uint32_t x = 0; x < pw; x++) {
                int32_t v;
                if (!opts->supports_partial && opts->use_runs) {
                    /* Exercise long zero runs & sparse pulses in noref mode */
                    if (y == 0 && x < 18) v = 0;
                    else if (y > 8 && y < 20 && x > 6 && x < 34) v = 0;
                    else v = (int32_t)((x * 29 + y * 41 + p * 17) % 120) - 60;
                } else if (!opts->supports_partial && !opts->use_runs) {
                    /* Note: noref without runs maps isolated 0 after a 0-prefix check to 1, so keep >= 2 or < -1 */
                    v = (int32_t)((x * 37 + y * 53 + p * 97) % 600) - 300;
                    if (v == 0) v = 7 + p;
                } else if (y == 0) {
                    v = (x < 16) ? 0 : ((int32_t)((x * 17 + p * 31) % 300) - 150);
                } else if (x > 10 && x < 42 && y > 10 && y < 32) {
                    v = 400 + p * 48; /* flat plateau for MELCODE run-length */
                } else {
                    v = (int32_t)((x * 37 + y * 53 + p * 97) % 1200) - 600;
                }
                planes[p][y * pw + x] = v;
            }
        }
    }

    uint8_t *file_buf = NULL;
    size_t file_len = 0;
    assert(cr3_synth_build(opts, (const int32_t *const *)planes, recon, &file_buf, &file_len) == 0);

    mem_io_ctx_t mctx = {file_buf, file_len, 0};
    cr3_io_t io = {&mctx, mem_read, mem_seek, mem_size};
    cr3_alloc_t alloc = {NULL, heap_alloc, heap_free};

    cr3_info_t info;
    assert(cr3_parse_header(&io, &info) == CR3_OK);

    assert(info.cmp1.f_width == f_w && info.cmp1.f_height == f_h);
    assert(info.meta.orientation == 6);
    assert(strcmp(info.meta.model, "Canon EOS M50") == 0);
    assert(strcmp(info.meta.datetime, "2026:12:19 22:30:00") == 0);
    assert(info.meta.iso == 400);
    assert(info.meta.has_sensor_info == 1);
    assert(info.meta.sensor_crop.left == 120 && info.meta.sensor_crop.right == 6119);
    assert(info.meta.color_data_subver == 16);
    assert(info.meta.has_wb == 1);
    if (expect_wb_delta) {
        assert(info.meta.wb_rggb[1] == 1024 && info.meta.wb_rggb[2] == 1023);
    } else {
        assert(info.meta.wb_rggb[0] == 2150 && info.meta.wb_rggb[1] == 1024 && info.meta.wb_rggb[3] == 1650);
    }
    assert(info.meta.has_black == 1 && info.meta.black_rggb[0] == 2048);
    assert(info.meta.has_white == 1 && info.meta.normal_white == 13600 && info.meta.specular_white == 14800);

    capture_ctx_t cap_ctx = {malloc(f_w * f_h * sizeof(uint16_t)), f_w, f_h, 0};
    cr3_err_t derr = cr3_decode_lossless(&io, &alloc, &info, on_decoded_row, &cap_ctx);
    if (derr != CR3_OK) {
        fprintf(stderr, "cr3_decode_lossless failed err=%d (partial=%u rounded=%u runs=%u ext=%u rows_seen=%u)\n",
                (int)derr, opts->supports_partial, opts->rounded_bits, opts->use_runs, opts->use_ext_hdrs,
                cap_ctx.rows_seen);
        assert(derr == CR3_OK);
    }
    assert(cap_ctx.rows_seen == f_h);

    /* Also verify resumable decoding (3 plane rows per step) matches full decode bit-for-bit */
    if (opts->cfa_layout == 0 && opts->enc_type == 0 && !opts->supports_partial == 0 && opts->rounded_bits == 0) {
        capture_ctx_t inc_ctx = {malloc(f_w * f_h * sizeof(uint16_t)), f_w, f_h, 0};
        cr3_decoder_t *dec = NULL;
        assert(cr3_decoder_open(&io, &alloc, &info, &dec) == CR3_OK);
        int done = 0;
        uint32_t calls = 0;
        while (!done) {
            assert(cr3_decoder_step(dec, 3u, on_decoded_row, &inc_ctx, &done) == CR3_OK);
            calls++;
        }
        assert(calls > 4u);
        cr3_decoder_close(dec);
        assert(inc_ctx.rows_seen == f_h);
        assert(memcmp(inc_ctx.bayer, cap_ctx.bayer, f_w * f_h * sizeof(uint16_t)) == 0);
        free(inc_ctx.bayer);
    }

    for (uint32_t y = 0; y < ph; y++) {
        for (uint32_t x = 0; x < pw; x++) {
            uint16_t exp[4];
            if (opts->enc_type == 0) {
                for (int p = 0; p < 4; p++) {
                    int32_t v = 8192 + recon[p][y * pw + x];
                    if (v < 0) v = 0;
                    if (v > 16383) v = 16383;
                    exp[p] = (uint16_t)v;
                }
            } else {
                int32_t p0 = recon[0][y * pw + x], p1 = recon[1][y * pw + x];
                int32_t p2 = recon[2][y * pw + x], p3 = recon[3][y * pw + x];
                int32_t median = 8192 * 1024;
                int32_t gr_raw = median + p0 * 1024 - 168 * p1 - 585 * p3;
                int32_t gr_abs = ((gr_raw < 0 ? -gr_raw : gr_raw) + 512) >> 9;
                int32_t gr = (gr_raw < 0) ? -(gr_abs & ~1) : (gr_abs & ~1);
                int32_t vals[4] = {
                    (median + p0 * 1024 + 1510 * p3 + 512) >> 10,
                    (p2 + gr + 1) >> 1,
                    (gr - p2 + 1) >> 1,
                    (median + p0 * 1024 + 1927 * p1 + 512) >> 10
                };
                for (int p = 0; p < 4; p++) {
                    if (vals[p] < 0) vals[p] = 0;
                    if (vals[p] > 16383) vals[p] = 16383;
                    exp[p] = (uint16_t)vals[p];
                }
            }

            uint16_t tl = cap_ctx.bayer[(2u * y) * f_w + (2u * x)];
            uint16_t tr = cap_ctx.bayer[(2u * y) * f_w + (2u * x + 1u)];
            uint16_t bl = cap_ctx.bayer[(2u * y + 1u) * f_w + (2u * x)];
            uint16_t br = cap_ctx.bayer[(2u * y + 1u) * f_w + (2u * x + 1u)];

            if (opts->cfa_layout == 0) {
                assert(tl == exp[0] && tr == exp[1] && bl == exp[2] && br == exp[3]);
            } else if (opts->cfa_layout == 1) {
                assert(tr == exp[0] && tl == exp[1] && br == exp[2] && bl == exp[3]);
            } else if (opts->cfa_layout == 2) {
                assert(bl == exp[0] && br == exp[1] && tl == exp[2] && tr == exp[3]);
            } else {
                assert(br == exp[0] && bl == exp[1] && tr == exp[2] && tl == exp[3]);
            }
        }
    }

    free(cap_ctx.bayer);
    free(file_buf);
    for (int p = 0; p < 4; p++) {
        free(planes[p]);
        free(recon[p]);
    }
}

int main(void)
{
    cr3_synth_opts_t opts;

    /* 1. All 4 CFA layouts (enc_type 0) + enc_type 3 */
    for (uint8_t cfa = 0; cfa < 4; cfa++) {
        cr3_synth_default_opts(&opts);
        opts.cfa_layout = cfa;
        run_case(&opts, 0);
    }
    cr3_synth_default_opts(&opts);
    opts.enc_type = 3;
    run_case(&opts, 0);
    printf("[PASS] test_crx_level0 (all 4 CFA layouts, enc_type 0 & 3, 2x2 tiles, CMT1-3)\n");

    /* 2. MELCODE runs + 0xFF11/12/13 extended headers + CTMD WB + preview skip + G1/G2 delta */
    cr3_synth_default_opts(&opts);
    opts.use_runs = 1;
    opts.use_ext_hdrs = 1;
    opts.add_preview_track = 1;
    opts.put_wb_in_ctmd = 1;
    opts.wb_rggb[0] = 2150; opts.wb_rggb[1] = 1024;
    opts.wb_rggb[2] = 1023; opts.wb_rggb[3] = 1650;
    run_case(&opts, 1);
    printf("[PASS] test_crx_level0_runs_exthdrs_ctmd (runs, 0xFF11-13, CTMD WB, G1!=G2)\n");

    /* 3. supports_partial = 0 (noref), both without runs and with runs */
    cr3_synth_default_opts(&opts);
    opts.supports_partial = 0;
    opts.use_runs = 0;
    run_case(&opts, 0);
    opts.use_runs = 1;
    run_case(&opts, 0);
    printf("[PASS] test_crx_level0_noref (supports_partial=0, runs & non-runs)\n");

    /* 4. rounded_bits = 1 and rounded_bits = 2 (without and with runs) */
    cr3_synth_default_opts(&opts);
    opts.rounded_bits = 1;
    opts.use_runs = 0;
    run_case(&opts, 0);
    opts.use_runs = 1;
    run_case(&opts, 0);
    opts.rounded_bits = 2;
    run_case(&opts, 0);
    printf("[PASS] test_crx_level0_rounded (rounded_bits 1 & 2 with runs)\n");

    /* 5. Verify C-RAW rejection at decode time */
    cr3_info_t info;
    memset(&info, 0, sizeof(info));
    info.has_cmp1 = 1;
    info.cmp1.image_levels = 2;
    mem_io_ctx_t mctx = {(const uint8_t *)"x", 1, 0};
    cr3_io_t io = {&mctx, mem_read, mem_seek, mem_size};
    cr3_alloc_t alloc = {NULL, heap_alloc, heap_free};
    capture_ctx_t dummy = {NULL, 0, 0, 0};
    assert(cr3_decode_lossless(&io, &alloc, &info, on_decoded_row, &dummy) == CR3_ERR_UNSUPPORTED_CRAW);
    printf("[PASS] test_decode_rejects_craw\n");

    return 0;
}
