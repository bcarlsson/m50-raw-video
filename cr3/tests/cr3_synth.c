/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * cr3_synth.c - Host-only synthetic Canon .CR3 builder & CRX level-0 test encoder.
 */

#include "cr3_synth.h"
#include <stdlib.h>
#include <string.h>

static const uint32_t S_J[32] = {
    0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
    4, 4, 5, 5, 6, 6, 7, 7, 8, 9, 10, 11, 12, 13, 14, 15
};
static const uint32_t S_JS[32] = {
    1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 8, 8, 8, 8,
    16, 16, 32, 32, 64, 64, 128, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768
};

static void put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xffu);
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)((v >> 16) & 0xffu);
    p[2] = (uint8_t)((v >> 8) & 0xffu);
    p[3] = (uint8_t)(v & 0xffu);
}

static void put_be64(uint8_t *p, uint64_t v)
{
    put_be32(p, (uint32_t)(v >> 32));
    put_be32(p + 4, (uint32_t)(v & 0xffffffffu));
}

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)(v >> 8);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)(v >> 24);
}

static size_t append_box(uint8_t *dst, size_t off, const char type[4],
                         const void *payload, size_t len)
{
    put_be32(dst + off, (uint32_t)(8u + len));
    memcpy(dst + off + 4, type, 4);
    if (len > 0u && payload)
        memcpy(dst + off + 8, payload, len);
    return off + 8u + len;
}

typedef struct bw {
    uint8_t *buf;
    size_t cap;
    size_t pos;
    uint32_t cur;
    int bits;
} bw_t;

static void bw_put(bw_t *b, uint32_t val, int nbits)
{
    for (int i = nbits - 1; i >= 0; i--) {
        b->cur = (b->cur << 1) | ((val >> i) & 1u);
        b->bits++;
        if (b->bits == 8) {
            if (b->pos < b->cap)
                b->buf[b->pos] = (uint8_t)b->cur;
            b->pos++;
            b->cur = 0;
            b->bits = 0;
        }
    }
}

static size_t bw_flush(bw_t *b)
{
    if (b->bits > 0) {
        if (b->pos < b->cap)
            b->buf[b->pos] = (uint8_t)(b->cur << (8 - b->bits));
        b->pos++;
        b->cur = 0;
        b->bits = 0;
    }
    return b->pos;
}

static uint32_t i32_to_zigzag(int32_t v)
{
    return (v >= 0) ? ((uint32_t)v << 1) : (((uint32_t)(-v) << 1) - 1u);
}

static int32_t zigzag_to_i32(uint32_t code)
{
    uint32_t u = (code >> 1) ^ (0u - (code & 1u));
    return (int32_t)u;
}

static void bw_golomb(bw_t *b, uint32_t code, int32_t k)
{
    uint32_t q = code >> k;
    if (q >= 41u) {
        for (uint32_t i = 0; i < 41u; i++) bw_put(b, 0, 1);
        bw_put(b, 1, 1);
        bw_put(b, code, 21);
    } else {
        for (uint32_t i = 0; i < q; i++) bw_put(b, 0, 1);
        bw_put(b, 1, 1);
        if (k > 0)
            bw_put(b, code & ((1u << k) - 1u), k);
    }
}

static int32_t enc_predict_k(int32_t prev_k, uint32_t code, int32_t max_val)
{
    int32_t nk = prev_k - (code < (1u << prev_k >> 1) ? 1 : 0) +
                 ((code >> prev_k) > 2u ? 1 : 0) +
                 ((code >> prev_k) > 5u ? 1 : 0);
    if (max_val > 0 && nk > max_val)
        return max_val;
    return nk;
}

static int32_t abs32(int32_t v) { return v < 0 ? -v : v; }

static void emit_run(bw_t *bw, int32_t *s_param, int32_t run_len, int32_t rem_len)
{
    /* run_len must satisfy 1 <= run_len <= rem_len */
    bw_put(bw, 1, 1);
    int32_t n_syms = 1;
    while (n_syms < run_len) {
        int32_t step = (int32_t)S_JS[*s_param];
        if (n_syms + step <= run_len) {
            bw_put(bw, 1, 1);
            n_syms += step;
            if (*s_param < 31)
                (*s_param)++;
            if (n_syms == rem_len)
                return;
        } else if (run_len == rem_len) {
            /* Decoder breaks out before ++s_param when n_syms > rem_len. */
            bw_put(bw, 1, 1);
            return;
        } else {
            break;
        }
    }
    if (n_syms < rem_len) {
        bw_put(bw, 0, 1);
        if (S_J[*s_param])
            bw_put(bw, (uint32_t)(run_len - n_syms), (int)S_J[*s_param]);
        if (*s_param > 0)
            (*s_param)--;
    }
}

