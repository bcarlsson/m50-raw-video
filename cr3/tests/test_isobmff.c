/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * test_isobmff.c - Unit tests for cr3_isobmff.c (Lossless CR3 parser & C-RAW rejection).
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
    if (m->pos > m->size)
        return -1;
    size_t avail = m->size - m->pos;
    size_t n = size < avail ? size : avail;
    if (n > 0)
        memcpy(buf, m->data + m->pos, n);
    m->pos += n;
    *out_read = n;
    return 0;
}

static int mem_seek(void *ctx, uint64_t offset)
{
    mem_io_ctx_t *m = (mem_io_ctx_t *)ctx;
    if (offset > m->size)
        return -1;
    m->pos = (size_t)offset;
    return 0;
}

static uint64_t mem_size(void *ctx)
{
    const mem_io_ctx_t *m = (const mem_io_ctx_t *)ctx;
    return (uint64_t)m->size;
}

static void test_lossless_parse(void)
{
    cr3_synth_opts_t opts;
    cr3_synth_default_opts(&opts);
    opts.width = 6024;
    opts.height = 4024;
    opts.tile_width = 3012;
    opts.tile_height = 4024;
    opts.add_preview_track = 1;
    opts.put_wb_in_ctmd = 1;

    uint8_t *buf = NULL;
    size_t len = 0;
    assert(cr3_synth_build(&opts, NULL, NULL, &buf, &len) == 0);

    mem_io_ctx_t mctx = {buf, len, 0};
    cr3_io_t io = {&mctx, mem_read, mem_seek, mem_size};
    cr3_info_t info;

    cr3_err_t err = cr3_parse_header(&io, &info);
    assert(err == CR3_OK);
    assert(info.has_cmp1 == 1);
    assert(info.cmp1.f_width == 6024);
    assert(info.cmp1.f_height == 4024);
    assert(info.cmp1.n_bits == 14);
    assert(info.cmp1.n_planes == 4);
    assert(info.cmp1.image_levels == 0);
    assert(info.raw_offset == 0x800000ULL);
    assert(info.raw_size == 0x01234567ULL);
    assert(info.has_cdi1 == 1);
    assert(info.active_area.left == 0);
    assert(info.active_area.right == 6023);
    assert(info.cmt1.size >= 8 && info.cmt2.size >= 8 && info.cmt3.size >= 8);
    assert(info.ctmd.size >= 12);
    assert(info.meta.has_wb == 1 && info.meta.wb_rggb[0] == 2150);
    free(buf);
    printf("[PASS] test_lossless_parse (with CRX preview skip & CTMD)\n");
}

static void test_craw_rejected(void)
{
    cr3_synth_opts_t opts;
    cr3_synth_default_opts(&opts);
    opts.width = 6024;
    opts.height = 4024;
    opts.tile_width = 3012;
    opts.tile_height = 4024;
    opts.image_levels = 3;
    opts.add_preview_track = 1; /* smaller lossless preview must not mask full-res C-RAW */

    uint8_t *buf = NULL;
    size_t len = 0;
    assert(cr3_synth_build(&opts, NULL, NULL, &buf, &len) == 0);

    mem_io_ctx_t mctx = {buf, len, 0};
    cr3_io_t io = {&mctx, mem_read, mem_seek, mem_size};
    cr3_info_t info;

    cr3_err_t err = cr3_parse_header(&io, &info);
    assert(err == CR3_ERR_UNSUPPORTED_CRAW);
    free(buf);
    printf("[PASS] test_craw_rejected (even when lossless preview exists)\n");
}

static void test_bad_inputs(void)
{
    cr3_info_t info;
    assert(cr3_parse_header(NULL, &info) == CR3_ERR_ARG);

    uint8_t garbage[32] = {0};
    mem_io_ctx_t mctx = {garbage, sizeof(garbage), 0};
    cr3_io_t io = {&mctx, mem_read, mem_seek, mem_size};
    assert(cr3_parse_header(&io, &info) == CR3_ERR_FORMAT);
    printf("[PASS] test_bad_inputs\n");
}

int main(void)
{
    test_lossless_parse();
    test_craw_rejected();
    test_bad_inputs();
    return 0;
}
