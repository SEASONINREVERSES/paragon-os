/* ============================================================================
 * Paragon OS M72 — Clean MIT XZ (.xz) + LZMA2/LZMA Stream Decoder
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Self-contained C11 implementation of the public XZ file format specification
 * (v1.0.4) and LZMA2/LZMA range decoder with strict decompression-bomb bounds.
 * Zero external DLL dependencies (compiles on host Linux & MinGW-w64).
 * ============================================================================ */
#include "paragon_archive.h"

#include <stdlib.h>
#include <string.h>

/* ---- CRC32 (IEEE 802.3) ---- */
static uint32_t xz_crc32(const uint8_t *buf, size_t len) {
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint32_t)buf[i];
        for (int b = 0; b < 8; ++b) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int read_vli(const uint8_t *src, size_t len, size_t *pos, uint64_t *out) {
    uint64_t val = 0;
    unsigned shift = 0;
    for (int i = 0; i < 9; ++i) {
        if (*pos >= len) return -1;
        uint8_t b = src[(*pos)++];
        val |= (uint64_t)(b & 0x7FU) << shift;
        if ((b & 0x80U) == 0) {
            *out = val;
            return 0;
        }
        shift += 7;
    }
    return -1;
}

/* ---- LZMA Range Decoder ---- */
#define LZMA_NUM_POS_BITS_MAX  4
#define LZMA_NUM_STATES        12
#define LZMA_NUM_LEN_TO_POS    4
#define LZMA_ALIGN_BITS        4
#define LZMA_START_POS_MODEL   4
#define LZMA_END_POS_MODEL     14
#define LZMA_NUM_FULL_DIST     (1U << (LZMA_END_POS_MODEL / 2))
#define LZMA_MATCH_MIN_LEN     2

#define RC_TOP_VALUE           (1U << 24)
#define RC_BIT_MODEL_TOTAL     (1U << 11)
#define RC_MOVE_BITS           5

typedef struct {
    const uint8_t *buf;
    size_t         pos;
    size_t         end;
    uint32_t       range;
    uint32_t       code;
    int            corrupt;
} RC_DEC;

typedef struct {
    uint16_t choice;
    uint16_t choice2;
    uint16_t low[1 << LZMA_NUM_POS_BITS_MAX][8];
    uint16_t mid[1 << LZMA_NUM_POS_BITS_MAX][8];
    uint16_t high[256];
} LZMA_LEN_DEC;

typedef struct {
    uint32_t lc, lp, pb;
    uint32_t state;
    uint32_t rep0, rep1, rep2, rep3;
    uint16_t is_match[LZMA_NUM_STATES][1 << LZMA_NUM_POS_BITS_MAX];
    uint16_t is_rep[LZMA_NUM_STATES];
    uint16_t is_rep0[LZMA_NUM_STATES];
    uint16_t is_rep1[LZMA_NUM_STATES];
    uint16_t is_rep2[LZMA_NUM_STATES];
    uint16_t is_rep0_long[LZMA_NUM_STATES][1 << LZMA_NUM_POS_BITS_MAX];
    uint16_t pos_slot[LZMA_NUM_LEN_TO_POS][64];
    uint16_t pos_special[LZMA_NUM_FULL_DIST - LZMA_END_POS_MODEL];
    uint16_t pos_align[1 << LZMA_ALIGN_BITS];
    LZMA_LEN_DEC match_len;
    LZMA_LEN_DEC rep_len;
    uint16_t *lit_probs;
    size_t    lit_probs_count;
} LZMA_STATE;

static void init_probs(uint16_t *p, size_t n) {
    for (size_t i = 0; i < n; ++i) p[i] = (uint16_t)(RC_BIT_MODEL_TOTAL >> 1);
}

static void len_dec_reset(LZMA_LEN_DEC *ld) {
    ld->choice = RC_BIT_MODEL_TOTAL >> 1;
    ld->choice2 = RC_BIT_MODEL_TOTAL >> 1;
    init_probs(&ld->low[0][0], (1U << LZMA_NUM_POS_BITS_MAX) * 8U);
    init_probs(&ld->mid[0][0], (1U << LZMA_NUM_POS_BITS_MAX) * 8U);
    init_probs(ld->high, 256U);
}