static size_t encode_plane(const int32_t *in_plane, int32_t *out_recon,
                           int32_t w, int32_t h,
                           int supports_partial, int rounded_bits, int use_runs,
                           uint8_t *out, size_t cap)
{
    bw_t bw;
    bw.buf = out;
    bw.cap = cap;
    bw.pos = 0;
    bw.cur = 0;
    bw.bits = 0;

    int32_t *buf = calloc((size_t)(w + 2) * 3u, sizeof(int32_t));
    int32_t *line0_buf = buf;
    int32_t *line1_buf = buf + (w + 2);
    int32_t *line2_buf = buf + 2 * (w + 2);

    int32_t k_param = 0;
    int32_t s_param = 0;
    int32_t rmask = rounded_bits > 0 ? (1 << (rounded_bits - 1)) : 0;

    for (int32_t y = 0; y < h; y++) {
        int32_t *line0 = (y & 1) ? line1_buf : line0_buf;
        int32_t *line1 = (y & 1) ? line0_buf : line1_buf;
        int32_t *line2 = line2_buf;

        if (!supports_partial) {
            if (y == 0) {
                line0[0] = 0;
                line1[0] = 0;
                for (int32_t x = 0; x < w; x++) {
                    int32_t target = in_plane[x];
                    if (x < w - 1 && line1[x] == 0) {
                        if (use_runs && target == 0) {
                            int32_t r = 1;
                            while (x + r < w && in_plane[x + r] == 0) r++;
                            emit_run(&bw, &s_param, r, w - x);
                            for (int32_t j = 0; j < r; j++) {
                                line2[x + j] = 0;
                                line1[x + 1 + j] = 0;
                                if (out_recon) out_recon[x + j] = 0;
                            }
                            x += r;
                            if (x >= w) break;
                            target = in_plane[x];
                            uint32_t code = i32_to_zigzag(target);
                            /* Decoder adds 1 before zigzag_to_i32 when following a run */
                            if (code > 0) code -= 1u;
                            bw_golomb(&bw, code, k_param);
                            k_param = enc_predict_k(k_param, code, 15);
                            line1[x + 1] = zigzag_to_i32(code + 1u);
                            line2[x] = k_param;
                            if (out_recon) out_recon[x] = line1[x + 1];
                            continue;
                        }
                        bw_put(&bw, 0, 1);
                        /* After 0 bit in decode_top_line_noref, decoder computes zigzag(code + 1).
                           Note: 0 cannot be represented as zigzag(code + 1) unless escaped, so encode target=1 if target==0 without runs. */
                        int32_t eff = (target == 0) ? 1 : target;
                        uint32_t code = i32_to_zigzag(eff) - 1u;
                        bw_golomb(&bw, code, k_param);
                        k_param = enc_predict_k(k_param, code, 15);
                        line1[x + 1] = eff;
                    } else {
                        uint32_t code = i32_to_zigzag(target);
                        bw_golomb(&bw, code, k_param);
                        k_param = enc_predict_k(k_param, code, 15);
                        line1[x + 1] = target;
                    }
                    line2[x] = k_param;
                    if (out_recon) out_recon[x] = line1[x + 1];
                }
                line1[w + 1] = 0;
            } else {
                for (int32_t x = 0; x < w; x++) {
                    int32_t target = in_plane[y * w + x];
                    if (x < w - 1 && (line0[x + 2] | line0[x + 1] | line1[x]) == 0) {
                        if (use_runs && target == 0) {
                            int32_t r = 1;
                            while (x + r < w && in_plane[y * w + x + r] == 0) r++;
                            emit_run(&bw, &s_param, r, w - x);
                            for (int32_t j = 0; j < r; j++) {
                                line1[x + 1 + j] = 0;
                                line2[x + j] = 0;
                                if (out_recon) out_recon[y * w + x + j] = 0;
                            }
                            x += r;
                            if (x >= w) break;
                            target = in_plane[y * w + x];
                            int32_t eff = (target == 0) ? 1 : target;
                            uint32_t code = i32_to_zigzag(eff) - 1u;
                            bw_golomb(&bw, code, k_param);
                            if (x == w - 1) {
                                k_param = enc_predict_k(k_param, code, 15);
                            } else {
                                k_param = enc_predict_k(k_param, code, 0);
                                if (line2[x + 1] - k_param <= 1) {
                                    if (k_param >= 15) k_param = 15;
                                } else {
                                    k_param++;
                                }
                            }
                            line1[x + 1] = eff;
                            line2[x] = k_param;
                            if (out_recon) out_recon[y * w + x] = eff;
                            continue;
                        }
                        bw_put(&bw, 0, 1);
                        int32_t eff = (target == 0) ? 1 : target;
                        uint32_t code = i32_to_zigzag(eff) - 1u;
                        bw_golomb(&bw, code, k_param);
                        if (x == w - 1) {
                            k_param = enc_predict_k(k_param, code, 15);
                        } else {
                            k_param = enc_predict_k(k_param, code, 0);
                            if (line2[x + 1] - k_param <= 1) {
                                if (k_param >= 15) k_param = 15;
                            } else {
                                k_param++;
                            }
                        }
                        line1[x + 1] = eff;
                        line2[x] = k_param;
                        if (out_recon) out_recon[y * w + x] = eff;
                    } else {
                        uint32_t code = i32_to_zigzag(target);
                        bw_golomb(&bw, code, k_param);
                        if (x == w - 1) {
                            k_param = enc_predict_k(k_param, code, 15);
                        } else {
                            k_param = enc_predict_k(k_param, code, 0);
                            if (line2[x + 1] - k_param <= 1) {
                                if (k_param >= 15) k_param = 15;
                            } else {
                                k_param++;
                            }
                        }
                        line1[x + 1] = target;
                        line2[x] = k_param;
                        if (out_recon) out_recon[y * w + x] = target;
                    }
                }
                line1[w + 1] = 0;
            }
        } else if (rounded_bits > 0) {
            /* supports_partial=1, rounded_bits > 0 */
            int32_t rshift = rounded_bits;
            if (y == 0) {
                line1[0] = 0;
                for (int32_t x = 0; x < w; x++) {
                    int32_t target = in_plane[x];
                    int32_t pred;
                    if (x < w - 1) {
                        if (abs32(line1[x]) > rmask) {
                            pred = line1[x];
                        } else {
                            if (use_runs && target == line1[x]) {
                                int32_t r = 1;
                                while (x + r < w && in_plane[x + r] == line1[x]) r++;
                                emit_run(&bw, &s_param, r, w - x);
                                for (int32_t j = 0; j < r; j++) {
                                    line1[x + 1 + j] = line1[x];
                                    if (out_recon) out_recon[x + j] = line1[x];
                                }
                                x += r;
                                if (x >= w) break;
                                target = in_plane[x];
                            } else {
                                bw_put(&bw, 0, 1);
                            }
                            pred = 0;
                        }
                    } else {
                        pred = 0;
                    }
                    int32_t diff = target - pred;
                    int32_t q = (diff >= 0) ? ((diff + rmask) / (2 * rmask)) : -((-diff + rmask) / (2 * rmask));
                    uint32_t code = i32_to_zigzag(q);
                    bw_golomb(&bw, code, k_param);
                    k_param = enc_predict_k(k_param, code, 15);
                    int32_t rec = pred + 2 * rmask * q + (q < 0 ? -1 : 0);
                    line1[x + 1] = rec;
                    if (out_recon) out_recon[x] = rec;
                }
                line1[w + 1] = line1[w] + 1;
            } else {
                line0[0] = line0[1];
                line1[0] = line0[1];
                int32_t value_reached = 0;
                for (int32_t x = 0; x < w; x++) {
                    int32_t target = in_plane[y * w + x];
                    int32_t pred;
                    int do_code = (x < w - 1);
                    if (x == w - 1) {
                        int32_t d = line0[x + 1] - line0[x];
                        int32_t s[4] = {d + line1[x], d + line1[x], line1[x], line0[x + 1]};
                        pred = s[(((line0[x] < line1[x]) ^ (d < 0)) << 1) + ((line1[x] < line0[x + 1]) ^ (d < 0))];
                    } else if (abs32(line0[x + 2] - line0[x + 1]) > rmask) {
                        int32_t d = line0[x + 1] - line0[x];
                        int32_t s[4] = {d + line1[x], d + line1[x], line1[x], line0[x + 1]};
                        pred = s[(((line0[x] < line1[x]) ^ (d < 0)) << 1) + ((line1[x] < line0[x + 1]) ^ (d < 0))];
                        value_reached = 1;
                    } else if (value_reached || abs32(line0[x] - line1[x]) > rmask) {
                        int32_t d = line0[x + 1] - line0[x];
                        int32_t s[4] = {d + line1[x], d + line1[x], line1[x], line0[x + 1]};
                        pred = s[(((line0[x] < line1[x]) ^ (d < 0)) << 1) + ((line1[x] < line0[x + 1]) ^ (d < 0))];
                        value_reached = 0;
                    } else {
                        if (use_runs && target == line1[x]) {
                            int32_t r = 1;
                            while (x + r < w && in_plane[y * w + x + r] == line1[x]) r++;
                            emit_run(&bw, &s_param, r, w - x);
                            for (int32_t j = 0; j < r; j++) {
                                line1[x + 1 + j] = line1[x];
                                if (out_recon) out_recon[y * w + x + j] = line1[x];
                            }
                            x += r;
                            if (x >= w) break;
                            target = in_plane[y * w + x];
                            do_code = (x < w - 1);
                            pred = line0[x + 1];
                            if (x < w - 1)
                                value_reached = abs32(line0[x + 2] - line0[x + 1]) > rmask;
                        } else {
                            bw_put(&bw, 0, 1);
                            pred = line0[x + 1];
                            if (x < w - 1)
                                value_reached = abs32(line0[x + 2] - line0[x + 1]) > rmask;
                        }
                    }

                    int32_t diff = target - pred;
                    int32_t q = (diff >= 0) ? ((diff + rmask) / (2 * rmask)) : -((-diff + rmask) / (2 * rmask));
                    uint32_t code = i32_to_zigzag(q);
                    bw_golomb(&bw, code, k_param);
                    int32_t rec = pred + 2 * rmask * q + (q < 0 ? -1 : 0);
                    line1[x + 1] = rec;
                    if (out_recon) out_recon[y * w + x] = rec;

                    if (do_code) {
                        int32_t d;
                        if (line0[x + 2] > line0[x + 1])
                            d = (line0[x + 2] - line0[x + 1] + rmask - 1) >> rshift;
                        else
                            d = -((line0[x + 1] - line0[x + 2] + rmask) >> rshift);
                        k_param = enc_predict_k(k_param, (code + 2u * (uint32_t)abs32(d)) >> 1, 15);
                    } else {
                        k_param = enc_predict_k(k_param, code, 15);
                    }
                }
                line1[w + 1] = line1[w] + 1;
            }
        } else {
            /* Standard supports_partial=1, rounded_bits=0 */
            if (y == 0) {
                line1[0] = 0;
                for (int32_t x = 0; x < w; x++) {
                    int32_t target = in_plane[x];
                    int32_t pred;
                    if (x < w - 1 && line1[x] == 0) {
                        if (use_runs && target == 0) {
                            int32_t r = 1;
                            while (x + r < w && in_plane[x + r] == 0) r++;
                            emit_run(&bw, &s_param, r, w - x);
                            for (int32_t j = 0; j < r; j++) {
                                line1[x + 1 + j] = 0;
                                if (out_recon) out_recon[x + j] = 0;
                            }
                            x += r;
                            if (x >= w) break;
                            target = in_plane[x];
                            pred = 0;
                        } else {
                            bw_put(&bw, 0, 1);
                            pred = 0;
                        }
                    } else {
                        pred = line1[x];
                    }
                    int32_t err = target - pred;
                    uint32_t code = i32_to_zigzag(err);
                    bw_golomb(&bw, code, k_param);
                    k_param = enc_predict_k(k_param, code, 15);
                    line1[x + 1] = target;
                    if (out_recon) out_recon[x] = target;
                }
                line1[w + 1] = line1[w] + 1;
            } else {
                line1[0] = line0[1];
                for (int32_t x = 0; x < w; x++) {
                    int32_t target = in_plane[y * w + x];
                    int not_eol = (x < w - 1);
                    int32_t pred;
                    if (not_eol && line1[x] == line0[x + 1] && line1[x] == line0[x + 2]) {
                        if (use_runs && target == line1[x]) {
                            int32_t r = 1;
                            while (x + r < w && in_plane[y * w + x + r] == line1[x]) r++;
                            emit_run(&bw, &s_param, r, w - x);
                            for (int32_t j = 0; j < r; j++) {
                                line1[x + 1 + j] = line1[x];
                                if (out_recon) out_recon[y * w + x + j] = line1[x];
                            }
                            x += r;
                            if (x >= w) break;
                            target = in_plane[y * w + x];
                            not_eol = (x < w - 1);
                            pred = line0[x + 1];
                        } else {
                            bw_put(&bw, 0, 1);
                            pred = line0[x + 1];
                        }
                    } else {
                        int32_t d = line0[x + 1] - line0[x];
                        int32_t s[4] = {d + line1[x], d + line1[x], line1[x], line0[x + 1]};
                        pred = s[(((line0[x] < line1[x]) ^ (d < 0)) << 1) + ((line1[x] < line0[x + 1]) ^ (d < 0))];
                    }
                    int32_t err = target - pred;
                    uint32_t code = i32_to_zigzag(err);
                    bw_golomb(&bw, code, k_param);
                    line1[x + 1] = target;
                    if (out_recon) out_recon[y * w + x] = target;

                    uint32_t k_code = code;
                    if (not_eol) {
                        int32_t nd = (line0[x + 2] - line0[x + 1]) * 2;
                        k_code = (code + (uint32_t)(nd < 0 ? -nd : nd)) >> 1;
                    }
                    k_param = enc_predict_k(k_param, k_code, 15);
                }
                line1[w + 1] = line1[w] + 1;
            }
        }
    }

    free(buf);
    return bw_flush(&bw);
}

