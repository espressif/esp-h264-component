/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "esp_h264_gray_patch.h"

/* Slice header matches esp_h264_enc_hw_set_slice(): 8-bit frame_num, deblock present. */
#define GRAY_FRAME_NUM_BITS 8

typedef struct {
    const uint8_t *data;
    uint32_t bit_count;
    uint32_t pos;
} br_t;

static int br_bit(br_t *br)
{
    if (br->pos >= br->bit_count) {
        return -1;
    }
    uint32_t pos = br->pos++;
    return (br->data[pos >> 3] >> (7 - (pos & 7))) & 1;
}

static uint32_t br_u(br_t *br, uint8_t count)
{
    uint32_t value = 0;
    if (count > 31) {
        return UINT32_MAX;
    }
    for (uint8_t i = 0; i < count; ++i) {
        int bit = br_bit(br);
        if (bit < 0) {
            return UINT32_MAX;
        }
        value = (value << 1) | (uint32_t)bit;
    }
    return value;
}

static uint32_t br_ue(br_t *br)
{
    int zeros = 0;
    int bit = br_bit(br);
    while (bit == 0) {
        zeros++;
        if (zeros > 16) {
            return UINT32_MAX;
        }
        bit = br_bit(br);
    }
    if (bit < 0) {
        return UINT32_MAX;
    }
    if (zeros == 0) {
        return 0;
    }
    uint32_t info = br_u(br, (uint8_t)zeros);
    if (info == UINT32_MAX) {
        return UINT32_MAX;
    }
    return ((1u << zeros) - 1u) + info;
}

static int32_t br_se(br_t *br)
{
    uint32_t code = br_ue(br);
    if (code == UINT32_MAX) {
        return INT32_MIN;
    }
    if (code & 1u) {
        return (int32_t)((code + 1u) >> 1);
    }
    return -(int32_t)(code >> 1);
}

/* coeff_token: [nC group 0/1/2][trailingOnes][totalCoeff] = {length, code}. */
static const uint8_t ct_len[3][4][17] = {
    {
        {1, 6, 8, 9, 10, 11, 13, 13, 13, 14, 14, 15, 15, 16, 16, 16, 16},
        {0, 2, 6, 8, 9, 10, 11, 13, 13, 14, 14, 15, 15, 15, 16, 16, 16},
        {0, 0, 3, 7, 8, 9, 10, 11, 13, 13, 14, 14, 15, 15, 16, 16, 16},
        {0, 0, 0, 5, 6, 7, 8, 9, 10, 11, 13, 14, 14, 15, 15, 16, 16},
    },
    {
        {2, 6, 6, 7, 8, 8, 9, 11, 11, 12, 12, 12, 13, 13, 13, 14, 14},
        {0, 2, 5, 6, 6, 7, 8, 9, 11, 11, 12, 12, 13, 13, 14, 14, 14},
        {0, 0, 3, 6, 6, 7, 8, 9, 11, 11, 12, 12, 13, 13, 13, 14, 14},
        {0, 0, 0, 4, 4, 5, 6, 6, 7, 9, 11, 11, 12, 13, 13, 13, 14},
    },
    {
        {4, 6, 6, 6, 7, 7, 7, 7, 8, 8, 9, 9, 9, 10, 10, 10, 10},
        {0, 4, 5, 5, 5, 5, 6, 6, 7, 8, 8, 9, 9, 9, 10, 10, 10},
        {0, 0, 4, 5, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 10},
        {0, 0, 0, 4, 4, 4, 4, 4, 5, 6, 7, 8, 8, 9, 10, 10, 10},
    },
};

static const uint8_t ct_code[3][4][17] = {
    {
        {1, 5, 7, 7, 7, 7, 15, 11, 8, 15, 11, 15, 11, 15, 11, 7, 4},
        {0, 1, 4, 6, 6, 6, 6, 14, 10, 14, 10, 14, 10, 1, 14, 10, 6},
        {0, 0, 1, 5, 5, 5, 5, 5, 13, 9, 13, 9, 13, 9, 13, 9, 5},
        {0, 0, 0, 3, 3, 4, 4, 4, 4, 4, 12, 12, 8, 12, 8, 12, 8},
    },
    {
        {3, 11, 7, 7, 7, 4, 7, 15, 11, 15, 11, 8, 15, 11, 7, 9, 7},
        {0, 2, 7, 10, 6, 6, 6, 6, 14, 10, 14, 10, 14, 10, 11, 8, 6},
        {0, 0, 3, 9, 5, 5, 5, 5, 13, 9, 13, 9, 13, 9, 6, 10, 5},
        {0, 0, 0, 5, 4, 6, 8, 4, 4, 4, 12, 8, 12, 12, 8, 1, 4},
    },
    {
        {15, 15, 11, 8, 15, 11, 9, 8, 15, 11, 15, 11, 8, 13, 9, 5, 1},
        {0, 14, 15, 12, 10, 8, 14, 10, 14, 14, 10, 14, 10, 7, 12, 8, 4},
        {0, 0, 13, 14, 11, 9, 13, 9, 13, 10, 13, 9, 13, 9, 11, 7, 3},
        {0, 0, 0, 12, 11, 10, 9, 8, 13, 12, 12, 12, 8, 12, 10, 6, 2},
    },
};