static void lzma_reset_state(LZMA_STATE *st) {
    st->state = 0;
    st->rep0 = st->rep1 = st->rep2 = st->rep3 = 0;
    init_probs(&st->is_match[0][0], LZMA_NUM_STATES * (1U << LZMA_NUM_POS_BITS_MAX));
    init_probs(st->is_rep, LZMA_NUM_STATES);
    init_probs(st->is_rep0, LZMA_NUM_STATES);
    init_probs(st->is_rep1, LZMA_NUM_STATES);
    init_probs(st->is_rep2, LZMA_NUM_STATES);
    init_probs(&st->is_rep0_long[0][0], LZMA_NUM_STATES * (1U << LZMA_NUM_POS_BITS_MAX));
    init_probs(&st->pos_slot[0][0], LZMA_NUM_LEN_TO_POS * 64U);
    init_probs(st->pos_special, LZMA_NUM_FULL_DIST - LZMA_END_POS_MODEL);
    init_probs(st->pos_align, 1U << LZMA_ALIGN_BITS);
    len_dec_reset(&st->match_len);
    len_dec_reset(&st->rep_len);
    if (st->lit_probs && st->lit_probs_count > 0) {
        init_probs(st->lit_probs, st->lit_probs_count);
    }
}

static int lzma_set_props(LZMA_STATE *st, uint8_t props) {
    if (props >= 9U * 5U * 5U) return -1;
    uint32_t lc = props % 9U;
    uint32_t rem = props / 9U;
    uint32_t lp = rem % 5U;
    uint32_t pb = rem / 5U;
    if (lc + lp > 4U || pb > LZMA_NUM_POS_BITS_MAX) return -1;
    st->lc = lc;
    st->lp = lp;
    st->pb = pb;
    size_t need = (size_t)0x300U << (lc + lp);
    if (need != st->lit_probs_count) {
        uint16_t *np = (uint16_t *)malloc(need * sizeof(uint16_t));
        if (!np) return -1;
        free(st->lit_probs);
        st->lit_probs = np;
        st->lit_probs_count = need;
    }
    return 0;
}

static int rc_init(RC_DEC *rc, const uint8_t *buf, size_t len) {
    if (len < 5 || buf[0] != 0) return -1;
    rc->buf = buf;
    rc->pos = 5;
    rc->end = len;
    rc->range = 0xFFFFFFFFU;
    rc->code = ((uint32_t)buf[1] << 24) | ((uint32_t)buf[2] << 16) |
               ((uint32_t)buf[3] << 8) | (uint32_t)buf[4];
    rc->corrupt = 0;
    return 0;
}

static inline void rc_norm(RC_DEC *rc) {
    if (rc->range < RC_TOP_VALUE) {
        rc->range <<= 8;
        rc->code <<= 8;
        if (rc->pos < rc->end) {
            rc->code |= rc->buf[rc->pos++];
        } else {
            rc->corrupt = 1;
        }
    }
}

static inline unsigned rc_bit(RC_DEC *rc, uint16_t *prob) {
    uint32_t bound = (rc->range >> 11) * (*prob);
    unsigned bit;
    if (rc->code < bound) {
        rc->range = bound;
        *prob = (uint16_t)(*prob + ((RC_BIT_MODEL_TOTAL - *prob) >> RC_MOVE_BITS));
        bit = 0;
    } else {
        rc->range -= bound;
        rc->code -= bound;
        *prob = (uint16_t)(*prob - (*prob >> RC_MOVE_BITS));
        bit = 1;
    }
    rc_norm(rc);
    return bit;
}

static unsigned rc_bittree(RC_DEC *rc, uint16_t *probs, unsigned bits) {
    unsigned m = 1;
    for (unsigned i = 0; i < bits; ++i) {
        m = (m << 1) | rc_bit(rc, &probs[m]);
    }
    return m - (1U << bits);
}

static unsigned rc_bittree_rev(RC_DEC *rc, uint16_t *probs, unsigned bits) {
    unsigned m = 1;
    unsigned sym = 0;
    for (unsigned i = 0; i < bits; ++i) {
        unsigned b = rc_bit(rc, &probs[m]);
        m = (m << 1) | b;
        sym |= b << i;
    }
    return sym;
}

static uint32_t rc_direct(RC_DEC *rc, unsigned bits) {
    uint32_t res = 0;
    for (unsigned i = 0; i < bits; ++i) {
        rc->range >>= 1;
        uint32_t t = (rc->code - rc->range) >> 31;
        rc->code -= rc->range & (t - 1U);
        res = (res << 1) | (1U - t);
        rc_norm(rc);
    }
    return res;
}

static uint32_t lzma_decode_len(RC_DEC *rc, LZMA_LEN_DEC *ld, uint32_t pos_state) {
    if (rc_bit(rc, &ld->choice) == 0) {
        return rc_bittree(rc, ld->low[pos_state], 3);
    }
    if (rc_bit(rc, &ld->choice2) == 0) {
        return 8U + rc_bittree(rc, ld->mid[pos_state], 3);
    }
    return 16U + rc_bittree(rc, ld->high, 8);
}

