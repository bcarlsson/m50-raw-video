/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * cr3_synth.h - Host-only synthetic Canon .CR3 builder & CRX level-0 test encoder.
 *
 * Shared across cr3 unit tests, the guard-page fuzzer.
 */

#ifndef CR3_SYNTH_H
#define CR3_SYNTH_H

#include <stddef.h>
#include <stdint.h>

typedef struct cr3_synth_opts {
    uint32_t width;
    uint32_t height;
    uint32_t tile_width;
    uint32_t tile_height;
    uint8_t n_bits;
    uint8_t cfa_layout;
    uint8_t enc_type;           /* 0 = raw difference, 3 = DPCM/YCoCg-like */
    uint8_t image_levels;       /* 0 = lossless, >0 = lossy C-RAW */
    uint8_t supports_partial;   /* 1 = MED/partial supported, 0 = noref */
    uint8_t rounded_bits;       /* 0 = exact lossless, 1 or 2 = rounded mode */
    uint8_t use_runs;           /* 1 = emit MELCODE run-length codes */
    uint8_t use_ext_hdrs;       /* 1 = 0xFF11/0xFF12/0xFF13 mdat headers */
    uint8_t add_preview_track;  /* 1 = prepend a smaller 4-plane CRAW preview track */
    uint8_t put_wb_in_ctmd;     /* 1 = place 0x4001 ColorData in CTMD instead of CMT3 */
    uint16_t wb_rggb[4];        /* 0 -> default {2150, 1024, 1024, 1650} */
    uint16_t black_rggb[4];     /* 0 -> default {2048, 2049, 2049, 2050} */
    uint16_t normal_white;      /* 0 -> default 13600 */
    uint16_t specular_white;    /* 0 -> default 14800 */
} cr3_synth_opts_t;

void cr3_synth_default_opts(cr3_synth_opts_t *opts);

/*
 * Builds a complete valid .CR3 buffer in malloc'd memory returned via *out_buf.
 * If planes != NULL, encodes the 4 Bayer quarter-res planes ((width/2)*(height/2)).
 * If planes == NULL, builds a minimal header-only/skeleton CR3 (useful for metadata tests).
 * If recon_planes != NULL and rounded_bits > 0, writes the exact decoded/rounded plane
 * values that CRX produces into recon_planes[0..3].
 * Caller frees *out_buf with free(). Returns 0 on success, -1 on error.
 */
int cr3_synth_build(const cr3_synth_opts_t *opts,
                    const int32_t *const planes[4],
                    int32_t *const recon_planes[4],
                    uint8_t **out_buf, size_t *out_size);

#endif /* CR3_SYNTH_H */