static size_t build_cmt1_le(uint8_t *buf)
{
    memcpy(buf, "II*\0", 4);
    put_le32(buf + 4, 8);
    put_le16(buf + 8, 2);
    put_le16(buf + 10, 0x0110);
    put_le16(buf + 12, 2);
    put_le32(buf + 14, 14);
    put_le32(buf + 18, 38);
    put_le16(buf + 22, 0x0112);
    put_le16(buf + 24, 3);
    put_le32(buf + 26, 1);
    put_le16(buf + 30, 6);
    put_le16(buf + 32, 0);
    put_le32(buf + 34, 0);
    memcpy(buf + 38, "Canon EOS M50\0", 14);
    return 52;
}

static size_t build_cmt2_le(uint8_t *buf)
{
    memcpy(buf, "II*\0", 4);
    put_le32(buf + 4, 8);
    put_le16(buf + 8, 2);
    put_le16(buf + 10, 0x8827);         /* ISO 400, SHORT inline */
    put_le16(buf + 12, 3);
    put_le32(buf + 14, 1);
    put_le16(buf + 18, 400);
    put_le16(buf + 20, 0);
    put_le16(buf + 22, 0x9003);
    put_le16(buf + 24, 2);
    put_le32(buf + 26, 20);
    put_le32(buf + 30, 38);
    put_le32(buf + 34, 0);
    memcpy(buf + 38, "2026:12:19 22:30:00\0", 20);
    return 58;
}