static int out_ensure(uint8_t **buf, size_t *cap, size_t need, size_t max_out) {
    if (need > max_out) return PARAGON_ARCHIVE_ERR_SIZE_LIMIT;
    if (need <= *cap) return 0;
    size_t ncap = (*cap == 0) ? 4096U : (*cap * 2U);
    while (ncap < need) {
        if (ncap > max_out / 2U) {
            ncap = max_out;
            break;
        }
        ncap *= 2U;
    }
    if (ncap > max_out) ncap = max_out;
    uint8_t *nb = (uint8_t *)realloc(*buf, ncap);
    if (!nb) return PARAGON_ARCHIVE_ERR_NOMEM;
    *buf = nb;
    *cap = ncap;
    return 0;
}

static int lzma_decode_chunk(LZMA_STATE *st,
                             const uint8_t *comp, size_t comp_len,
                             uint32_t uncomp_len,
                             uint8_t **out_buf, size_t *out_len, size_t *out_cap,
                             size_t max_out) {
    RC_DEC rc;
    if (rc_init(&rc, comp, comp_len) != 0) return PARAGON_ARCHIVE_ERR_DECOMPRESS;

    int er = out_ensure(out_buf, out_cap, *out_len + uncomp_len, max_out);
    if (er != 0) return er;

    uint32_t pos_mask = (1U << st->pb) - 1U;
    uint32_t lp_mask = (1U << st->lp) - 1U;
    size_t target = *out_len + uncomp_len;

    while (*out_len < target) {
        if (rc.corrupt) return PARAGON_ARCHIVE_ERR_DECOMPRESS;
        uint32_t pos_state = (uint32_t)(*out_len) & pos_mask;

        if (rc_bit(&rc, &st->is_match[st->state][pos_state]) == 0) {
            /* Literal */
            uint8_t prev = (*out_len > 0) ? (*out_buf)[*out_len - 1] : 0;
            uint32_t lit_idx = (((uint32_t)(*out_len) & lp_mask) << st->lc) +
                               ((uint32_t)prev >> (8U - st->lc));
            uint16_t *probs = st->lit_probs + ((size_t)lit_idx * 0x300U);
            unsigned sym = 1;
            if (st->state >= 7U) {
                if (*out_len <= st->rep0) return PARAGON_ARCHIVE_ERR_DECOMPRESS;
                uint8_t match_byte = (*out_buf)[*out_len - st->rep0 - 1U];
                do {
                    unsigned mbit = (match_byte >> 7) & 1U;
                    match_byte <<= 1;
                    unsigned bit = rc_bit(&rc, &probs[((1U + mbit) << 8) + sym]);
                    sym = (sym << 1) | bit;
                    if (mbit != bit) break;
                } while (sym < 0x100U);
            }
            while (sym < 0x100U) {
                sym = (sym << 1) | rc_bit(&rc, &probs[sym]);
            }
            (*out_buf)[(*out_len)++] = (uint8_t)(sym - 0x100U);
            if (st->state < 4U) st->state = 0;
            else if (st->state < 10U) st->state -= 3U;
            else st->state -= 6U;
        } else {
            /* Match or Rep */
            uint32_t len;
            if (rc_bit(&rc, &st->is_rep[st->state]) == 1) {
                if (rc_bit(&rc, &st->is_rep0[st->state]) == 0) {
                    if (rc_bit(&rc, &st->is_rep0_long[st->state][pos_state]) == 0) {
                        /* ShortRep */
                        if (*out_len <= st->rep0) return PARAGON_ARCHIVE_ERR_DECOMPRESS;
                        uint8_t b = (*out_buf)[*out_len - st->rep0 - 1U]; (*out_buf)[(*out_len)++] = b;
                        st->state = (st->state < 7U) ? 9U : 11U;
                        continue;
                    }
                } else {
                    uint32_t dist;
                    if (rc_bit(&rc, &st->is_rep1[st->state]) == 0) {
                        dist = st->rep1;
                    } else {
                        if (rc_bit(&rc, &st->is_rep2[st->state]) == 0) {
                            dist = st->rep2;
                        } else {
                            dist = st->rep3;
                            st->rep3 = st->rep2;
                        }
                        st->rep2 = st->rep1;
                    }
                    st->rep1 = st->rep0;
                    st->rep0 = dist;
                }
                len = LZMA_MATCH_MIN_LEN + lzma_decode_len(&rc, &st->rep_len, pos_state);
                st->state = (st->state < 7U) ? 8U : 11U;
            } else {
                st->rep3 = st->rep2;
                st->rep2 = st->rep1;
                st->rep1 = st->rep0;
                len = LZMA_MATCH_MIN_LEN + lzma_decode_len(&rc, &st->match_len, pos_state);
                st->state = (st->state < 7U) ? 7U : 10U;
                uint32_t len_state = (len - LZMA_MATCH_MIN_LEN < LZMA_NUM_LEN_TO_POS)
                                     ? (len - LZMA_MATCH_MIN_LEN)
                                     : (LZMA_NUM_LEN_TO_POS - 1U);
                uint32_t slot = rc_bittree(&rc, st->pos_slot[len_state], 6);
                if (slot >= LZMA_START_POS_MODEL) {
                    unsigned direct_bits = (slot >> 1) - 1U;
                    uint32_t dist = (2U | (slot & 1U)) << direct_bits;
                    if (slot < LZMA_END_POS_MODEL) {
                        dist += rc_bittree_rev(&rc, st->pos_special + dist - slot - 1U, direct_bits);
                    } else {
                        dist += rc_direct(&rc, direct_bits - LZMA_ALIGN_BITS) << LZMA_ALIGN_BITS;
                        dist += rc_bittree_rev(&rc, st->pos_align, LZMA_ALIGN_BITS);
                    }
                    st->rep0 = dist;
                } else {
                    st->rep0 = slot;
                }
            }

            if (st->rep0 >= *out_len || *out_len + len > target) {
                return PARAGON_ARCHIVE_ERR_DECOMPRESS;
            }
            for (uint32_t i = 0; i < len; ++i) {
                (*out_buf)[*out_len] = (*out_buf)[*out_len - st->rep0 - 1U];
                (*out_len)++;
            }
        }
    }

    if (rc.corrupt || rc.code != 0) {
        return PARAGON_ARCHIVE_ERR_DECOMPRESS;
    }
    return 0;
}

