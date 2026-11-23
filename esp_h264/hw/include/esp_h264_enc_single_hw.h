/*
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "esp_h264_enc_single.h"
#include "esp_h264_enc_param_hw.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Configuration type for hardware-based H.264 encoder
 */
typedef esp_h264_enc_cfg_t esp_h264_enc_cfg_hw_t;

/**
 * @brief  This function is used to create a new instance of the `esp_h264_enc_t` data structure,
 *         which represents a single-stream H.264 encoder in hardware
 *
 * @note  The group of pictures (GOP) will be updated in intra frame
 *
 * @param[in]   cfg      It is a pointer to the `esp_h264_enc_cfg_hw_t` structure, which contains the configuration settings for the encoder
 * @param[out]  out_enc  It is a double pointer to the `esp_h264_enc_t` structure, which will store the created encoder instance
 *
 * @note  On any error, `*out_enc` is NULL when `out_enc` itself is valid
 *
 * @return
 *       - ESP_H264_ERR_OK    Succeeded
 *       - ESP_H264_ERR_ARG   Invalid arguments passed
 *       - ESP_H264_ERR_MEM   Insufficient memory
 *       - ESP_H264_ERR_FAIL  Sleep retention acquire failed
 */
esp_h264_err_t esp_h264_enc_hw_new(const esp_h264_enc_cfg_hw_t *cfg, esp_h264_enc_handle_t *out_enc);

/**
 * @brief  Switch the input pixel format without recreating the hardware encoder
 *
 * @note  Supported on ESP32-P4 revision 3.0 and later. This call queues
 *        a format request; it does not change the active hardware settings.
 *        The next valid process call applies the latest queued format and
 *        forces IDR if the format changes. A short input buffer is rejected
 *        without consuming the request.
 * @note  Call from task context. Do not overlap this API with esp_h264_enc_process() on the same
 *        encoder. Serialize format selection, input-buffer preparation and
 *        submission using one task or a caller-owned mutex. Input frames have
 *        no format tag, so their byte length cannot distinguish formats having
 *        the same bytes per pixel. Every submitted frame must match the latest
 *        successfully requested format.
 *
 * @param[in]  enc       Encoder instance created by `esp_h264_enc_hw_new`
 * @param[in]  pic_type  New hardware-supported input pixel format
 *
 * @return
 *       - ESP_H264_ERR_OK          Succeeded
 *       - ESP_H264_ERR_ARG         Invalid encoder or unsupported pixel format
 *       - ESP_H264_ERR_UNSUPPORTED Hardware revision does not support format switching
 */
esp_h264_err_t esp_h264_enc_hw_set_input_format(esp_h264_enc_handle_t enc,
        esp_h264_raw_format_t pic_type);

/**
 * @brief  This function returns a pointer to the hardware-encoded parameter structure associated with the given `esp_h264_enc_t` encoder
 *
 * @param[in]   enc        The encoder instance that is from `esp_h264_enc_hw_new`
 * @param[out]  out_param  The parameter set handle
 *
 * @return
 *       - ESP_H264_ERR_OK   Succeeded
 *       - ESP_H264_ERR_ARG  Invalid arguments passed
 */
esp_h264_err_t esp_h264_enc_hw_get_param_hd(esp_h264_enc_handle_t enc, esp_h264_enc_param_hw_handle_t *out_param);

#ifdef __cplusplus
}
#endif