static size_t build_makernotes_ifd(const cr3_synth_opts_t *opts, int include_sensor_info,
                                   int include_color_data, uint8_t *buf)
{
    uint16_t count = (uint16_t)((include_sensor_info ? 1 : 0) + (include_color_data ? 1 : 0));
    memcpy(buf, "II*\0", 4);
    put_le32(buf + 4, 8);
    put_le16(buf + 8, count);
    size_t entry_off = 10;
    size_t data_off = 8u + 2u + (size_t)count * 12u + 4u;

    if (include_sensor_info) {
        put_le16(buf + entry_off + 0, 0x00E0);
        put_le16(buf + entry_off + 2, 3);
        put_le32(buf + entry_off + 4, 13);
        put_le32(buf + entry_off + 8, (uint32_t)data_off);
        entry_off += 12;

        uint16_t si[13] = {0};
        si[5] = 120; si[6] = 80; si[7] = 6119; si[8] = 4079; si[9] = 96; si[11] = 24;
        for (int i = 0; i < 13; i++)
            put_le16(buf + data_off + (size_t)i * 2u, si[i]);
        data_off += 26;
    }

    if (include_color_data) {
        put_le16(buf + entry_off + 0, 0x4001);
        put_le16(buf + entry_off + 2, 3);
        put_le32(buf + entry_off + 4, 1820);
        put_le32(buf + entry_off + 8, (uint32_t)data_off);
        entry_off += 12;

        uint16_t wb0 = opts->wb_rggb[1] ? opts->wb_rggb[0] : 2150u;
        uint16_t wb1 = opts->wb_rggb[1] ? opts->wb_rggb[1] : 1024u;
        uint16_t wb2 = opts->wb_rggb[1] ? opts->wb_rggb[2] : 1024u;
        uint16_t wb3 = opts->wb_rggb[1] ? opts->wb_rggb[3] : 1650u;
        uint16_t blk0 = opts->black_rggb[0] ? opts->black_rggb[0] : 2048u;
        uint16_t blk1 = opts->black_rggb[0] ? opts->black_rggb[1] : 2049u;
        uint16_t blk2 = opts->black_rggb[0] ? opts->black_rggb[2] : 2049u;
        uint16_t blk3 = opts->black_rggb[0] ? opts->black_rggb[3] : 2050u;
        uint16_t nw = opts->normal_white ? opts->normal_white : 13600u;
        uint16_t sw = opts->specular_white ? opts->specular_white : 14800u;

        memset(buf + data_off, 0, 1820u * 2u);
        put_le16(buf + data_off + 0, 16);
        put_le16(buf + data_off + (0x47u + 0u) * 2u, wb0);
        put_le16(buf + data_off + (0x47u + 1u) * 2u, wb1);
        put_le16(buf + data_off + (0x47u + 2u) * 2u, wb2);
        put_le16(buf + data_off + (0x47u + 3u) * 2u, wb3);
        put_le16(buf + data_off + (0x318u + 0u) * 2u, blk0);
        put_le16(buf + data_off + (0x318u + 1u) * 2u, blk1);
        put_le16(buf + data_off + (0x318u + 2u) * 2u, blk2);
        put_le16(buf + data_off + (0x318u + 3u) * 2u, blk3);
        put_le16(buf + data_off + (0x31cu + 0u) * 2u, nw);
        put_le16(buf + data_off + (0x31cu + 1u) * 2u, sw);
        data_off += 1820u * 2u;
    }

    put_le32(buf + entry_off, 0);
    return data_off;
}

