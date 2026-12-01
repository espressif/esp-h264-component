/*
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* `buffer` is NULL, `len` < 8, or the finished NAL does not fit in `len`.
 * The buffer contents are then undefined. A fit returns the full bit count. */
#define ESP_H264_NAL_LEN_TOO_SMALL  (-1)

/**
 * @brief  Configure sequence parameter set (SPS)
 *
 * @param  buffer  The address is to save network abstract layer(NAL) header + SPS
 * @param  len     The length of `buffer`
 * @param  height  Height of picture
 * @param  width   Width of picture
 * @param  fps     Frame per second
 *
 * @return
 *       - Bit length of the SPS
 *       - ESP_H264_NAL_LEN_TOO_SMALL  If `len` cannot hold the SPS
 */
int esp_h264_enc_set_sps(uint8_t *buffer, uint16_t len, uint16_t height, uint16_t width, uint8_t fps);

/**
 * @brief  Configure picture parameter set (PPS)
 *
 * @param  buffer  The address is to save network abstract layer(NAL) header + PPS
 * @param  len     The length of `buffer`
 * @param  qp      Quantizer parameter(QP)
 * @param  db_ena  The de-blocking filter is enable or not. true  enable false  disable
 *
 * @return
 *       - Bit length of the PPS
 *       - ESP_H264_NAL_LEN_TOO_SMALL  If `len` cannot hold the PPS
 */
int esp_h264_enc_set_pps(uint8_t *buffer, uint16_t len, uint8_t qp, bool db_ena);

/**
 * @brief  Set the slice header
 *
 * @param  buffer     The address is to save network abstract layer(NAL) header  + slice header
 * @param  len        The length of `buffer`
 * @param  is_iframe  Intra frame or not, true: it is intra frame, false: it isn't intra frame.
 * @param  frame_num  The number of frame
 * @param  qp_delta   The delta quantization parameter(QP) is between currently QP and initial QP
 * @param  db_ena     The de-blocking filter is enable or not, true: enable, false: disable
 *
 * @return
 *       - Bit length of the slice header
 *       - ESP_H264_NAL_LEN_TOO_SMALL  If `len` cannot hold the slice header and one picture byte
 */
int esp_h264_enc_hw_set_slice(uint8_t *buffer, uint32_t len, bool is_iframe, uint32_t frame_num, int8_t qp_delta, bool db_ena);

#ifdef __cplusplus
}
#endif