int paragon_xz_decompress(const uint8_t *src, size_t src_len,
                          uint8_t **out_buf, size_t *out_len,
                          size_t max_out_bytes) {
    static const uint8_t kXzMagic[6] = { 0xFD, '7', 'z', 'X', 'Z', 0x00 };
    if (!src || !out_buf || !out_len || src_len < 32) {
        return PARAGON_ARCHIVE_ERR_FORMAT;
    }
    if (memcmp(src, kXzMagic, 6) != 0) {
        return PARAGON_ARCHIVE_ERR_FORMAT;
    }
    if (src[6] != 0x00) {
        return PARAGON_ARCHIVE_ERR_FORMAT;
    }
    uint32_t hdr_crc = read_le32(src + 8);
    if (xz_crc32(src + 6, 2) != hdr_crc) {
        return PARAGON_ARCHIVE_ERR_DECOMPRESS;
    }

    uint8_t check_type = src[7] & 0x0FU;
    size_t check_size = 0;
    if (check_type == 0x00) check_size = 0;
    else if (check_type == 0x01) check_size = 4;  /* CRC32 */
    else if (check_type == 0x04) check_size = 8;  /* CRC64 */
    else if (check_type == 0x0A) check_size = 32; /* SHA-256 */
    else return PARAGON_ARCHIVE_ERR_FORMAT;

    size_t pos = 12;
    uint8_t *res_buf = NULL;
    size_t res_len = 0;
    size_t res_cap = 0;

    LZMA_STATE lz;
    memset(&lz, 0, sizeof(lz));

    int status = PARAGON_ARCHIVE_OK;

    while (pos < src_len) {
        uint8_t hdr_size_byte = src[pos];
        if (hdr_size_byte == 0x00) {
            /* Start of XZ Index -> done decoding blocks */
            break;
        }
        size_t block_hdr_size = ((size_t)hdr_size_byte + 1U) * 4U;
        if (pos + block_hdr_size > src_len) {
            status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
            break;
        }
        uint32_t bh_crc = read_le32(src + pos + block_hdr_size - 4U);
        if (xz_crc32(src + pos, block_hdr_size - 4U) != bh_crc) {
            status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
            break;
        }

        size_t bp = pos + 1U;
        size_t bh_end = pos + block_hdr_size - 4U;
        uint8_t bflags = src[bp++];
        unsigned nfilters = (unsigned)(bflags & 0x03U) + 1U;
        if (nfilters != 1U) {
            /* Only standard single LZMA2 filter blocks supported */
            status = PARAGON_ARCHIVE_ERR_FORMAT;
            break;
        }
        if (bflags & 0x40U) {
            uint64_t comp_sz = 0;
            if (read_vli(src, bh_end, &bp, &comp_sz) != 0) {
                status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
                break;
            }
        }
        if (bflags & 0x80U) {
            uint64_t uncomp_sz = 0;
            if (read_vli(src, bh_end, &bp, &uncomp_sz) != 0) {
                status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
                break;
            }
            if (uncomp_sz > max_out_bytes || res_len + uncomp_sz > max_out_bytes) {
                status = PARAGON_ARCHIVE_ERR_SIZE_LIMIT;
                break;
            }
        }
        uint64_t filter_id = 0, prop_size = 0;
        if (read_vli(src, bh_end, &bp, &filter_id) != 0 ||
            read_vli(src, bh_end, &bp, &prop_size) != 0 ||
            filter_id != 0x21ULL || prop_size != 1ULL || bp >= bh_end) {
            status = PARAGON_ARCHIVE_ERR_FORMAT;
            break;
        }
        bp++; /* dictionary size byte */

        pos += block_hdr_size;

        /* Decode LZMA2 chunks */
        int props_set = 0;
        size_t block_out_start = res_len;
        for (;;) {
            if (pos >= src_len) {
                status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
                break;
            }
            uint8_t ctrl = src[pos++];
            if (ctrl == 0x00) {
                break; /* End of LZMA2 payload */
            }
            if (ctrl == 0x01 || ctrl == 0x02) {
                /* Uncompressed chunk */
                if (pos + 2U > src_len) {
                    status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
                    break;
                }
                uint32_t ulen = (((uint32_t)src[pos] << 8) | src[pos + 1]) + 1U;
                pos += 2U;
                if (pos + ulen > src_len) {
                    status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
                    break;
                }
                int er = out_ensure(&res_buf, &res_cap, res_len + ulen, max_out_bytes);
                if (er != 0) {
                    status = er;
                    break;
                }
                memcpy(res_buf + res_len, src + pos, ulen);
                res_len += ulen;
                pos += ulen;
                if (ctrl == 0x01) {
                    lzma_reset_state(&lz);
                }
            } else if ((ctrl & 0x80U) != 0) {
                /* LZMA compressed chunk */
                if (pos + 4U > src_len) {
                    status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
                    break;
                }
                uint32_t ulen = (((uint32_t)(ctrl & 0x1FU) << 16) |
                                 ((uint32_t)src[pos] << 8) |
                                 (uint32_t)src[pos + 1]) + 1U;
                uint32_t clen = (((uint32_t)src[pos + 2] << 8) |
                                 (uint32_t)src[pos + 3]) + 1U;
                pos += 4U;

                uint8_t reset_mode = (ctrl >> 5) & 0x03U;
                if (reset_mode >= 2U) {
                    if (pos >= src_len) {
                        status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
                        break;
                    }
                    uint8_t props = src[pos++];
                    if (lzma_set_props(&lz, props) != 0) {
                        status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
                        break;
                    }
                    props_set = 1;
                }
                if (reset_mode >= 1U) {
                    lzma_reset_state(&lz);
                }
                if (!props_set || pos + clen > src_len) {
                    status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
                    break;
                }
                int er = lzma_decode_chunk(&lz, src + pos, clen, ulen,
                                           &res_buf, &res_len, &res_cap,
                                           max_out_bytes);
                if (er != 0) {
                    status = er;
                    break;
                }
                pos += clen;
            } else {
                status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
                break;
            }
        }
        if (status != PARAGON_ARCHIVE_OK) break;

        /* Align to 4-byte boundary + verify block check if CRC32 */
        while ((pos & 3U) != 0) {
            if (pos >= src_len || src[pos] != 0) {
                status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
                break;
            }
            pos++;
        }
        if (status != PARAGON_ARCHIVE_OK) break;
        if (pos + check_size > src_len) {
            status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
            break;
        }
        if (check_type == 0x01) {
            uint32_t got = xz_crc32(res_buf + block_out_start, res_len - block_out_start);
            uint32_t exp = read_le32(src + pos);
            if (got != exp) {
                status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
                break;
            }
        }
        pos += check_size;
    }

    free(lz.lit_probs);

    if (status != PARAGON_ARCHIVE_OK) {
        free(res_buf);
        return status;
    }

    *out_buf = res_buf;
    *out_len = res_len;
    return PARAGON_ARCHIVE_OK;
}