static size_t append_craw_trak(uint8_t *fb, size_t p, uint32_t f_w, uint32_t f_h,
                               uint32_t tw, uint32_t th, uint8_t n_bits, uint8_t cfa,
                               uint8_t enc, uint8_t levels, uint32_t mdat_hdr_size,
                               uint32_t tcols, uint32_t trows, int add_cdi1,
                               uint32_t fixed_sz, uint64_t fixed_off,
                               size_t *out_stsz_pos, size_t *out_co64_pos)
{
    size_t trak_s = p; p += 8; memcpy(fb + trak_s + 4, "trak", 4);
    size_t mdia_s = p; p += 8; memcpy(fb + mdia_s + 4, "mdia", 4);
    uint8_t hdlr[12] = {0}; memcpy(hdlr + 8, "vide", 4);
    p = append_box(fb, p, "hdlr", hdlr, sizeof(hdlr));
    size_t minf_s = p; p += 8; memcpy(fb + minf_s + 4, "minf", 4);
    size_t stbl_s = p; p += 8; memcpy(fb + stbl_s + 4, "stbl", 4);

    size_t stsd_s = p; p += 8; memcpy(fb + stsd_s + 4, "stsd", 4);
    put_be32(fb + p, 0); put_be32(fb + p + 4, 1); p += 8;
    size_t craw_s = p; p += 8; memcpy(fb + craw_s + 4, "CRAW", 4);
    p += 82;

    uint8_t cmp1[85];
    memset(cmp1, 0, sizeof(cmp1));
    put_be16(cmp1 + 4, 0x0100);
    put_be32(cmp1 + 8, f_w);
    put_be32(cmp1 + 12, f_h);
    put_be32(cmp1 + 16, tw);
    put_be32(cmp1 + 20, th);
    cmp1[24] = n_bits;
    cmp1[25] = (uint8_t)((4u << 4) | (cfa & 0x0fu));
    cmp1[26] = (uint8_t)((enc << 4) | (levels & 0x0fu));
    cmp1[27] = (uint8_t)(((tcols > 1 ? 1u : 0u) << 7) | ((trows > 1 ? 1u : 0u) << 6));
    put_be32(cmp1 + 28, mdat_hdr_size);
    p = append_box(fb, p, "CMP1", cmp1, sizeof(cmp1));

    if (add_cdi1) {
        uint8_t cdi1[60];
        memset(cdi1, 0, sizeof(cdi1));
        put_be64(cdi1, 0x38);
        memcpy(cdi1 + 8, "IAD1", 4);
        put_be16(cdi1 + 52, 0);
        put_be16(cdi1 + 54, 0);
        put_be16(cdi1 + 56, (uint16_t)(f_w - 1u));
        put_be16(cdi1 + 58, (uint16_t)(f_h - 1u));
        p = append_box(fb, p, "CDI1", cdi1, sizeof(cdi1));
    }

    put_be32(fb + craw_s, (uint32_t)(p - craw_s));
    put_be32(fb + stsd_s, (uint32_t)(p - stsd_s));

    size_t stsz_pos = p;
    uint8_t stsz[16] = {0};
    put_be32(stsz + 8, 1);
    put_be32(stsz + 12, fixed_sz);
    p = append_box(fb, p, "stsz", stsz, sizeof(stsz));

    size_t co64_pos = p;
    uint8_t co64[16] = {0};
    put_be32(co64 + 4, 1);
    put_be64(co64 + 8, fixed_off);
    p = append_box(fb, p, "co64", co64, sizeof(co64));

    if (out_stsz_pos) *out_stsz_pos = stsz_pos;
    if (out_co64_pos) *out_co64_pos = co64_pos;

    put_be32(fb + stbl_s, (uint32_t)(p - stbl_s));
    put_be32(fb + minf_s, (uint32_t)(p - minf_s));
    put_be32(fb + mdia_s, (uint32_t)(p - mdia_s));
    put_be32(fb + trak_s, (uint32_t)(p - trak_s));
    return p;
}

