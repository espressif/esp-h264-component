/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdint.h>
#include "esp_h264_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Neutralize ESP32-P4 GREY chroma in an Annex-B access unit.
 *
 * IDR slices are always patched. A P slice is patched only when MB0 is coded
 * Intra, which is the only macroblock whose chroma prediction is the constant
 * 128. Inter and skipped MB0 are left unchanged.
 *
 * Re-inserting emulation-prevention bytes after the bit shift can make the
 * access unit a few bytes larger than the hardware output. The write stops at
 * `capacity` and returns ESP_H264_ERR_OVERFLOW instead of covering a later NAL.
 * On error, *dst_len is zero (when non-NULL) and the buffer may be modified.
 */
esp_h264_err_t esp_h264_gray_patch_frame(uint8_t *data, uint32_t src_len,
        uint32_t capacity, uint32_t *dst_len);

#ifdef __cplusplus
}
#endif
