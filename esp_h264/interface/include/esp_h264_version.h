/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define ESP_H264_VERSION "1.5.2"

/**
 *  Features:
 *     - H264 hardware encoder
 *            - Support baseline profile (max frame size is 36864 macro-block)
 *            - Support a variety of widths in range [80, 1920] and heights in range [80, 2032]
 *            - Support quality first rate control
 *            - Support YUV420 UYVY BGR888 RGB565_LE VUY raw data
 *            - Support dynamic changes about bit rate, frame rate, GOP, QP, etc.
 *            - Support single and dual stream encoder
 *            - Support de-blocking filter, ROI, MV function
 *            - Support forcing the next frame to IDR via `esp_h264_enc_force_idr` without changing the configured GOP
 *            - Support SPS and PPS encoding
 *     software encoder
 *            - Support baseline profile (max frame size is 36864 macro-block)
 *            - Support a variety of widths and heights greater than 16
 *            - Support quality first rate control
 *            - Support YUYV and IYUV raw data
 *            - Support dynamic changes about bit rate, frame rate
 *            - Support more than one slice per frame
 *            - Support SPS and PPS encoding
 *     software decoder
 *            - Support baseline profile (max frame size is 36864 macro-block)
 *            - Support a variety of widths and heights
 *            - Support long term reference (LTR) frames
 *            - Support memory management control operation (MMCO)
 *            - Support reference picture list modification
 *            - Support multiple reference frames when specified in sequence parameter set (SPS)
 *            - Support IYUV output
 *  Release Notes:
 *     v1.0.0:
 *     - Add h264 encoder and decoder support
 *     v1.0.1:
 *     - Changed the IDF dependencies from >= 5.3 to >= 4.4
 *     - Fixed the decoder without updating PTS and DTS
 *     v1.2.0:
 *     - Added hardware encoder support for multiple pixel formats(UYVY BGR888 BGR565_BE VUY) on ESP32-P4(>=3.0.0):
 *     - Added hardware version detection macro `ESP_H264_HW_IS_SUPPORTED_PIC_TYPE`
 *     - Added `ESP_H264_GET_BPP_BY_PIC_TYPE` macro to determine the number of bits per pixel for a given picture type
 *     - Added support for ESP32P4 V3 hardware versions
 *     v1.3.0:
 *     - Corrected pixel format name from BGR565_BE to RGB565_LE in documentation comments and public header files
 *     v1.3.5:
 *     - Fixed hardware encoder (P4) encoding failure when flash encryption is enabled and accessing PSRAM
 *     v1.3.6:
 *     - Supported IDF6.0
 *     - Supported ESP32-S31
 *     - Fixed excessive internal buffer allocation in the decoder
 *     v1.3.7:
 *     - Signaled frame rate in HW encoder SPS via VUI `timing_info` (`num_units_in_tick`, `time_scale`, `fixed_frame_rate_flag`), so fps can be recovered as `time_scale / (2 * num_units_in_tick)`
 *     - Added `esp_h264_aligned_malloc` and `esp_h264_malloc_prefer` for non-zeroing allocation
 *     - Used malloc for large HW encoder reference and deblocking buffers to reduce `new` latency
 *     - Added `esp_h264_enc_force_idr` to force the next encoded frame to be an IDR (HW), without changing the configured GOP
 *     - Fixed `CLIP3` argument order in HW rate control so `eqp` is clamped to [-5, 5] correctly
 *     - Fixed spelling and grammar in public headers and README
 *     v1.3.8:
 *     - Fixed HW-generated NAL conformance and SPS/PPS generation
 *     - Improved HW encoder overflow recovery and error handling
 *     - Fixed HW rate control and dual-stream force-IDR handling
 *     - Made HW force-IDR requests non-blocking
 *     - Added Chinese documentation and component registry metadata
 *     v1.4.0:
 *     - Added ESP32-S31 PIE assembly-optimized library support
 *     - Added ESP32-P4 prebuilt library support for two chip revisions
 *     - Allocated the HW deblocking buffer from non-encrypted PSRAM when supported
 *     v1.4.1:
 *     - Fixed SW encoder YUV cache allocating 16 frames instead of one 16-byte-aligned I420 buffer
 *     v1.5.0:
 *     - Added ESP32-P4 dual-stream PPA, dual-generator, single-stream ROI, and one-by-one dual encode support
 *     - Added ESP32-P4 hardware encoder light-sleep REGDMA retention
 *     - Fixed IDF 6.0 flash-encryption compatibility, HW DMA buffer validation, and dual-encoder allocation cleanup
 *     - Fixed HW encoder cache alignment, output overflow recovery, and dual force-IDR handling
 *     - Fixed HW rate-control bounds and `none_roi_delta_qp` sign extension
 *     - Fixed software decoder recovery after a corrupted slice header could dereference an empty DPB output entry
 *     v1.5.1:
 *     - Fixed a Store Fault in H.264 NAL unit parsing caused by modifying read-only buffers
 *     - Fixed a bus hang during H.264 module reset by ensuring all DMA channels are idle before reset
 *     v1.5.2:
 *     - Added GREY hardware encoding and runtime input-format switching on ESP32-P4
 *     - Updated software codec libraries and improved encoder and decoder regression coverage
 */

/**
 * @brief  Get H.264 version string
 *
 * @return
 *       - ESP_H264_VERSION
 */
const char *esp_h264_get_version(void);

#ifdef __cplusplus
}
#endif