/* total_zeros for MaxNumCoeff 15 or 16. Row is totalCoeff-1, column is zeros. */
static const uint8_t tz_len[15][16] = {
    {1, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 9},
    {3, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 6, 6, 6, 6, 0},
    {4, 3, 3, 3, 4, 4, 3, 3, 4, 5, 5, 6, 5, 6, 0, 0},
    {5, 3, 4, 4, 3, 3, 3, 4, 3, 4, 5, 5, 5, 0, 0, 0},
    {4, 4, 4, 3, 3, 3, 3, 3, 4, 5, 4, 5, 0, 0, 0, 0},
    {6, 5, 3, 3, 3, 3, 3, 3, 4, 3, 6, 0, 0, 0, 0, 0},
    {6, 5, 3, 3, 3, 2, 3, 4, 3, 6, 0, 0, 0, 0, 0, 0},
    {6, 4, 5, 3, 2, 2, 3, 3, 6, 0, 0, 0, 0, 0, 0, 0},
    {6, 6, 4, 2, 2, 3, 2, 5, 0, 0, 0, 0, 0, 0, 0, 0},
    {5, 5, 3, 2, 2, 2, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {4, 4, 3, 3, 1, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {4, 4, 2, 1, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {3, 3, 1, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {2, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
};

static const uint8_t tz_code[15][16] = {
    {1, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 1},
    {7, 6, 5, 4, 3, 5, 4, 3, 2, 3, 2, 3, 2, 1, 0, 0},
    {5, 7, 6, 5, 4, 3, 4, 3, 2, 3, 2, 1, 1, 0, 0, 0},
    {3, 7, 5, 4, 6, 5, 4, 3, 3, 2, 2, 1, 0, 0, 0, 0},
    {5, 4, 3, 7, 6, 5, 4, 3, 2, 1, 1, 0, 0, 0, 0, 0},
    {1, 1, 7, 6, 5, 4, 3, 2, 1, 1, 0, 0, 0, 0, 0, 0},
    {1, 1, 5, 4, 3, 3, 2, 1, 1, 0, 0, 0, 0, 0, 0, 0},
    {1, 1, 1, 3, 3, 2, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0},
    {1, 0, 1, 3, 2, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0},
    {1, 0, 1, 3, 2, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {0, 1, 1, 2, 1, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {0, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
};

static const uint8_t cbp_intra[48] = {
    47, 31, 15, 0, 23, 27, 29, 30, 7, 11, 13, 14, 39, 43, 45, 46,
    16, 3, 5, 10, 12, 19, 21, 26, 28, 35, 37, 42, 44, 1, 2, 4,
    8, 17, 18, 20, 24, 6, 9, 22, 25, 32, 33, 34, 36, 40, 38, 41,
};

static const uint8_t blk_x[16] = {0, 1, 0, 1, 2, 3, 2, 3, 0, 1, 0, 1, 2, 3, 2, 3};
static const uint8_t blk_y[16] = {0, 0, 1, 1, 0, 0, 1, 1, 2, 2, 3, 3, 2, 2, 3, 3};

static bool ct_decode(br_t *br, int nc, int *total, int *trailing)
{
    if (nc >= 8) {
        /* 6-bit FLC. Code 3 is the empty block. Every other code is
         * ((totalCoeff - 1) << 2) | trailingOnes. Codes 2 and 7 are unused. */
        uint32_t code = br_u(br, 6);
        if (code == UINT32_MAX || code == 2 || code == 7) {
            return false;
        }
        if (code == 3) {
            *total = 0;
            *trailing = 0;
            return true;
        }
        *trailing = (int)(code & 3u);
        *total = (int)(code >> 2) + 1;
        return *total <= 16 && *trailing <= *total;
    }
    int tab = nc < 2 ? 0 : (nc < 4 ? 1 : 2);
    uint32_t acc = 0;
    for (int len = 1; len <= 16; ++len) {
        int bit = br_bit(br);
        if (bit < 0) {
            return false;
        }
        acc = (acc << 1) | (uint32_t)bit;
        for (int t1 = 0; t1 < 4; ++t1) {
            for (int tc = 0; tc <= 16; ++tc) {
                if (ct_len[tab][t1][tc] == len && ct_code[tab][t1][tc] == acc && t1 <= tc) {
                    *total = tc;
                    *trailing = t1;
                    return true;
                }
            }
        }
    }
    return false;
}

static bool skip_level(br_t *br, int *suffix_len, bool first_adjust)
{
    int prefix = 0;
    int bit = br_bit(br);
    while (bit == 0) {
        prefix++;
        if (prefix > 20) {
            return false;
        }
        bit = br_bit(br);
    }
    if (bit < 0) {
        return false;
    }
    int suffix_size;
    if (prefix == 14 && *suffix_len == 0) {
        suffix_size = 4;
    } else if (prefix >= 15) {
        suffix_size = prefix - 3;
    } else {
        suffix_size = *suffix_len;
    }
    uint32_t level_code = (uint32_t)((prefix < 15 ? prefix : 15) << *suffix_len);
    if (suffix_size > 0) {
        uint32_t suffix = br_u(br, (uint8_t)suffix_size);
        if (suffix == UINT32_MAX) {
            return false;
        }
        level_code += suffix;
    }
    if (prefix >= 15 && *suffix_len == 0) {
        level_code += 15;
    }
    if (prefix >= 16) {
        level_code += (1u << (prefix - 3)) - 4096u;
    }
    if (first_adjust) {
        level_code += 2;
    }
    int32_t magnitude = (int32_t)((level_code + 2u) >> 1);
    int32_t level = (level_code & 1u) ? -magnitude : magnitude;
    if (*suffix_len == 0) {
        *suffix_len = 1;
    }
    int32_t thresh = 3 << (*suffix_len - 1);
    if ((level > thresh || level < -thresh) && *suffix_len < 6) {
        (*suffix_len)++;
    }
    return true;
}

static bool tz_decode(br_t *br, int total, int *zeros)
{
    if (total < 1 || total > 15) {
        return false;
    }
    int row = total - 1;
    uint32_t acc = 0;
    for (int len = 1; len <= 9; ++len) {
        int bit = br_bit(br);
        if (bit < 0) {
            return false;
        }
        acc = (acc << 1) | (uint32_t)bit;
        for (int z = 0; z < 16; ++z) {
            if (tz_len[row][z] == len && tz_code[row][z] == acc) {
                *zeros = z;
                return true;
            }
        }
    }
    return false;
}

static bool run_before(br_t *br, int zeros_left, int *run)
{
    if (zeros_left <= 0) {
        return false;
    }
    if (zeros_left == 1) {
        int bit = br_bit(br);
        if (bit < 0) {
            return false;
        }
        *run = bit ? 0 : 1;
        return true;
    }
    if (zeros_left == 2) {
        int b0 = br_bit(br);
        if (b0 < 0) {
            return false;
        }
        if (b0 == 1) {
            *run = 0;
            return true;
        }
        int b1 = br_bit(br);
        if (b1 < 0) {
            return false;
        }
        *run = b1 ? 1 : 2;
        return true;
    }
    if (zeros_left == 3) {
        uint32_t code = br_u(br, 2);
        if (code == UINT32_MAX) {
            return false;
        }
        *run = (int)(3u - code);
        return true;
    }
    if (zeros_left == 4) {
        int b0 = br_bit(br);
        int b1 = br_bit(br);
        if (b0 < 0 || b1 < 0) {
            return false;
        }
        if (b0 == 1) {
            *run = b1 ? 0 : 1;
            return true;
        }
        if (b1 == 1) {
            *run = 2;
            return true;
        }
        int b2 = br_bit(br);
        if (b2 < 0) {
            return false;
        }
        *run = b2 ? 3 : 4;
        return true;
    }
    if (zeros_left == 5) {
        int b0 = br_bit(br);
        int b1 = br_bit(br);
        if (b0 < 0 || b1 < 0) {
            return false;
        }
        if ((b0 << 1 | b1) == 0x3) {
            *run = 0;
            return true;
        }
        if ((b0 << 1 | b1) == 0x2) {
            *run = 1;
            return true;
        }
        int b2 = br_bit(br);
        if (b2 < 0) {
            return false;
        }
        uint32_t code = ((uint32_t)b0 << 2) | ((uint32_t)b1 << 1) | (uint32_t)b2;
        if (code == 0x3) {
            *run = 2;
        } else if (code == 0x2) {
            *run = 3;
        } else if (code == 0x1) {
            *run = 4;
        } else if (code == 0x0) {
            *run = 5;
        } else {
            return false;
        }
        return true;
    }
    if (zeros_left == 6) {
        int b0 = br_bit(br);
        int b1 = br_bit(br);
        if (b0 < 0 || b1 < 0) {
            return false;
        }
        if (b0 == 1 && b1 == 1) {
            *run = 0;
            return true;
        }
        int b2 = br_bit(br);
        if (b2 < 0) {
            return false;
        }
        uint32_t code = ((uint32_t)b0 << 2) | ((uint32_t)b1 << 1) | (uint32_t)b2;
        if (code == 0x0) {
            *run = 1;
        } else if (code == 0x1) {
            *run = 2;
        } else if (code == 0x3) {
            *run = 3;
        } else if (code == 0x2) {
            *run = 4;
        } else if (code == 0x5) {
            *run = 5;
        } else if (code == 0x4) {
            *run = 6;
        } else {
            return false;
        }
        return true;
    }
    uint32_t code = br_u(br, 3);
    if (code == UINT32_MAX) {
        return false;
    }
    if (code != 0) {
        *run = (int)(7u - code);
        return true;
    }
    int extra = 0;
    int bit = br_bit(br);
    while (bit == 0) {
        extra++;
        if (extra > 7) {
            return false;
        }
        bit = br_bit(br);
    }
    if (bit < 0) {
        return false;
    }
    *run = 7 + extra;
    return *run <= 14;
}

static bool skip_block(br_t *br, int max_coeff, int nc, int *out_total)
{
    int total = 0;
    int trailing = 0;
    if (!ct_decode(br, nc, &total, &trailing)) {
        return false;
    }
    if (out_total) {
        *out_total = total;
    }
    if (trailing > 0 && br_u(br, (uint8_t)trailing) == UINT32_MAX) {
        return false;
    }
    int suffix_len = (total > 10 && trailing < 3) ? 1 : 0;
    for (int i = trailing; i < total; ++i) {
        if (!skip_level(br, &suffix_len, i == trailing && trailing < 3)) {
            return false;
        }
    }
    if (total == 0 || total >= max_coeff) {
        return total <= max_coeff;
    }
    int zeros = 0;
    if (!tz_decode(br, total, &zeros)) {
        return false;
    }
    if (zeros > max_coeff - total) {
        return false;
    }
    int left = zeros;
    for (int i = 0; i < total - 1 && left > 0; ++i) {
        int run = 0;
        if (!run_before(br, left, &run) || run > left) {
            return false;
        }
        left -= run;
    }
    return true;
}

static int nc_of(int blk, const int *coeff)
{
    int x = blk_x[blk];
    int y = blk_y[blk];
    int na = -1;
    int nb = -1;
    for (int i = 0; i < blk; ++i) {
        if (blk_x[i] == x - 1 && blk_y[i] == y) {
            na = coeff[i];
        }
        if (blk_x[i] == x && blk_y[i] == y - 1) {
            nb = coeff[i];
        }
    }
    if (na >= 0 && nb >= 0) {
        return (na + nb + 1) >> 1;
    }
    if (na >= 0) {
        return na;
    }
    if (nb >= 0) {
        return nb;
    }
    return 0;
}

static uint32_t read_bits(const uint8_t *data, uint32_t bit_count, uint32_t bit_pos, uint8_t count)
{
    br_t br = {.data = data, .bit_count = bit_count, .pos = bit_pos};
    return br_u(&br, count);
}

/* coeff_token for nC == -1. [totalCoeff][trailingOnes] = {code, length}. */
static const uint8_t cdc_ct[5][4][2] = {
    {{1, 2}, {0, 0}, {0, 0}, {0, 0}},
    {{7, 6}, {1, 1}, {0, 0}, {0, 0}},
    {{4, 6}, {6, 6}, {1, 3}, {0, 0}},
    {{3, 6}, {3, 7}, {2, 7}, {5, 6}},
    {{2, 6}, {3, 8}, {2, 8}, {0, 7}},
};

/* total_zeros for a 2x2 chroma DC block. [totalCoeff][zeros] = {code, length}. */
static const uint8_t cdc_tz[4][4][2] = {
    {{0, 0}, {0, 0}, {0, 0}, {0, 0}},
    {{1, 1}, {1, 2}, {1, 3}, {0, 3}},
    {{1, 1}, {1, 2}, {0, 2}, {0, 0}},
    {{1, 1}, {0, 1}, {0, 0}, {0, 0}},
};

static bool cdc_token(br_t *br, int *total, int *trailing)
{
    uint32_t acc = 0;
    for (int len = 1; len <= 8; ++len) {
        int bit = br_bit(br);
        if (bit < 0) {
            return false;
        }
        acc = (acc << 1) | (uint32_t)bit;
        for (int tc = 0; tc <= 4; ++tc) {
            for (int t1 = 0; t1 <= tc && t1 < 4; ++t1) {
                if (cdc_ct[tc][t1][1] == len && cdc_ct[tc][t1][0] == acc) {
                    *total = tc;
                    *trailing = t1;
                    return true;
                }
            }
        }
    }
    return false;
}

static bool cdc_zeros(br_t *br, int total, int *zeros)
{
    if (total < 1 || total > 3) {
        return false;
    }
    int limit = 4 - total;
    uint32_t acc = 0;
    for (int len = 1; len <= 3; ++len) {
        int bit = br_bit(br);
        if (bit < 0) {
            return false;
        }
        acc = (acc << 1) | (uint32_t)bit;
        for (int z = 0; z <= limit; ++z) {
            if (cdc_tz[total][z][1] == len && cdc_tz[total][z][0] == acc) {
                *zeros = z;
                return true;
            }
        }
    }
    return false;
}

/* Walk one chroma DC block. A constant 128 block is usually one DC level, not the single trailing-one form. */
static bool skip_chroma_dc(br_t *br)
{
    int total = 0;
    int trailing = 0;
    if (!cdc_token(br, &total, &trailing)) {
        return false;
    }
    if (total == 0) {
        return true;
    }
    if (trailing > 0 && br_u(br, (uint8_t)trailing) == UINT32_MAX) {
        return false;
    }
    int suffix_len = 0;
    for (int i = trailing; i < total; ++i) {
        if (!skip_level(br, &suffix_len, i == trailing && trailing < 3)) {
            return false;
        }
    }
    if (total >= 4) {
        return true;
    }
    int zeros = 0;
    if (!cdc_zeros(br, total, &zeros)) {
        return false;
    }
    int left = zeros;
    for (int i = 0; i < total - 1 && left > 0; ++i) {
        int run = 0;
        if (!run_before(br, left, &run) || run > left) {
            return false;
        }
        left -= run;
    }
    return true;
}

static bool parse_slice_header(br_t *br, bool idr, bool *intra_slice)
{
    if (br_ue(br) != 0) {
        return false;
    }
    uint32_t slice_type = br_ue(br);
    if (slice_type == UINT32_MAX) {
        return false;
    }
    uint32_t kind = slice_type % 5u;
    if (kind != 0 && kind != 2) {
        return false;
    }
    *intra_slice = kind == 2;
    if (br_ue(br) == UINT32_MAX) {
        return false;
    }
    if (br_u(br, GRAY_FRAME_NUM_BITS) == UINT32_MAX) {
        return false;
    }
    if (idr && br_ue(br) == UINT32_MAX) {
        return false;
    }
    if (!*intra_slice) {
        uint32_t override = br_u(br, 1);
        if (override == UINT32_MAX) {
            return false;
        }
        if (override && br_ue(br) == UINT32_MAX) {
            return false;
        }
        uint32_t modify = br_u(br, 1);
        if (modify == UINT32_MAX || modify != 0) {
            return false;
        }
    }
    if (idr) {
        if (br_u(br, 2) == UINT32_MAX) {
            return false;
        }
    } else if (br_u(br, 1) != 0) {
        return false;
    }
    if (br_se(br) == INT32_MIN) {
        return false;
    }
    uint32_t disable = br_ue(br);
    if (disable == UINT32_MAX) {
        return false;
    }
    if (disable != 1 && (br_se(br) == INT32_MIN || br_se(br) == INT32_MIN)) {
        return false;
    }
    return true;
}

static int intra16_cbp(uint32_t type_index)
{
    /* H.264 tables 7-11 and 7-13 group the 24 types by luma AC,
     * then chroma CBP, then one of four prediction modes. */
    enum {
        PRED_MODES = 4,
        CHROMA_PATTERNS = 3,
        TYPES_PER_LUMA_PATTERN = PRED_MODES * CHROMA_PATTERNS,
        LUMA_AC_BLOCKS = 0x0f,
        CHROMA_CBP_SHIFT = 4,
    };
    int luma = type_index >= TYPES_PER_LUMA_PATTERN ? LUMA_AC_BLOCKS : 0;
    int chroma = (type_index / PRED_MODES) % CHROMA_PATTERNS;
    return luma | (chroma << CHROMA_CBP_SHIFT);
}

/* 1: patch pair_start..pair_end, 0: MB0 needs no patch, -1: syntax error. */
static int locate_mb0_chroma(const uint8_t *rbsp, uint32_t rbsp_len, bool idr,
                             uint32_t *pair_start, uint32_t *pair_end)
{
    br_t br = {.data = rbsp, .bit_count = rbsp_len * 8, .pos = 0};
    bool intra_slice = false;
    if (!parse_slice_header(&br, idr, &intra_slice)) {
        /* Cannot determine whether MB0 needs neutralization. */
        return -1;
    }
    bool i16 = false;
    int cbp = 0;
    if (!intra_slice) {
        uint32_t skip = br_ue(&br);
        if (skip == UINT32_MAX) {
            return -1;
        }
        if (skip > 0) {
            return 0;
        }
        uint32_t mb_type = br_ue(&br);
        if (mb_type == UINT32_MAX || mb_type > 30) {
            return -1;
        }
        if (mb_type <= 4) {
            return 0;
        }
        if (mb_type == 30) {
            return -1;
        }
        if (mb_type == 5) {
            i16 = false;
        } else {
            i16 = true;
            cbp = intra16_cbp(mb_type - 6);
        }
    } else {
        uint32_t mb_type = br_ue(&br);
        if (mb_type == UINT32_MAX || mb_type > 25) {
            return -1;
        }
        if (mb_type == 25) {
            return -1;
        }
        if (mb_type == 0) {
            i16 = false;
        } else {
            i16 = true;
            cbp = intra16_cbp(mb_type - 1);
        }
    }
    if (!i16) {
        for (int i = 0; i < 16; ++i) {
            int flag = br_bit(&br);
            if (flag < 0) {
                return -1;
            }
            if (flag == 0 && br_u(&br, 3) == UINT32_MAX) {
                return -1;
            }
        }
        if (br_ue(&br) > 3) {
            return -1;
        }
        uint32_t code = br_ue(&br);
        if (code > 47) {
            return -1;
        }
        cbp = cbp_intra[code];
    } else if (br_ue(&br) > 3) {
        return -1;
    }
    if (i16 || (cbp & 15) || (cbp >> 4)) {
        if (br_se(&br) == INT32_MIN) {
            return -1;
        }
    }
    int stored[16] = {0};
    if (i16 && !skip_block(&br, 16, 0, NULL)) {
        return -1;
    }
    for (int i = 0; i < 16; ++i) {
        if ((cbp & (1 << (i >> 2))) == 0) {
            continue;
        }
        int total = 0;
        if (!skip_block(&br, i16 ? 15 : 16, nc_of(i, stored), &total)) {
            return -1;
        }
        stored[i] = total;
    }
    if ((cbp >> 4) == 0) {
        return 0;
    }
    uint32_t start = br.pos;
    if (!skip_chroma_dc(&br) || !skip_chroma_dc(&br)) {
        return -1;
    }
    *pair_start = start;
    *pair_end = br.pos;
    return 1;
}

/* Bit length up to and including rbsp_stop_one_bit so left-shifting across a
 * byte boundary never leaves a trailing 0x00 byte in the RBSP. */
static uint32_t rbsp_active_bits(const uint8_t *src, uint32_t src_len, uint32_t min_bits)
{
    uint32_t bytes = src_len;
    while (bytes > 0 && src[bytes - 1] == 0) {
        bytes--;
    }
    if (bytes == 0) {
        return min_bits;
    }
    uint8_t last = src[bytes - 1];
    uint8_t trailing_zeros = 0;
    while ((last & 1u) == 0) {
        last >>= 1;
        trailing_zeros++;
    }
    uint32_t active = bytes * 8 - trailing_zeros;
    return active > min_bits ? active : min_bits;
}

static esp_h264_err_t patch_rbsp_fast(const uint8_t *src, uint32_t src_len,
                                      uint8_t *dst, uint32_t dst_capacity,
                                      uint32_t pair_start, uint32_t pair_end,
                                      uint32_t *dst_len)
{
    uint32_t removed = pair_end - pair_start;
    /* Two chroma DC tokens occupy at least four bits. The forward
     * in-place copy must never expand the RBSP. */
    if (removed < 4) {
        return ESP_H264_ERR_FAIL;
    }
    uint32_t source_bits = rbsp_active_bits(src, src_len, pair_end);
    uint32_t out_bits = source_bits - removed + 4;
    uint32_t required = (out_bits + 7) >> 3;
    if (required > dst_capacity) {
        return ESP_H264_ERR_OVERFLOW;
    }
    uint32_t out = pair_start >> 3;
    memmove(dst, src, out);
    uint8_t acc_bits = pair_start & 7;
    uint16_t acc = acc_bits ? (uint16_t)(src[out] >> (8 - acc_bits)) : 0;
    acc = (uint16_t)((acc << 4) | 5);
    acc_bits += 4;
    if (acc_bits >= 8) {
        dst[out++] = (uint8_t)(acc >> (acc_bits - 8));
        acc_bits -= 8;
        acc &= acc_bits ? (uint16_t)((1u << acc_bits) - 1u) : 0;
    }
    uint32_t source_bit = pair_end;
    if (acc_bits) {
        uint8_t needed = (uint8_t)(8 - acc_bits);
        uint32_t available = source_bit < source_bits ? source_bits - source_bit : 0;
        uint8_t take = needed < available ? needed : (uint8_t)available;
        uint32_t value = 0;
        if (take) {
            value = read_bits(src, source_bits, source_bit, take);
            if (value == UINT32_MAX) {
                return ESP_H264_ERR_FAIL;
            }
            source_bit += take;
            value <<= (uint8_t)(needed - take);
        }
        dst[out++] = (uint8_t)((acc << needed) | value);
    }
    uint8_t bit_offset = source_bit & 7;
    while (source_bits - source_bit >= 8) {
        uint32_t byte = source_bit >> 3;
        uint16_t pair = (uint16_t)(src[byte] << 8);
        if (byte + 1 < src_len) {
            pair |= src[byte + 1];
        }
        dst[out++] = (uint8_t)(pair >> (8 - bit_offset));
        source_bit += 8;
    }
    uint8_t remaining = (uint8_t)(source_bits - source_bit);
    if (remaining) {
        uint32_t value = read_bits(src, source_bits, source_bit, remaining);
        if (value == UINT32_MAX) {
            return ESP_H264_ERR_FAIL;
        }
        dst[out++] = (uint8_t)(value << (8 - remaining));
    }
    if (out != required) {
        return ESP_H264_ERR_FAIL;
    }
    *dst_len = out;
    return ESP_H264_ERR_OK;
}

static esp_h264_err_t insert_emulation_prevention(uint8_t *data, uint32_t capacity,
        uint32_t *length)
{
    uint32_t insertions = 0;
    uint8_t zeros = 0;
    for (uint32_t i = 0; i < *length; ++i) {
        uint8_t value = data[i];
        if (zeros >= 2 && value <= 3) {
            insertions++;
            zeros = 0;
        }
        zeros = value == 0 ? (uint8_t)(zeros + 1) : 0;
    }
    if (*length > capacity || insertions > capacity - *length) {
        return ESP_H264_ERR_OVERFLOW;
    }
    if (insertions == 0) {
        return ESP_H264_ERR_OK;
    }
    memmove(data + insertions, data, *length);
    uint32_t read = insertions;
    uint32_t write = 0;
    uint32_t end = read + *length;
    zeros = 0;
    while (read < end) {
        uint8_t value = data[read++];
        if (zeros >= 2 && value <= 3) {
            data[write++] = 3;
            zeros = 0;
        }
        data[write++] = value;
        zeros = value == 0 ? (uint8_t)(zeros + 1) : 0;
    }
    *length = write;
    return ESP_H264_ERR_OK;
}

static void strip_emulation_prevention(uint8_t *src, uint32_t src_len, uint32_t *rbsp_len)
{
    uint32_t out = 0;
    uint8_t zeros = 0;
    for (uint32_t i = 0; i < src_len; ++i) {
        uint8_t value = src[i];
        if (zeros >= 2 && value == 3) {
            zeros = 0;
            continue;
        }
        src[out++] = value;
        zeros = (value == 0) ? (uint8_t)(zeros < 2 ? zeros + 1 : 2) : 0;
    }
    *rbsp_len = out;
}

static esp_h264_err_t patch_slice_payload(uint8_t *src, uint32_t src_len,
        uint8_t *dst, uint32_t dst_capacity, bool idr, uint32_t *dst_len)
{
    uint32_t rbsp_len = 0;
    strip_emulation_prevention(src, src_len, &rbsp_len);
    if (dst != src) {
        if (rbsp_len > dst_capacity) {
            return ESP_H264_ERR_OVERFLOW;
        }
        memmove(dst, src, rbsp_len);
        src = dst;
    }
    uint32_t pair_start = 0;
    uint32_t pair_end = 0;
    int located = locate_mb0_chroma(src, rbsp_len, idr, &pair_start, &pair_end);
    if (located < 0) {
        return ESP_H264_ERR_FAIL;
    }
    esp_h264_err_t ret;
    if (located == 0) {
        *dst_len = rbsp_len;
        ret = ESP_H264_ERR_OK;
    } else {
        ret = patch_rbsp_fast(src, rbsp_len, dst, dst_capacity, pair_start, pair_end, dst_len);
    }
    if (ret != ESP_H264_ERR_OK) {
        return ret;
    }
    return insert_emulation_prevention(dst, dst_capacity, dst_len);
}

static uint32_t find_start_code(const uint8_t *data, uint32_t len, uint32_t from, uint8_t *start_len)
{
    for (uint32_t i = from; i <= len && len - i >= 3; ++i) {
        if (data[i] != 0 || data[i + 1] != 0) {
            continue;
        }
        if (data[i + 2] == 1) {
            *start_len = 3;
            return i;
        }
        if (len - i >= 4 && data[i + 2] == 0 && data[i + 3] == 1) {
            *start_len = 4;
            return i;
        }
    }
    return len;
}

esp_h264_err_t esp_h264_gray_patch_frame(uint8_t *data, uint32_t src_len,
        uint32_t capacity, uint32_t *dst_len)
{
    if (!dst_len) {
        return ESP_H264_ERR_ARG;
    }
    *dst_len = 0;
    if (!data || src_len > capacity) {
        return ESP_H264_ERR_ARG;
    }
    /* The unprocessed bytes always start at pos in the current access unit.
     * Restore the parked tail immediately after each patch so no stale NAL
     * offsets survive a change in payload length. */
    uint32_t pos = 0;
    while (pos < src_len) {
        uint8_t start_len = 0;
        uint32_t start = find_start_code(data, src_len, pos, &start_len);
        if (start == src_len) {
            break;
        }
        uint32_t nal_header = start + start_len;
        if (nal_header >= src_len) {
            return ESP_H264_ERR_FAIL;
        }
        uint32_t payload_at = nal_header + 1;
        uint8_t next_start_len = 0;
        uint32_t nal_end = find_start_code(data, src_len, payload_at, &next_start_len);
        uint8_t nal_type = data[nal_header] & 0x1f;
        if (nal_type != 1 && nal_type != 5) {
            pos = nal_end;
            continue;
        }
        uint32_t payload_len = nal_end - payload_at;
        /* The bit reader uses uint32_t bit offsets. Leave room for byte
         * rounding and the four replacement bits without integer wrap. */
        if (payload_len > (UINT32_MAX - 7) / 8) {
            return ESP_H264_ERR_OVERFLOW;
        }
        uint32_t tail_len = src_len - nal_end;
        uint32_t tail_at = capacity - tail_len;
        /* src_len <= capacity implies payload_at <= nal_end <= tail_at.
         * The tail move cannot overwrite the current payload. */
        if (tail_len && tail_at != nal_end) {
            memmove(data + tail_at, data + nal_end, tail_len);
        }
        uint32_t patched_len = 0;
        esp_h264_err_t ret = patch_slice_payload(data + payload_at, payload_len,
                             data + payload_at, tail_at - payload_at,
                             nal_type == 5, &patched_len);
        if (ret != ESP_H264_ERR_OK) {
            return ret;
        }
        pos = payload_at + patched_len;
        if (tail_len) {
            memmove(data + pos, data + tail_at, tail_len);
        }
        src_len = pos + tail_len;
    }
    *dst_len = src_len;
    return ESP_H264_ERR_OK;
}