void cr3_synth_default_opts(cr3_synth_opts_t *opts)
{
    memset(opts, 0, sizeof(*opts));
    opts->width = 112;
    opts->height = 104;
    opts->tile_width = 60;
    opts->tile_height = 56;
    opts->n_bits = 14;
    opts->cfa_layout = 0;
    opts->enc_type = 0;
    opts->image_levels = 0;
    opts->supports_partial = 1;
    opts->rounded_bits = 0;
    opts->use_runs = 0;
    opts->use_ext_hdrs = 0;
}

int cr3_synth_build(const cr3_synth_opts_t *opts,
                    const int32_t *const planes[4],
                    int32_t *const recon_planes[4],
                    uint8_t **out_buf, size_t *out_size)
{
    if (!opts || !out_buf || !out_size || opts->width < 4 || opts->height < 4)
        return -1;

    uint32_t tw_in = opts->tile_width ? opts->tile_width : opts->width;
    uint32_t th_in = opts->tile_height ? opts->tile_height : opts->height;
    uint32_t pw = opts->width / 2u, ph = opts->height / 2u;
    uint32_t tpw = tw_in / 2u, tph = th_in / 2u;
    uint32_t tcols = (pw + tpw - 1u) / tpw;
    uint32_t trows = (ph + tph - 1u) / tph;
    uint32_t n_tiles = tcols * trows;

    uint8_t **tile_blobs = NULL;
    size_t *tile_sizes = NULL;
    size_t total_payload = 0;

    if (planes) {
        tile_blobs = calloc(n_tiles * 4u, sizeof(uint8_t *));
        tile_sizes = calloc(n_tiles * 4u, sizeof(size_t));
        if (!tile_blobs || !tile_sizes) {
            free(tile_blobs);
            free(tile_sizes);
            return -1;
        }
        for (uint32_t t = 0; t < n_tiles; t++) {
            uint32_t tr = t / tcols, tc = t % tcols;
            uint32_t x0 = tc * tpw, y0 = tr * tph;
            uint32_t tw = (tc + 1u < tcols) ? tpw : (pw - x0);
            uint32_t th = (tr + 1u < trows) ? tph : (ph - y0);
            int32_t *tile_plane = malloc((size_t)tw * th * sizeof(int32_t));
            int32_t *tile_recon = recon_planes ? malloc((size_t)tw * th * sizeof(int32_t)) : NULL;
            for (uint32_t p = 0; p < 4u; p++) {
                for (uint32_t y = 0; y < th; y++)
                    memcpy(tile_plane + (size_t)y * tw,
                           planes[p] + (size_t)(y0 + y) * pw + x0,
                           tw * sizeof(int32_t));
                size_t cap = (size_t)tw * th * 6u + 512u;
                uint8_t *blob = malloc(cap);
                size_t sz = encode_plane(tile_plane, tile_recon,
                                         (int32_t)tw, (int32_t)th,
                                         opts->supports_partial, opts->rounded_bits,
                                         opts->use_runs, blob, cap);
                if (tile_recon && recon_planes[p]) {
                    for (uint32_t y = 0; y < th; y++)
                        memcpy(recon_planes[p] + (size_t)(y0 + y) * pw + x0,
                               tile_recon + (size_t)y * tw,
                               tw * sizeof(int32_t));
                }
                tile_blobs[t * 4u + p] = blob;
                tile_sizes[t * 4u + p] = sz;
                total_payload += sz;
            }
            free(tile_plane);
            free(tile_recon);
        }
    }

    uint32_t tile_hdr_bytes = opts->use_ext_hdrs ? 20u : 12u;
    uint32_t comp_hdr_bytes = 12u;
    uint32_t band_hdr_bytes = opts->use_ext_hdrs ? 20u : 12u;
    uint32_t mdat_hdr_size = n_tiles * (tile_hdr_bytes + 4u * (comp_hdr_bytes + band_hdr_bytes));

    uint8_t tmp_mn[4096];
    size_t ctmd_payload_sz = 0;
    uint8_t *ctmd_payload = NULL;
    if (opts->put_wb_in_ctmd) {
        size_t mk_len = build_makernotes_ifd(opts, 0, 1, tmp_mn);
        ctmd_payload_sz = 12u + 8u + mk_len;
        ctmd_payload = calloc(1, ctmd_payload_sz);
        put_le32(ctmd_payload + 0, (uint32_t)ctmd_payload_sz);
        put_le16(ctmd_payload + 4, 8u);
        put_le32(ctmd_payload + 12, (uint32_t)(8u + mk_len));
        put_le32(ctmd_payload + 16, 0x927Cu);
        memcpy(ctmd_payload + 20, tmp_mn, mk_len);
    }

    size_t file_cap = 16384u + mdat_hdr_size + total_payload + ctmd_payload_sz;
    uint8_t *fb = calloc(1, file_cap);
    if (!fb) {
        free(ctmd_payload);
        free(tile_blobs);
        free(tile_sizes);
        return -1;
    }

    size_t p = 0;
    const uint8_t ftyp[16] = {'c','r','x',' ', 0,0,0,0, 'c','r','x',' ', 'i','s','o','m'};
    p = append_box(fb, p, "ftyp", ftyp, sizeof(ftyp));

    size_t moov_s = p; p += 8; memcpy(fb + moov_s + 4, "moov", 4);
    size_t uuid_s = p; p += 8; memcpy(fb + uuid_s + 4, "uuid", 4);
    const uint8_t cuuid[16] = {0x85,0xc0,0xb6,0x87,0x82,0x0f,0x11,0xe0,0x81,0x11,0xf4,0xce,0x46,0x2b,0x6a,0x48};
    memcpy(fb + p, cuuid, 16); p += 16;

    uint8_t tmp_cmt[4096];
    size_t c1 = build_cmt1_le(tmp_cmt); p = append_box(fb, p, "CMT1", tmp_cmt, c1);
    size_t c2 = build_cmt2_le(tmp_cmt); p = append_box(fb, p, "CMT2", tmp_cmt, c2);
    size_t c3 = build_makernotes_ifd(opts, 1, opts->put_wb_in_ctmd ? 0 : 1, tmp_cmt);
    p = append_box(fb, p, "CMT3", tmp_cmt, c3);
    put_be32(fb + uuid_s, (uint32_t)(p - uuid_s));

    /* Track 0: JPEG preview CRAW track (should always be skipped) */
    {
        size_t t0 = p; p += 8; memcpy(fb + t0 + 4, "trak", 4);
        size_t m0 = p; p += 8; memcpy(fb + m0 + 4, "mdia", 4);
        uint8_t hv[12] = {0}; memcpy(hv + 8, "vide", 4);
        p = append_box(fb, p, "hdlr", hv, sizeof(hv));
        size_t n0 = p; p += 8; memcpy(fb + n0 + 4, "minf", 4);
        size_t s0 = p; p += 8; memcpy(fb + s0 + 4, "stbl", 4);
        size_t d0 = p; p += 8; memcpy(fb + d0 + 4, "stsd", 4);
        put_be32(fb + p + 4, 1); p += 8;
        size_t c0 = p; p += 8; memcpy(fb + c0 + 4, "CRAW", 4);
        p += 82;
        p = append_box(fb, p, "JPEG", NULL, 0);
        put_be32(fb + c0, (uint32_t)(p - c0));
        put_be32(fb + d0, (uint32_t)(p - d0));
        put_be32(fb + s0, (uint32_t)(p - s0));
        put_be32(fb + n0, (uint32_t)(p - n0));
        put_be32(fb + m0, (uint32_t)(p - m0));
        put_be32(fb + t0, (uint32_t)(p - t0));
    }

    if (opts->add_preview_track) {
        /* 1/4-res CRX preview track (should lose to full-res track below) */
        uint32_t pw2 = (opts->width / 4u) & ~1u;
        uint32_t ph2 = (opts->height / 4u) & ~1u;
        if (pw2 < 4) pw2 = 4;
        if (ph2 < 4) ph2 = 4;
        p = append_craw_trak(fb, p, pw2, ph2, pw2, ph2, opts->n_bits, opts->cfa_layout,
                             opts->enc_type, 0, 108u, 1u, 1u, 0, 1234u, 0x1000u, NULL, NULL);
    }

    /* Full-res RAW track */
    size_t stsz_pos = 0, co64_pos = 0;
    p = append_craw_trak(fb, p, opts->width, opts->height, tw_in, th_in, opts->n_bits,
                         opts->cfa_layout, opts->enc_type, opts->image_levels,
                         mdat_hdr_size, tcols, trows, 1,
                         0x01234567u, 0x800000ULL, &stsz_pos, &co64_pos);

    size_t ctmd_co64_pos = 0;
    if (opts->put_wb_in_ctmd) {
        size_t tk = p; p += 8; memcpy(fb + tk + 4, "trak", 4);
        size_t md = p; p += 8; memcpy(fb + md + 4, "mdia", 4);
        uint8_t hm[12] = {0}; memcpy(hm + 8, "meta", 4);
        p = append_box(fb, p, "hdlr", hm, sizeof(hm));
        size_t mn = p; p += 8; memcpy(fb + mn + 4, "minf", 4);
        size_t sb = p; p += 8; memcpy(fb + sb + 4, "stbl", 4);
        size_t sd = p; p += 8; memcpy(fb + sd + 4, "stsd", 4);
        put_be32(fb + p + 4, 1); p += 8;
        p = append_box(fb, p, "CTMD", NULL, 0);
        put_be32(fb + sd, (uint32_t)(p - sd));
        uint8_t sbuf[16] = {0}; put_be32(sbuf + 4, (uint32_t)ctmd_payload_sz); put_be32(sbuf + 8, 1);
        p = append_box(fb, p, "stsz", sbuf, sizeof(sbuf));
        ctmd_co64_pos = p;
        uint8_t cbuf[16] = {0}; put_be32(cbuf + 4, 1);
        p = append_box(fb, p, "co64", cbuf, sizeof(cbuf));
        put_be32(fb + sb, (uint32_t)(p - sb));
        put_be32(fb + mn, (uint32_t)(p - mn));
        put_be32(fb + md, (uint32_t)(p - md));
        put_be32(fb + tk, (uint32_t)(p - tk));
    }

    put_be32(fb + moov_s, (uint32_t)(p - moov_s));

    size_t mdat_box = p; p += 8; memcpy(fb + mdat_box + 4, "mdat", 4);
    if (planes) {
        size_t raw_start = p;
        put_be64(fb + co64_pos + 16, (uint64_t)raw_start);
        size_t hp = raw_start;
        p += mdat_hdr_size;

        for (uint32_t t = 0; t < n_tiles; t++) {
            uint32_t tile_total = 0;
            for (uint32_t k = 0; k < 4u; k++)
                tile_total += (uint32_t)tile_sizes[t * 4u + k];

            if (opts->use_ext_hdrs) {
                put_be16(fb + hp + 0, 0xFF11);
                put_be16(fb + hp + 2, 16);
                put_be32(fb + hp + 4, tile_total);
                put_be16(fb + hp + 8, (uint16_t)t);
                put_be16(fb + hp + 10, 0x4000u);
                hp += 20;
            } else {
                put_be16(fb + hp + 0, 0xFF01);
                put_be16(fb + hp + 2, 8);
                put_be32(fb + hp + 4, tile_total);
                put_be16(fb + hp + 8, (uint16_t)t);
                put_be16(fb + hp + 10, 0);
                hp += 12;
            }

            for (uint32_t k = 0; k < 4u; k++) {
                uint32_t sz = (uint32_t)tile_sizes[t * 4u + k];
                put_be16(fb + hp + 0, opts->use_ext_hdrs ? 0xFF12u : 0xFF02u);
                put_be16(fb + hp + 2, 8);
                put_be32(fb + hp + 4, sz);
                fb[hp + 8] = (uint8_t)((k << 4) |
                                       (opts->supports_partial ? 0x08u : 0u) |
                                       ((opts->rounded_bits & 3u) << 1));
                hp += 12;

                if (opts->use_ext_hdrs) {
                    put_be16(fb + hp + 0, 0xFF13);
                    put_be16(fb + hp + 2, 16);
                    put_be32(fb + hp + 4, sz);
                    hp += 20;
                } else {
                    put_be16(fb + hp + 0, 0xFF03);
                    put_be16(fb + hp + 2, 8);
                    put_be32(fb + hp + 4, sz);
                    hp += 12;
                }

                memcpy(fb + p, tile_blobs[t * 4u + k], sz);
                p += sz;
                free(tile_blobs[t * 4u + k]);
            }
        }
        free(tile_blobs);
        free(tile_sizes);
        put_be32(fb + stsz_pos + 20, (uint32_t)(p - raw_start));
    }

    if (opts->put_wb_in_ctmd) {
        put_be64(fb + ctmd_co64_pos + 16, (uint64_t)p);
        memcpy(fb + p, ctmd_payload, ctmd_payload_sz);
        p += ctmd_payload_sz;
        free(ctmd_payload);
    }

    put_be32(fb + mdat_box, (uint32_t)(p - mdat_box));
    *out_buf = fb;
    *out_size = p;
    return 0;
}
