/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unity.h>
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_h264_hw_enc_test.h"
#include "esp_h264_sw_enc_test.h"
#include "esp_h264_sw_dec_test.h"
#include "esp_h264_alloc.h"
#include "h264_io.h"

static int16_t res_width = 128;
static int16_t res_height = 128;

#if CONFIG_IDF_TARGET_ESP32P4

#include "../../hw/src/esp_h264_gray_patch.h"
#include "../../hw/src/h264_nal.h"
#include "../../hw/src/h264_rc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

static int16_t res_width1 = 128;
static int16_t res_height1 = 128;

TEST_CASE("hw_nal_writer_exact_capacity_test", "[esp_h264]")
{
    enum { BUF_SIZE = 64, GUARD = 0xa5 };
    _Alignas(16) uint8_t reference[BUF_SIZE];
    _Alignas(16) uint8_t exact[BUF_SIZE];

    int bits = esp_h264_enc_set_sps(reference, sizeof(reference), 128, 128, 30);
    TEST_ASSERT_GREATER_THAN(0, bits);
    uint32_t len = (uint32_t)bits / 8;
    memset(exact, GUARD, sizeof(exact));
    TEST_ASSERT_EQUAL(bits, esp_h264_enc_set_sps(exact, len, 128, 128, 30));
    TEST_ASSERT_EQUAL_MEMORY(reference, exact, len);
    TEST_ASSERT_EQUAL_HEX8(GUARD, exact[len]);
    TEST_ASSERT_EQUAL(ESP_H264_NAL_LEN_TOO_SMALL, esp_h264_enc_set_sps(exact, len - 1, 128, 128, 30));

    bits = esp_h264_enc_set_pps(reference, sizeof(reference), 26, true);
    TEST_ASSERT_GREATER_THAN(0, bits);
    len = (uint32_t)bits / 8;
    memset(exact, GUARD, sizeof(exact));
    TEST_ASSERT_EQUAL(bits, esp_h264_enc_set_pps(exact, len, 26, true));
    TEST_ASSERT_EQUAL_MEMORY(reference, exact, len);
    TEST_ASSERT_EQUAL_HEX8(GUARD, exact[len]);
    TEST_ASSERT_EQUAL(ESP_H264_NAL_LEN_TOO_SMALL, esp_h264_enc_set_pps(exact, len - 1, 26, true));

    bits = esp_h264_enc_hw_set_slice(reference, sizeof(reference), false, 1, 0, true);
    TEST_ASSERT_GREATER_THAN(0, bits);
    /* A P-slice header here ends partway through the final byte. */
    len = (uint32_t)bits / 8 + 1;
    memset(exact, GUARD, sizeof(exact));
    TEST_ASSERT_EQUAL(bits, esp_h264_enc_hw_set_slice(exact, len, false, 1, 0, true));
    TEST_ASSERT_EQUAL_MEMORY(reference, exact, len);
    TEST_ASSERT_EQUAL_HEX8(GUARD, exact[len]);
    TEST_ASSERT_EQUAL(ESP_H264_NAL_LEN_TOO_SMALL, esp_h264_enc_hw_set_slice(exact, len - 1, false, 1, 0, true));
}

TEST_CASE("hw_gray_intra16_chroma_patch_test", "[esp_h264][gray]")
{
    /* Each slice starts with an Intra16x16 MB0 with luma AC present.
     * Chroma CBP 0 has no residual to patch. Chroma CBP 1 has one nonzero
     * DC level per plane; only those two CAVLC blocks should change. */
    static const uint8_t idr_no_chroma[] = {0, 0, 0, 1, 0x65, 0x88, 0x80, 0x4f, 0x1d, 0xd7, 0xff, 0xfc};
    static const uint8_t p_no_chroma[] = {0, 0, 0, 1, 0x41, 0x9a, 0x02, 0x3e, 0x13, 0xeb, 0xff, 0xfe};
    static const uint8_t idr_dc[] = {0, 0, 0, 1, 0x65, 0x88, 0x80, 0x4f, 0x09, 0x75, 0xff, 0xfe, 0x3e, 0x3f};
    static const uint8_t idr_neutral[] = {0, 0, 0, 1, 0x65, 0x88, 0x80, 0x4f, 0x09, 0x75, 0xff, 0xfe, 0xb0};
    /* RBSP ends in 0x80 (stop bit alone in the last byte); shifting left drops that byte with no trailing 0x00. */
    static const uint8_t idr_dc_stop_boundary[] = {0, 0, 0, 1, 0x65, 0x88, 0x80, 0x4f, 0x09, 0x75, 0xff, 0xfe, 0x3e, 0x3e, 0x80};
    static const uint8_t idr_neutral_stop_boundary[] = {0, 0, 0, 1, 0x65, 0x88, 0x80, 0x4f, 0x09, 0x75, 0xff, 0xfe, 0xa8};
    static const uint8_t p_dc[] = {0, 0, 0, 1, 0x41, 0x9a, 0x02, 0x3e, 0x17, 0xeb, 0xff, 0xfc, 0x7c, 0x7e};
    static const uint8_t p_neutral[] = {0, 0, 0, 1, 0x41, 0x9a, 0x02, 0x3e, 0x17, 0xeb, 0xff, 0xfd, 0x60};
    static const uint8_t filler_nal[] = {0, 0, 0, 1, 0x0c, 0xff, 0xff, 0xff, 0x80};
    static const struct {
        const uint8_t *input;
        const uint8_t *expected;
        uint32_t input_len;
        uint32_t expected_len;
    } cases[] = {
        {idr_no_chroma, idr_no_chroma, sizeof(idr_no_chroma), sizeof(idr_no_chroma)},
        {p_no_chroma, p_no_chroma, sizeof(p_no_chroma), sizeof(p_no_chroma)},
        {idr_dc, idr_neutral, sizeof(idr_dc), sizeof(idr_neutral)},
        {idr_dc_stop_boundary, idr_neutral_stop_boundary, sizeof(idr_dc_stop_boundary), sizeof(idr_neutral_stop_boundary)},
        {p_dc, p_neutral, sizeof(p_dc), sizeof(p_neutral)},
    };
    enum { HEADROOM = 2, GUARD = 0xa5 };
    uint8_t data[sizeof(idr_dc_stop_boundary) + sizeof(filler_nal) + HEADROOM + 1];
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        /* Verify macroblock parsing separately from the tail relocation. */
        uint32_t dst_len = 0;
        memcpy(data, cases[i].input, cases[i].input_len);
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_gray_patch_frame(data, cases[i].input_len, cases[i].input_len, &dst_len));
        TEST_ASSERT_EQUAL_UINT32(cases[i].expected_len, dst_len);
        TEST_ASSERT_EQUAL_MEMORY(cases[i].expected, data, dst_len);

        for (uint32_t spare = 0; spare <= HEADROOM; spare += HEADROOM) {
            uint32_t src_len = cases[i].input_len + sizeof(filler_nal);
            uint32_t capacity = src_len + spare;
            memset(data, GUARD, sizeof(data));
            memcpy(data, cases[i].input, cases[i].input_len);
            memcpy(data + cases[i].input_len, filler_nal, sizeof(filler_nal));
            dst_len = 0;
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_gray_patch_frame(data, src_len, capacity, &dst_len));
            TEST_ASSERT_EQUAL_UINT32(cases[i].expected_len + sizeof(filler_nal), dst_len);
            TEST_ASSERT_EQUAL_MEMORY(cases[i].expected, data, cases[i].expected_len);
            TEST_ASSERT_EQUAL_MEMORY(filler_nal, data + cases[i].expected_len, sizeof(filler_nal));
            TEST_ASSERT_EQUAL_HEX8(GUARD, data[capacity]);
        }
    }
}

TEST_CASE("hw_gray_patch_tail_capacity_test", "[esp_h264][gray]")
{
    /* A synthetic slice whose chroma shift introduces two additional
     * emulation-prevention bytes, despite decreasing the RBSP bit count. */
    static const uint8_t slice[] = {
        0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x80, 0x4f, 0x09, 0x75, 0xff, 0xfe,
        0x3e, 0x3e, 0x00, 0xff, 0x40, 0x00, 0x00, 0x80, 0x00, 0x00, 0x08, 0x04,
        0x40, 0x08, 0x08, 0x40, 0x00, 0x00, 0x03, 0x00, 0x00, 0x08, 0x10, 0x10,
        0x20, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x00, 0x10, 0x10, 0x40,
        0xff, 0x08, 0x00, 0x10, 0x10, 0x00, 0x00, 0x20, 0x20, 0x80,
    };
    static const uint8_t patched[] = {
        0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x80, 0x4f, 0x09, 0x75, 0xff, 0xfe,
        0xa0, 0x0f, 0xf4, 0x00, 0x00, 0x08, 0x00, 0x00, 0x03, 0x00, 0x80, 0x44,
        0x00, 0x80, 0x84, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x81, 0x01,
        0x02, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x01, 0x01,
        0x04, 0x0f, 0xf0, 0x80, 0x01, 0x01, 0x00, 0x00, 0x03, 0x02, 0x02, 0x08,
    };
    static const uint8_t filler[] = {0, 0, 1, 0x0c, 0xff, 0x80};
    static const uint8_t malformed[] = {0, 0, 1, 0x67, 0x80, 0, 0, 0, 1};
    enum { GUARD = 0xa5, MAX_SPARE = 8 };
    uint8_t storage[2 * sizeof(slice) + sizeof(filler) + MAX_SPARE + 2];
    uint32_t src_len = 2 * sizeof(slice) + sizeof(filler);
    uint32_t expected_len = 2 * sizeof(patched) + sizeof(filler);
    /* Two slices with an intervening non-VCL NAL; exercise both tail moves
     * with every spare capacity and unaligned starting addresses. */
    for (uint32_t offset = 0; offset <= 1; offset++) {
        uint8_t *data = storage + offset;
        for (uint32_t spare = 0; spare <= MAX_SPARE; spare++) {
            uint32_t capacity = src_len + spare;
            memset(storage, GUARD, sizeof(storage));
            memcpy(data, slice, sizeof(slice));
            memcpy(data + sizeof(slice), filler, sizeof(filler));
            memcpy(data + sizeof(slice) + sizeof(filler), slice, sizeof(slice));
            uint32_t dst_len = UINT32_MAX;
            esp_h264_err_t ret = esp_h264_gray_patch_frame(data, src_len, capacity, &dst_len);
            if (capacity < expected_len) {
                TEST_ASSERT_EQUAL(ESP_H264_ERR_OVERFLOW, ret);
                TEST_ASSERT_EQUAL_UINT32(0, dst_len);
            } else {
                TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, ret);
                TEST_ASSERT_EQUAL_UINT32(expected_len, dst_len);
                TEST_ASSERT_EQUAL_MEMORY(patched, data, sizeof(patched));
                TEST_ASSERT_EQUAL_MEMORY(filler, data + sizeof(patched), sizeof(filler));
                TEST_ASSERT_EQUAL_MEMORY(patched, data + sizeof(patched) + sizeof(filler), sizeof(patched));
            }
            TEST_ASSERT_EQUAL_HEX8(GUARD, data[capacity]);
            if (offset) {
                TEST_ASSERT_EQUAL_HEX8(GUARD, storage[0]);
            }
        }
    }
    uint32_t dst_len = UINT32_MAX;
    memcpy(storage, malformed, sizeof(malformed));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, esp_h264_gray_patch_frame(storage, sizeof(malformed), sizeof(malformed), &dst_len));
    TEST_ASSERT_EQUAL_UINT32(0, dst_len);
    dst_len = UINT32_MAX;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_gray_patch_frame(storage, sizeof(malformed), sizeof(malformed) - 1, &dst_len));
    TEST_ASSERT_EQUAL_UINT32(0, dst_len);
}

typedef struct {
    esp_h264_enc_param_hw_handle_t param;
    SemaphoreHandle_t done;
    bool ok;
} mvm_concurrent_ctx_t;

static void mvm_concurrent_task(void *arg)
{
    mvm_concurrent_ctx_t *ctx = arg;
    esp_h264_enc_mv_cfg_t cfg = {.mv_fmt = ESP_H264_MVM_FMT_ALL};
    ctx->ok = true;
    for (unsigned i = 0; i < 1000; i++) {
        esp_h264_enc_roi_cfg_t roi = {
            .roi_mode = ESP_H264_ROI_MODE_DELTA_QP,
            .none_roi_delta_qp = -2,
        };
        esp_h264_enc_roi_reg_t region = {.reg_idx = 7, .x = 1, .y = 1, .len_x = 1, .len_y = 1, .qp = -4};
        esp_h264_enc_roi_reg_t roi_readback = {.reg_idx = 7};
        if (esp_h264_enc_hw_cfg_roi(ctx->param, roi) != ESP_H264_ERR_OK ||
                esp_h264_enc_hw_set_roi_region(ctx->param, region) != ESP_H264_ERR_OK ||
                esp_h264_enc_hw_get_roi_region(ctx->param, &roi_readback) != ESP_H264_ERR_OK ||
                roi_readback.qp != region.qp || roi_readback.len_x != region.len_x ||
                roi_readback.len_y != region.len_y) {
            ctx->ok = false;
            break;
        }
        roi.roi_mode = ESP_H264_ROI_MODE_DISABLE;
        if (esp_h264_enc_hw_cfg_roi(ctx->param, roi) != ESP_H264_ERR_OK ||
                esp_h264_enc_hw_get_roi_region(ctx->param, &roi_readback) != ESP_H264_ERR_OK ||
                roi_readback.len_x != 0 || roi_readback.len_y != 0) {
            ctx->ok = false;
            break;
        }
        cfg.mv_mode = i & 1 ? ESP_H264_MVM_MODE_P16X16 : ESP_H264_MVM_MODE_DISABLE;
        esp_h264_enc_mv_cfg_t readback = {0};
        if (esp_h264_enc_hw_cfg_mv(ctx->param, cfg) != ESP_H264_ERR_OK ||
                esp_h264_enc_hw_get_mv_cfg_info(ctx->param, &readback) != ESP_H264_ERR_OK ||
                readback.mv_mode != cfg.mv_mode) {
            ctx->ok = false;
            break;
        }
    }
    xSemaphoreGive(ctx->done);
    vTaskDelete(NULL);
}

TEST_CASE("hw_dual_mvm_roi_concurrent_config_test", "[esp_h264]")
{
    esp_h264_enc_cfg_hw_t stream_cfg = {
        .pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY,
        .gop = 4,
        .fps = 30,
        .res = {.width = 128, .height = 128},
        .rc = {.bitrate = 128 * 128 * 3, .qp_min = 26, .qp_max = 26},
    };
    esp_h264_enc_cfg_dual_hw_t cfg = {.cfg0 = stream_cfg, .cfg1 = stream_cfg};
    esp_h264_enc_dual_handle_t enc = NULL;
    mvm_concurrent_ctx_t ctx[2] = {0};
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_hw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_open(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_hw_get_param_hd0(enc, &ctx[0].param));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_hw_get_param_hd1(enc, &ctx[1].param));
    for (int i = 0; i < 2; i++) {
        ctx[i].done = xSemaphoreCreateBinary();
        TEST_ASSERT_NOT_NULL(ctx[i].done);
    }
    BaseType_t created[2] = {pdFAIL, pdFAIL};
    for (int i = 0; i < 2; i++) {
        created[i] = xTaskCreatePinnedToCore(mvm_concurrent_task, "mvm_cfg", 3072,
                                             &ctx[i], 5, NULL, i % portNUM_PROCESSORS);
    }
    for (int i = 0; i < 2; i++) {
        if (created[i] == pdPASS) {
            xSemaphoreTake(ctx[i].done, portMAX_DELAY);
        }
        vSemaphoreDelete(ctx[i].done);
    }
    bool correct = created[0] == pdPASS && created[1] == pdPASS && ctx[0].ok && ctx[1].ok;
    for (int i = 0; i < 2; i++) {
        esp_h264_enc_mv_cfg_t readback = {0};
        correct = correct && esp_h264_enc_hw_get_mv_cfg_info(ctx[i].param, &readback) == ESP_H264_ERR_OK
                  && readback.mv_mode == ESP_H264_MVM_MODE_P16X16;
    }
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_del(enc));
    TEST_ASSERT_TRUE(correct);
}

TEST_CASE("hw_rc_cumulative_error_saturation_test", "[esp_h264]")
{
    uint32_t rate;
    uint32_t pred_mad;
    uint8_t qp;

    /* Moderate overshoot: ebits forces a minimum +1 QP step even when err_sum < 1. */
    esp_h264_rc_hd_t rc_hd = esp_h264_enc_hw_rc_new(51, 0, 1000, 1, 1, 1);
    TEST_ASSERT_NOT_NULL(rc_hd);
    esp_h264_rc_end(rc_hd, 2000, 25, 1);
    esp_h264_rc_start(rc_hd, false, &rate, &pred_mad, &qp);
    TEST_ASSERT_EQUAL_UINT8(26, qp);
    esp_h264_enc_hw_rc_del(rc_hd);

    /* Large overshoot (>2.5x average): target_frame_bits must clamp to 1 instead of underflowing. */
    rc_hd = esp_h264_enc_hw_rc_new(51, 0, 1000, 1, 1, 1);
    TEST_ASSERT_NOT_NULL(rc_hd);
    esp_h264_rc_end(rc_hd, 10000, 25, 1);
    esp_h264_rc_start(rc_hd, false, &rate, &pred_mad, &qp);
    TEST_ASSERT_EQUAL_UINT8(27, qp);
    TEST_ASSERT_EQUAL_UINT32(1, pred_mad);
    TEST_ASSERT_EQUAL_UINT32(17, rate);
    esp_h264_enc_hw_rc_del(rc_hd);

    /* Extreme UINT32_MAX frame size: 4-frame sum must not wrap in 32-bit math; eqp saturates at +5. */
    rc_hd = esp_h264_enc_hw_rc_new(51, 0, 1000, 1, 1, 1);
    TEST_ASSERT_NOT_NULL(rc_hd);
    esp_h264_rc_end(rc_hd, UINT32_MAX, 25, 1);
    esp_h264_rc_start(rc_hd, false, &rate, &pred_mad, &qp);
    TEST_ASSERT_EQUAL_UINT8(30, qp);
    TEST_ASSERT_EQUAL_UINT32(1, pred_mad);
    TEST_ASSERT_EQUAL_UINT32(17, rate);
    esp_h264_enc_hw_rc_del(rc_hd);
}

TEST_CASE("hw_rc_register_range_test", "[esp_h264]")
{
    uint32_t rate, pred_mad;
    uint8_t qp;
    esp_h264_rc_hd_t rc = esp_h264_enc_hw_rc_new(35, 20, 20000000, 30, 5, 5);
    TEST_ASSERT_NOT_NULL(rc);
    esp_h264_rc_start(rc, false, &rate, &pred_mad, &qp);
    TEST_ASSERT_EQUAL_UINT32(65535, rate);
    TEST_ASSERT_TRUE(pred_mad >= 1 && pred_mad <= 4095);
    TEST_ASSERT_TRUE(qp >= 20 && qp <= 35);
    esp_h264_enc_hw_rc_del(rc);
}

#if CONFIG_SECURE_FLASH_ENC_ENABLED
TEST_CASE("hw_enc_internal_buffer_no_enc_test", "[esp_h264][flash_encryption]")
{
    esp_h264_enc_cfg_hw_t cfg = {
        .pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY,
        .gop = 5,
        .fps = 30,
        .res = {
            .width = 1920,
            .height = 1080,
        },
        .rc = {
            .bitrate = 1920 * 1080 * 30 / 20,
            .qp_min = 26,
            .qp_max = 26,
        },
    };
    esp_h264_enc_handle_t enc = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
}
#endif

TEST_CASE("hw_enc_single_hw_enc_gop_test", "[esp_h264]")
{
    for (int16_t gop = 1; gop < 256; gop++) {
        esp_h264_enc_cfg_hw_t cfg = { 0 };
        cfg.gop = gop;
        cfg.fps = 30;
        cfg.res.width = res_width;
        cfg.res.height = res_height;
        cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
        cfg.rc.qp_min = 26;
        cfg.rc.qp_max = 26;
        cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, single_hw_enc_process(cfg));
    }
}

TEST_CASE("hw_enc_single_hw_enc_fps_test", "[esp_h264]")
{
    for (int16_t fps = 1; fps < 256; fps++) {
        esp_h264_enc_cfg_hw_t cfg = { 0 };
        cfg.gop = 5;
        cfg.fps = fps;
        cfg.res.width = res_width;
        cfg.res.height = res_height;
        cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
        cfg.rc.qp_min = 26;
        cfg.rc.qp_max = 26;
        cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, single_hw_enc_process(cfg));
    }
}

TEST_CASE("hw_enc_single_hw_enc_qp_test", "[esp_h264]")
{
    for (int16_t qp = 0; qp <= 51; qp++) {
        esp_h264_enc_cfg_hw_t cfg = { 0 };
        cfg.gop = 5;
        cfg.fps = 30;
        cfg.res.width = res_width;
        cfg.res.height = res_height;
        cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
        cfg.rc.qp_min = qp < 0 ? 0 : qp;
        cfg.rc.qp_max = (cfg.rc.qp_min + 1) > 51 ? 51 : (cfg.rc.qp_min + 1);
        cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, single_hw_enc_process(cfg));
    }
}

#if CONFIG_ESP_REV_MIN_FULL >= 300
TEST_CASE("hw_enc_single_hw_enc_pic_type_test", "[esp_h264]")
{
    esp_h264_raw_format_t pic_type_list[] = {
        ESP_H264_RAW_FMT_BGR888,
        ESP_H264_RAW_FMT_RGB565_LE,
        ESP_H264_RAW_FMT_VUY,
        ESP_H264_RAW_FMT_UYVY,
        ESP_H264_RAW_FMT_O_UYY_E_VYY,
    };

    for (int16_t pic_type = 0; pic_type < sizeof(pic_type_list) / sizeof(pic_type_list[0]); pic_type++) {
        esp_h264_enc_cfg_hw_t cfg = { 0 };
        cfg.gop = 5;
        cfg.fps = 30;
        cfg.res.width = res_width;
        cfg.res.height = res_height;
        cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
        cfg.rc.qp_min = 26;
        cfg.rc.qp_max = 26;
        cfg.pic_type = pic_type_list[pic_type];
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, single_hw_enc_process(cfg));
    }
}
#endif

TEST_CASE("hw_enc_dual_hw_enc_gop_test", "[esp_h264]")
{
    for (int16_t gop = 1; gop < 256; gop++) {
        esp_h264_enc_cfg_dual_hw_t cfg;
        cfg.cfg0.gop = gop;
        cfg.cfg0.fps = 30;
        cfg.cfg0.res.width = res_width;
        cfg.cfg0.res.height = res_height;
        cfg.cfg0.rc.bitrate = cfg.cfg0.res.width * cfg.cfg0.res.height * cfg.cfg0.fps / 20;
        cfg.cfg0.rc.qp_min = 26;
        cfg.cfg0.rc.qp_max = 26;
        cfg.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

        cfg.cfg1.gop = gop;
        cfg.cfg1.fps = 30;
        cfg.cfg1.res.width = res_width1;
        cfg.cfg1.res.height = res_height1;
        cfg.cfg1.rc.bitrate = cfg.cfg1.res.width * cfg.cfg1.res.height * cfg.cfg1.fps / 20;
        cfg.cfg1.rc.qp_min = 26;
        cfg.cfg1.rc.qp_max = 26;
        cfg.cfg1.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, dual_hw_enc_process(cfg));
    }
}

TEST_CASE("hw_enc_dual_hw_enc_fps_test", "[esp_h264]")
{
    for (int16_t fps = 1; fps < 256; fps++) {
        esp_h264_enc_cfg_dual_hw_t cfg;
        cfg.cfg0.gop = 5;
        cfg.cfg0.fps = fps;
        cfg.cfg0.res.width = res_width;
        cfg.cfg0.res.height = res_height;
        cfg.cfg0.rc.bitrate = cfg.cfg0.res.width * cfg.cfg0.res.height * cfg.cfg0.fps / 20;
        cfg.cfg0.rc.qp_min = 26;
        cfg.cfg0.rc.qp_max = 26;
        cfg.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

        cfg.cfg1.gop = 5;
        cfg.cfg1.fps = ((fps + 5) % 256) == 0 ? 1 : ((fps + 5) % 256);
        cfg.cfg1.res.width = res_width1;
        cfg.cfg1.res.height = res_height1;
        cfg.cfg1.rc.bitrate = cfg.cfg1.res.width * cfg.cfg1.res.height * cfg.cfg1.fps / 20;
        cfg.cfg1.rc.qp_min = 26;
        cfg.cfg1.rc.qp_max = 26;
        cfg.cfg1.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, dual_hw_enc_process(cfg));
    }
}

TEST_CASE("hw_enc_dual_hw_enc_qp_test", "[esp_h264]")
{
    for (int16_t qp = 0; qp <= 51; qp++) {
        esp_h264_enc_cfg_dual_hw_t cfg;
        cfg.cfg0.gop = 5;
        cfg.cfg0.fps = 30;
        cfg.cfg0.res.width = res_width;
        cfg.cfg0.res.height = res_height;
        cfg.cfg0.rc.bitrate = cfg.cfg0.res.width * cfg.cfg0.res.height * cfg.cfg0.fps / 20;
        cfg.cfg0.rc.qp_min = qp < 0 ? 0 : qp;
        cfg.cfg0.rc.qp_max = (cfg.cfg0.rc.qp_min + 1) > 51 ? 51 : (cfg.cfg0.rc.qp_min + 1);
        cfg.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

        cfg.cfg1.gop = 5;
        cfg.cfg1.fps = 30;
        cfg.cfg1.res.width = res_width1;
        cfg.cfg1.res.height = res_height1;
        cfg.cfg1.rc.bitrate = cfg.cfg1.res.width * cfg.cfg1.res.height * cfg.cfg1.fps / 20;
        cfg.cfg1.rc.qp_min = qp < 0 ? 0 : (qp + 1) % 51;
        cfg.cfg1.rc.qp_max = (cfg.cfg1.rc.qp_min + 1) > 51 ? 51 : (cfg.cfg1.rc.qp_min + 1);
        cfg.cfg1.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, dual_hw_enc_process(cfg));
    }
}

#if CONFIG_ESP_REV_MIN_FULL >= 300
TEST_CASE("hw_enc_dual_hw_enc_pic_type_test", "[esp_h264]")
{
    esp_h264_raw_format_t pic_type_list[] = {
        ESP_H264_RAW_FMT_BGR888,
        ESP_H264_RAW_FMT_RGB565_LE,
        ESP_H264_RAW_FMT_VUY,
        ESP_H264_RAW_FMT_UYVY,
        ESP_H264_RAW_FMT_O_UYY_E_VYY,
    };
    esp_h264_enc_cfg_dual_hw_t cfg;
    for (int16_t pic_type = 0; pic_type < sizeof(pic_type_list) / sizeof(pic_type_list[0]); pic_type++) {
        cfg.cfg0.gop = 5;
        cfg.cfg0.fps = 30;
        cfg.cfg0.res.width = res_width;
        cfg.cfg0.res.height = res_height;
        cfg.cfg0.rc.bitrate = cfg.cfg0.res.width * cfg.cfg0.res.height * cfg.cfg0.fps / 20;
        cfg.cfg0.rc.qp_min = 26;
        cfg.cfg0.rc.qp_max = (cfg.cfg0.rc.qp_min + 1) > 51 ? 51 : (cfg.cfg0.rc.qp_min + 1);
        cfg.cfg0.pic_type = pic_type_list[pic_type];

        cfg.cfg1.gop = 5;
        cfg.cfg1.fps = 30;
        cfg.cfg1.res.width = res_width1;
        cfg.cfg1.res.height = res_height1;
        cfg.cfg1.rc.bitrate = cfg.cfg1.res.width * cfg.cfg1.res.height * cfg.cfg1.fps / 20;
        cfg.cfg1.rc.qp_min = 26;
        cfg.cfg1.rc.qp_max = (cfg.cfg1.rc.qp_min + 1) > 51 ? 51 : (cfg.cfg1.rc.qp_min + 1);
        cfg.cfg1.pic_type = pic_type_list[pic_type];
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, dual_hw_enc_process(cfg));
    }
    cfg.cfg0.pic_type = pic_type_list[0];
    cfg.cfg1.pic_type = pic_type_list[1];
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, dual_hw_enc_process(cfg));
}
#endif

TEST_CASE("hw_enc_single_hw_enc_open_time_test", "[esp_h264]")
{
    /* Cover small / mid / 1080p: buffer alloc cost is dominated by new() */
    const int16_t res_list[][2] = {
        {128, 128},
        {640, 480},
        {1280, 720},
        {1920, 1080},
    };
    for (size_t i = 0; i < sizeof(res_list) / sizeof(res_list[0]); i++) {
        esp_h264_enc_cfg_hw_t cfg = { 0 };
        cfg.gop = 30;
        cfg.fps = 30;
        cfg.res.width = res_list[i][0];
        cfg.res.height = res_list[i][1];
        cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
        cfg.rc.qp_min = 26;
        cfg.rc.qp_max = 26;
        cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, single_hw_enc_open_time_test(cfg));
    }
}

TEST_CASE("hw_enc_dual_hw_enc_open_time_test", "[esp_h264]")
{
    /* Cap at 720p: dual allocates two ref/db buffers */
    const int16_t res_list[][2] = {
        {128, 128},
        {640, 480},
        {1280, 720},
        {1920, 1080},
    };
    for (size_t i = 0; i < sizeof(res_list) / sizeof(res_list[0]); i++) {
        esp_h264_enc_cfg_dual_hw_t cfg = { 0 };
        cfg.cfg0.gop = 30;
        cfg.cfg0.fps = 30;
        cfg.cfg0.res.width = res_list[i][0];
        cfg.cfg0.res.height = res_list[i][1];
        cfg.cfg0.rc.bitrate = cfg.cfg0.res.width * cfg.cfg0.res.height * cfg.cfg0.fps / 20;
        cfg.cfg0.rc.qp_min = 26;
        cfg.cfg0.rc.qp_max = 26;
        cfg.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

        cfg.cfg1.gop = 30;
        cfg.cfg1.fps = 15;
        cfg.cfg1.res.width = res_list[i][0];
        cfg.cfg1.res.height = res_list[i][1];
        cfg.cfg1.rc.bitrate = cfg.cfg1.res.width * cfg.cfg1.res.height * cfg.cfg1.fps / 20;
        cfg.cfg1.rc.qp_min = 26;
        cfg.cfg1.rc.qp_max = 26;
        cfg.cfg1.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, dual_hw_enc_open_time_test(cfg));
    }
}

TEST_CASE("hw_enc_single_hw_enc_force_idr_test", "[esp_h264]")
{
    esp_h264_enc_cfg_hw_t cfg = { 0 };
    cfg.gop = 30;
    cfg.fps = 30;
    cfg.res.width = res_width;
    cfg.res.height = res_height;
    cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
    cfg.rc.qp_min = 26;
    cfg.rc.qp_max = 26;
    cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, single_hw_enc_force_idr_test(cfg));
}

TEST_CASE("hw_enc_dual_hw_enc_force_idr_test", "[esp_h264]")
{
    esp_h264_enc_cfg_dual_hw_t cfg = { 0 };
    cfg.cfg0.gop = 30;
    cfg.cfg0.fps = 30;
    cfg.cfg0.res.width = res_width;
    cfg.cfg0.res.height = res_height;
    cfg.cfg0.rc.bitrate = cfg.cfg0.res.width * cfg.cfg0.res.height * cfg.cfg0.fps / 20;
    cfg.cfg0.rc.qp_min = 26;
    cfg.cfg0.rc.qp_max = 26;
    cfg.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    cfg.cfg1.gop = 30;
    cfg.cfg1.fps = 15;
    cfg.cfg1.res.width = res_width1;
    cfg.cfg1.res.height = res_height1;
    cfg.cfg1.rc.bitrate = cfg.cfg1.res.width * cfg.cfg1.res.height * cfg.cfg1.fps / 20;
    cfg.cfg1.rc.qp_min = 26;
    cfg.cfg1.rc.qp_max = 26;
    cfg.cfg1.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, dual_hw_enc_force_idr_test(cfg));
}

TEST_CASE("hw_enc_set_get_param_single_hw_enc_thread_test", "[esp_h264]")
{
    esp_h264_enc_cfg_hw_t cfg = { 0 };
    cfg.gop = 5;
    cfg.fps = 30;
    cfg.res.width = res_width;
    cfg.res.height = res_height;
    cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
    cfg.rc.qp_min = 26;
    cfg.rc.qp_max = 26;
    cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, single_hw_enc_thread_test(cfg));
}

TEST_CASE("hw_enc_set_get_param_dual_hw_enc_thread_test", "[esp_h264]")
{
    esp_h264_enc_cfg_dual_hw_t cfg;
    cfg.cfg0.gop = 5;
    cfg.cfg0.fps = 30;
    cfg.cfg0.res.width = res_width;
    cfg.cfg0.res.height = res_height;
    cfg.cfg0.rc.bitrate = cfg.cfg0.res.width * cfg.cfg0.res.height * cfg.cfg0.fps / 20;
    cfg.cfg0.rc.qp_min = 26;
    cfg.cfg0.rc.qp_max = 26;
    cfg.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    cfg.cfg1.gop = 5;
    cfg.cfg1.fps = 30;
    cfg.cfg1.res.width = res_width1;
    cfg.cfg1.res.height = res_height1;
    cfg.cfg1.rc.bitrate = cfg.cfg1.res.width * cfg.cfg1.res.height * cfg.cfg1.fps / 20;
    cfg.cfg1.rc.qp_min = 26;
    cfg.cfg1.rc.qp_max = 26;
    cfg.cfg1.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, dual_hw_enc_thread_test(cfg));
}

TEST_CASE("hw_enc_set_get_param_single_hw_enc_roi_cfg_test", "[esp_h264]")
{
    esp_h264_enc_cfg_hw_t cfg = { 0 };
    cfg.gop = 5;
    cfg.fps = 30;
    cfg.res.width = res_width;
    cfg.res.height = res_height;
    cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
    cfg.rc.qp_min = 26;
    cfg.rc.qp_max = 26;
    cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, single_hw_enc_roi_cfg_test(cfg));
}

TEST_CASE("hw_enc_set_get_param_dual_hw_enc_roi_cfg_test", "[esp_h264]")
{
    esp_h264_enc_cfg_dual_hw_t cfg;
    cfg.cfg0.gop = 5;
    cfg.cfg0.fps = 30;
    cfg.cfg0.res.width = res_width;
    cfg.cfg0.res.height = res_height;
    cfg.cfg0.rc.bitrate = cfg.cfg0.res.width * cfg.cfg0.res.height * cfg.cfg0.fps / 20;
    cfg.cfg0.rc.qp_min = 26;
    cfg.cfg0.rc.qp_max = 26;
    cfg.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    cfg.cfg1.gop = 5;
    cfg.cfg1.fps = 30;
    cfg.cfg1.res.width = res_width1;
    cfg.cfg1.res.height = res_height1;
    cfg.cfg1.rc.bitrate = cfg.cfg1.res.width * cfg.cfg1.res.height * cfg.cfg1.fps / 20;
    cfg.cfg1.rc.qp_min = 26;
    cfg.cfg1.rc.qp_max = 26;
    cfg.cfg1.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, dual_hw_enc_roi_cfg_test(cfg));
}

TEST_CASE("hw_enc_set_get_param_single_hw_enc_roi_reg_test", "[esp_h264]")
{
    esp_h264_enc_cfg_hw_t cfg = { 0 };
    cfg.gop = 5;
    cfg.fps = 30;
    cfg.res.width = res_width;
    cfg.res.height = res_height;
    cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
    cfg.rc.qp_min = 26;
    cfg.rc.qp_max = 26;
    cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, single_hw_enc_roi_reg_test(cfg));
}

TEST_CASE("hw_enc_set_get_param_dual_hw_enc_roi_reg_test", "[esp_h264]")
{
    esp_h264_enc_cfg_dual_hw_t cfg;
    cfg.cfg0.gop = 5;
    cfg.cfg0.fps = 30;
    cfg.cfg0.res.width = res_width;
    cfg.cfg0.res.height = res_height;
    cfg.cfg0.rc.bitrate = cfg.cfg0.res.width * cfg.cfg0.res.height * cfg.cfg0.fps / 20;
    cfg.cfg0.rc.qp_min = 26;
    cfg.cfg0.rc.qp_max = 26;
    cfg.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    cfg.cfg1.gop = 5;
    cfg.cfg1.fps = 30;
    cfg.cfg1.res.width = res_width1;
    cfg.cfg1.res.height = res_height1;
    cfg.cfg1.rc.bitrate = cfg.cfg1.res.width * cfg.cfg1.res.height * cfg.cfg1.fps / 20;
    cfg.cfg1.rc.qp_min = 26;
    cfg.cfg1.rc.qp_max = 26;
    cfg.cfg1.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, dual_hw_enc_roi_reg_test(cfg));
}

TEST_CASE("hw_enc_set_get_param_single_hw_enc_mv_pkt_test", "[esp_h264]")
{
    esp_h264_enc_cfg_hw_t cfg = { 0 };
    cfg.gop = 5;
    cfg.fps = 30;
    cfg.res.width = res_width;
    cfg.res.height = res_height;
    cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
    cfg.rc.qp_min = 26;
    cfg.rc.qp_max = 26;
    cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, single_hw_enc_mv_pkt_test(cfg));
}

TEST_CASE("hw_enc_set_get_param_dual_hw_enc_mv_pkt_test", "[esp_h264]")
{
    esp_h264_enc_cfg_dual_hw_t cfg;
    cfg.cfg0.gop = 5;
    cfg.cfg0.fps = 30;
    cfg.cfg0.res.width = res_width;
    cfg.cfg0.res.height = res_height;
    cfg.cfg0.rc.bitrate = cfg.cfg0.res.width * cfg.cfg0.res.height * cfg.cfg0.fps / 20;
    cfg.cfg0.rc.qp_min = 26;
    cfg.cfg0.rc.qp_max = 26;
    cfg.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    cfg.cfg1.gop = 5;
    cfg.cfg1.fps = 30;
    cfg.cfg1.res.width = res_width1;
    cfg.cfg1.res.height = res_height1;
    cfg.cfg1.rc.bitrate = cfg.cfg1.res.width * cfg.cfg1.res.height * cfg.cfg1.fps / 20;
    cfg.cfg1.rc.qp_min = 26;
    cfg.cfg1.rc.qp_max = 26;
    cfg.cfg1.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, dual_hw_enc_mv_pkt_test(cfg));
}

/* error test */
TEST_CASE("hw_enc_error_test", "[esp_h264]")
{
    esp_h264_enc_cfg_hw_t cfg = { 0 };
    esp_h264_enc_handle_t enc = NULL;
    cfg.gop = 255;
    cfg.fps = 30;
    cfg.res.width = res_width;
    cfg.res.height = res_height;
    cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
    cfg.rc.qp_min = 26;
    cfg.rc.qp_max = 26;
    cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    /* cfg is NULL*/
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_new(NULL, &enc));

    /* enc handle is NULL*/
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_new(&cfg, NULL));

    /* pic_type isn't ESP_H264_RAW_FMT_O_UYY_E_VYY */
    cfg.pic_type = ESP_H264_RAW_FMT_I420;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_new(&cfg, &enc));
    cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    /* width is greater than 1920 */
    cfg.res.width = 2000;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_new(&cfg, &enc));

    /* width is less than 64 */
    cfg.res.width = 48;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_new(&cfg, &enc));
    cfg.res.width = 128;

    /* height is greater than 2048 */
    cfg.res.height = 3092;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_new(&cfg, &enc));

    /* height is less than 80 */
    cfg.res.height = 48;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_new(&cfg, &enc));
    cfg.res.height = res_height;

    /* qp_min is greater than 51 */
    cfg.rc.qp_min = 52;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_new(&cfg, &enc));
    cfg.rc.qp_min = 26;

    /* qp_max is greater than 51 */
    cfg.rc.qp_max = 52;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_new(&cfg, &enc));

    /* qp_min is greater than qp_max */
    cfg.rc.qp_max = cfg.rc.qp_min - 1;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_new(&cfg, &enc));
    cfg.rc.qp_max = 26;

    /* GOP is 0 */
    cfg.gop = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_new(&cfg, &enc));
    cfg.gop = 30;

    /* FPS is 0 */
    cfg.fps = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_new(&cfg, &enc));
    cfg.fps = 5;

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_new(&cfg, &enc));

    esp_h264_enc_param_hw_handle_t param_hd = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_get_param_hd(enc, &param_hd));

    /* get_resolution: param_hd is NULL */
    esp_h264_resolution_t res;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_resolution(NULL, &res));

    /* get_resolution: resolution is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_resolution(&param_hd->base, NULL));

    /* set_fps: param_hd is NULL */
    uint8_t fps;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_set_fps(NULL, fps));

    /* get_fps: param_hd is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_fps(NULL, &fps));

    /* get_fps: fps is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_fps(&param_hd->base, NULL));

    /* set_gop: param_hd is NULL */
    uint8_t gop;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_set_gop(NULL, gop));

    /* get_gop: param_hd is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_gop(NULL, &gop));

    /* get_gop: gop is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_gop(&param_hd->base, NULL));

    /* set_bitrate: param_hd is NULL */
    esp_h264_enc_rc_t rc = {
        .qp_min = 26,
        .qp_max = 27,
    };
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_set_bitrate(NULL, rc.bitrate));

    /* get_bitrate: param_hd is NULL  */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_bitrate(NULL, &rc.bitrate));

    /* get_bitrate: bitrate is NULL  */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_bitrate(&param_hd->base, NULL));

    /* ROI must start disabled after hw_new(), rejecting region config until enabled. */
    esp_h264_enc_roi_cfg_t roi_cfg = { .roi_mode = ESP_H264_ROI_MODE_DELTA_QP };
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_get_roi_cfg_info(param_hd, &roi_cfg));
    TEST_ASSERT_EQUAL(ESP_H264_ROI_MODE_DISABLE, roi_cfg.roi_mode);
    esp_h264_enc_roi_reg_t init_roi_reg = { .len_x = 1, .len_y = 1 };
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_set_roi_region(param_hd, init_roi_reg));

    /* cfg_roi: param_hd is NULL  */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_cfg_roi(NULL, roi_cfg));

    /* cfg_roi: mode is invalid */
    roi_cfg.roi_mode = ESP_H264_ROI_MODE_INVALID;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_cfg_roi(param_hd, roi_cfg));
    roi_cfg.roi_mode = ESP_H264_ROI_MODE_DELTA_QP;

    /* cfg_roi: none_roi_delta_qp is greater than 51 */
    roi_cfg.none_roi_delta_qp = 52;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_cfg_roi(param_hd, roi_cfg));

    /* cfg_roi: none_roi_delta_qp is less than -51 */
    roi_cfg.none_roi_delta_qp = -52;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_cfg_roi(param_hd, roi_cfg));

    /* get_roi_cfg_info: param_hd is NULL  */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_get_roi_cfg_info(NULL, &roi_cfg));

    /* get_roi_cfg_info: ROI is invalid */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_get_roi_cfg_info(param_hd, NULL));

    /* set_roi_region: param_hd is NULL  */
    esp_h264_enc_roi_reg_t roi_reg = { 0 };
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_set_roi_region(NULL, roi_reg));

    /* set_roi_region: qp is greater than 51  */
    roi_reg.qp = 52;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_set_roi_region(param_hd, roi_reg));
    roi_reg.qp = 50;

    /* set_roi_region: ESP_H264_ROI_MODE_DELTA_QP, qp is less than -51  */
    roi_reg.qp = -52;
    roi_cfg.roi_mode = ESP_H264_ROI_MODE_DELTA_QP;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_cfg_roi(param_hd, roi_cfg));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_set_roi_region(param_hd, roi_reg));
    /* set_roi_region: ESP_H264_ROI_MODE_FIX_QP, qp is less than -51  */
    roi_reg.qp = -1;
    roi_cfg.roi_mode = ESP_H264_ROI_MODE_FIX_QP;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_cfg_roi(param_hd, roi_cfg));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_set_roi_region(param_hd, roi_reg));
    roi_reg.qp = 50;

    /* set_roi_region: reg_idx is greater than 8  */
    roi_reg.reg_idx = 9;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_set_roi_region(param_hd, roi_reg));

    /* get_roi_region: param_hd is NULL  */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_get_roi_region(NULL, &roi_reg));

    /* get_roi_region: ROI region is NULL  */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_get_roi_region(param_hd, NULL));

    /* get_roi_region: reg_idx is greater than 8  */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_get_roi_region(param_hd, &roi_reg));

    /* cfg_mv: param_hd is NULL  */
    esp_h264_enc_mv_cfg_t mv_cfg;
    mv_cfg.mv_mode = ESP_H264_MVM_MODE_P16X16;
    mv_cfg.mv_fmt = ESP_H264_MVM_FMT_PART;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_cfg_mv(NULL, mv_cfg));

    /* cfg_mv: mode is invalid */
    mv_cfg.mv_mode = ESP_H264_MVM_MODE_INVALID;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_cfg_mv(param_hd, mv_cfg));
    mv_cfg.mv_mode = ESP_H264_MVM_MODE_P16X16;

    /* cfg_mv: mv_fmt is invalid */
    mv_cfg.mv_fmt = ESP_H264_MVM_FMT_INVALID;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_cfg_mv(param_hd, mv_cfg));
    mv_cfg.mv_fmt = ESP_H264_MVM_FMT_PART;

    /* get_mv_cfg_info: param_hd is NULL  */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_get_mv_cfg_info(NULL, &mv_cfg));

    /* get_mv_cfg_info: MV configure is NULL  */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_get_mv_cfg_info(param_hd, NULL));

    /* set_mv_pkt: param_hd is NULL  */
    esp_h264_enc_mvm_pkt_t mv_pkt;
    esp_h264_enc_mv_data_t mv_data;
    mv_pkt.len = 12;
    mv_pkt.data = &mv_data;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_set_mv_pkt(NULL, mv_pkt));
    /* set_mv_pkt: buffer is NULL  */
    mv_pkt.data = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_set_mv_pkt(param_hd, mv_pkt));
    /* set_mv_pkt: length is 0  */
    mv_pkt.len = 0;
    mv_pkt.data = &mv_data;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_set_mv_pkt(param_hd, mv_pkt));

    /* get_mv_data_len: param_hd is NULL  */
    uint32_t length;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_get_mv_data_len(NULL, &length));

    /* get_mv_data_len: length is NULL  */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_get_mv_data_len(param_hd, NULL));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_open(NULL));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));

    esp_h264_enc_in_frame_t in_frame = {
        .raw_data.buffer = (uint8_t *)1,
        .raw_data.len = 1,
    };
    esp_h264_enc_out_frame_t out_frame = {
        .raw_data.buffer = (uint8_t *)1,
        .raw_data.len = 1,
    };

    /* enc is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_process(NULL, &in_frame, &out_frame));
    /* in_frame is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_process(enc, NULL, &out_frame));
    /* in_frame.raw_data.buffer is NULL */
    in_frame.raw_data.buffer = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_process(enc, &in_frame, &out_frame));
    in_frame.raw_data.buffer = (uint8_t *)1;

    /* out_frame is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_process(enc, &in_frame, NULL));
    /* out_frame.raw_data.buffer is NULL */
    out_frame.raw_data.buffer = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_process(enc, &in_frame, &out_frame));
    out_frame.raw_data.buffer = (uint8_t *)1;

    /* enc is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_close(NULL));

    /* close enc */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));

    /* enc is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_del(NULL));

    /* delete enc */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));

    esp_h264_enc_cfg_dual_hw_t cfg_dual;
    esp_h264_enc_dual_handle_t enc_dual = NULL;
    cfg_dual.cfg0.gop = 5;
    cfg_dual.cfg0.fps = 30;
    cfg_dual.cfg0.res.width = 128;
    cfg_dual.cfg0.res.height = 128;
    cfg_dual.cfg0.rc.bitrate = cfg_dual.cfg0.res.width * cfg_dual.cfg0.res.height * cfg_dual.cfg0.fps / 20;
    cfg_dual.cfg0.rc.qp_min = 26;
    cfg_dual.cfg0.rc.qp_max = 26;
    cfg_dual.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    cfg_dual.cfg1.gop = 5;
    cfg_dual.cfg1.fps = 30;
    cfg_dual.cfg1.res.width = 128;
    cfg_dual.cfg1.res.height = 128;
    cfg_dual.cfg1.rc.bitrate = cfg_dual.cfg1.res.width * cfg_dual.cfg1.res.height * cfg_dual.cfg1.fps / 20;
    cfg_dual.cfg1.rc.qp_min = 26;
    cfg_dual.cfg1.rc.qp_max = 26;
    cfg_dual.cfg1.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    /* cfg is NULL*/
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(NULL, &enc_dual));

    /* enc handle is NULL*/
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, NULL));

    /* pic_type isn't ESP_H264_RAW_FMT_O_UYY_E_VYY */
    cfg_dual.cfg0.pic_type = ESP_H264_RAW_FMT_I420;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    cfg_dual.cfg1.pic_type = ESP_H264_RAW_FMT_I420;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg1.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    /* width is greater than 1920 */
    cfg_dual.cfg0.res.width = 2000;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg0.res.width = 128;

    cfg_dual.cfg1.res.width = 2000;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg1.res.width = 128;

    /* width is less than 64 */
    cfg_dual.cfg0.res.width = 48;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg0.res.width = 128;

    cfg_dual.cfg1.res.width = 48;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg1.res.width = 128;

    /* height is greater than 2048 */
    cfg_dual.cfg0.res.height = 3092;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg0.res.height = 128;

    cfg_dual.cfg1.res.height = 3092;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg1.res.height = 128;

    /* height is less than 80 */
    cfg_dual.cfg0.res.height = 48;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg0.res.height = 128;

    /* height is less than 80 */
    cfg_dual.cfg1.res.height = 48;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg1.res.height = 128;

    /* qp_min is greater than 51 */
    cfg_dual.cfg0.rc.qp_min = 52;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg0.rc.qp_min = 26;

    cfg_dual.cfg1.rc.qp_min = 52;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg1.rc.qp_min = 26;

    /* qp_max is greater than 51 */
    cfg_dual.cfg0.rc.qp_max = 52;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg0.rc.qp_max = 26;

    cfg_dual.cfg1.rc.qp_max = 52;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg1.rc.qp_max = 26;

    /* qp_min is greater than qp_max */
    cfg_dual.cfg0.rc.qp_max = cfg_dual.cfg0.rc.qp_min - 1;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg0.rc.qp_max = 26;

    cfg_dual.cfg1.rc.qp_max = cfg_dual.cfg1.rc.qp_min - 1;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg1.rc.qp_max = 26;

    /* GOP is 0 */
    cfg_dual.cfg0.gop = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg0.gop = 30;

    cfg_dual.cfg1.gop = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg1.gop = 30;

    /* FPS is 0 */
    cfg_dual.cfg0.fps = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg0.fps = 30;

    cfg_dual.cfg1.fps = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));
    cfg_dual.cfg1.fps = 30;

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_hw_new(&cfg_dual, &enc_dual));

    /* get_param_hd0: enc is NULL */
    esp_h264_enc_param_hw_handle_t param_hd0 = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_get_param_hd0(NULL, &param_hd0));

    /* get_param_hd0: out_param is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_get_param_hd0(enc_dual, NULL));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_hw_get_param_hd0(enc_dual, &param_hd0));

    /* get_param_hd1: enc is NULL */
    esp_h264_enc_param_hw_handle_t param_hd1 = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_get_param_hd1(NULL, &param_hd1));

    /* get_param_hd1: out_param is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_get_param_hd1(enc_dual, NULL));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_hw_get_param_hd1(enc_dual, &param_hd1));

    /* Both channels must start with ROI and MVM disabled on every P4 revision. */
    esp_h264_enc_param_hw_handle_t params[] = {param_hd0, param_hd1};
    for (int stream = 0; stream < 2; ++stream) {
        esp_h264_enc_roi_cfg_t roi = {0};
        esp_h264_enc_mv_cfg_t mv = {0};
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_get_roi_cfg_info(params[stream], &roi));
        TEST_ASSERT_EQUAL(ESP_H264_ROI_MODE_DISABLE, roi.roi_mode);
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_get_mv_cfg_info(params[stream], &mv));
        TEST_ASSERT_EQUAL(ESP_H264_MVM_MODE_DISABLE, mv.mv_mode);
        for (uint8_t idx = 0; idx < 8; ++idx) {
            esp_h264_enc_roi_reg_t region = {.reg_idx = idx};
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_get_roi_region(params[stream], &region));
            TEST_ASSERT_EQUAL_UINT8(0, region.len_x);
            TEST_ASSERT_EQUAL_UINT8(0, region.len_y);
            TEST_ASSERT_EQUAL(0, region.qp);
        }
    }

    /* enc is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_open(NULL));

    /* open enc */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_open(enc_dual));

    esp_h264_enc_in_frame_t in_frame1 = {
        .raw_data.buffer = (uint8_t *)1,
        .raw_data.len = 1,
    };
    esp_h264_enc_out_frame_t out_frame1 = {
        .raw_data.buffer = (uint8_t *)1,
        .raw_data.len = 1,
    };
    esp_h264_enc_in_frame_t *in_frame_dual[2] = { &in_frame, &in_frame1 };
    esp_h264_enc_out_frame_t *out_frame_dual[2] = { &out_frame, &out_frame1 };

    /* enc_dual is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_process(NULL, in_frame_dual, out_frame_dual));

    /* in_frame is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_process(enc_dual, NULL, out_frame_dual));
    in_frame_dual[0] = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_process(enc_dual, in_frame_dual, out_frame_dual));
    in_frame_dual[0] = &in_frame;

    in_frame_dual[1] = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_process(enc_dual, in_frame_dual, out_frame_dual));
    in_frame_dual[1] = &in_frame1;

    /* in_frame.raw_data.buffer is NULL */
    in_frame.raw_data.buffer = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_process(enc_dual, in_frame_dual, out_frame_dual));
    in_frame.raw_data.buffer = (uint8_t *)1;

    in_frame1.raw_data.buffer = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_process(enc_dual, in_frame_dual, out_frame_dual));
    in_frame1.raw_data.buffer = (uint8_t *)1;

    /* out_frame is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_process(enc_dual, in_frame_dual, NULL));

    out_frame_dual[0] = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_process(enc_dual, in_frame_dual, out_frame_dual));
    out_frame_dual[0] = &out_frame;

    out_frame_dual[1] = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_process(enc_dual, in_frame_dual, out_frame_dual));
    out_frame_dual[1] = &out_frame1;

    /* out_frame.raw_data.buffer is NULL */
    out_frame.raw_data.buffer = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_process(enc_dual, in_frame_dual, out_frame_dual));
    out_frame.raw_data.buffer = (uint8_t *)1;

    out_frame1.raw_data.buffer = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_process(enc_dual, in_frame_dual, out_frame_dual));
    out_frame1.raw_data.buffer = (uint8_t *)1;

    /* enc is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_close(NULL));

    /* close enc */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_close(enc_dual));

    /* enc is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_del(NULL));

    /* delete enc */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_del(enc_dual));
}

/** The first frame is always IDR, so the encoder must prepend SPS+PPS. If the caller's
 *  output buffer is too small for SPS+PPS, `esp_h264_enc_process` must fail with
 *  ESP_H264_ERR_MEM instead of overflowing the buffer, and `out_frame.length` must be 0. */
TEST_CASE("hw_enc_single_hw_out_buf_too_small_test", "[esp_h264]")
{
    esp_h264_enc_cfg_hw_t cfg = { 0 };
    cfg.gop = 5;
    cfg.fps = 30;
    cfg.res.width = res_width;
    cfg.res.height = res_height;
    cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
    cfg.rc.qp_min = 26;
    cfg.rc.qp_max = 26;
    cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    esp_h264_enc_handle_t enc = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));

    esp_h264_enc_in_frame_t in_frame = { 0 };
    uint32_t in_len = (uint32_t)((float)cfg.res.width * cfg.res.height * ESP_H264_GET_BPP_BY_PIC_TYPE(cfg.pic_type));
    in_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len, &in_len, ESP_H264_MEM_INTERNAL_DMA);
    in_frame.raw_data.len = in_len;
    TEST_ASSERT_NOT_NULL(in_frame.raw_data.buffer);

    /* Real buffer is large enough to avoid any out-of-bounds write; only the declared
     * `raw_data.len` is set too small so the SPS/PPS size check is what triggers the error. */
    esp_h264_enc_out_frame_t out_frame = { 0 };
    uint32_t out_actual_size = 0;
    out_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, 128, &out_actual_size, ESP_H264_MEM_INTERNAL_DMA);
    TEST_ASSERT_NOT_NULL(out_frame.raw_data.buffer);
    out_frame.raw_data.len = 4;

    TEST_ASSERT_EQUAL(ESP_H264_ERR_MEM, esp_h264_enc_process(enc, &in_frame, &out_frame));
    TEST_ASSERT_EQUAL(0, out_frame.length);

    esp_h264_free(in_frame.raw_data.buffer);
    esp_h264_free(out_frame.raw_data.buffer);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
}

/** Same as above but for the dual encoder: when stream0's output buffer is too small,
 *  stream1 must be skipped entirely (its `length` cleared to 0) rather than encoded with
 *  stream0 left in a half-finished state. */
TEST_CASE("hw_enc_dual_hw_out_buf_too_small_test", "[esp_h264]")
{
    esp_h264_enc_cfg_dual_hw_t cfg = { 0 };
    cfg.cfg0.gop = 5;
    cfg.cfg0.fps = 30;
    cfg.cfg0.res.width = res_width;
    cfg.cfg0.res.height = res_height;
    cfg.cfg0.rc.bitrate = cfg.cfg0.res.width * cfg.cfg0.res.height * cfg.cfg0.fps / 20;
    cfg.cfg0.rc.qp_min = 26;
    cfg.cfg0.rc.qp_max = 26;
    cfg.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    cfg.cfg1.gop = 5;
    cfg.cfg1.fps = 30;
    cfg.cfg1.res.width = res_width1;
    cfg.cfg1.res.height = res_height1;
    cfg.cfg1.rc.bitrate = cfg.cfg1.res.width * cfg.cfg1.res.height * cfg.cfg1.fps / 20;
    cfg.cfg1.rc.qp_min = 26;
    cfg.cfg1.rc.qp_max = 26;
    cfg.cfg1.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    esp_h264_enc_dual_handle_t enc = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_hw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_open(enc));

    esp_h264_enc_in_frame_t in_frame0 = { 0 };
    uint32_t in_len0 = (uint32_t)((float)cfg.cfg0.res.width * cfg.cfg0.res.height * ESP_H264_GET_BPP_BY_PIC_TYPE(cfg.cfg0.pic_type));
    in_frame0.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len0, &in_len0, ESP_H264_MEM_INTERNAL_DMA);
    in_frame0.raw_data.len = in_len0;
    TEST_ASSERT_NOT_NULL(in_frame0.raw_data.buffer);

    esp_h264_enc_in_frame_t in_frame1 = { 0 };
    uint32_t in_len1 = (uint32_t)((float)cfg.cfg1.res.width * cfg.cfg1.res.height * ESP_H264_GET_BPP_BY_PIC_TYPE(cfg.cfg1.pic_type));
    in_frame1.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len1, &in_len1, ESP_H264_MEM_INTERNAL_DMA);
    in_frame1.raw_data.len = in_len1;
    TEST_ASSERT_NOT_NULL(in_frame1.raw_data.buffer);

    uint32_t out_actual_size = 0;
    esp_h264_enc_out_frame_t out_frame0 = { 0 };
    out_frame0.raw_data.buffer = esp_h264_aligned_calloc(16, 1, 128, &out_actual_size, ESP_H264_MEM_INTERNAL_DMA);
    TEST_ASSERT_NOT_NULL(out_frame0.raw_data.buffer);

    esp_h264_enc_out_frame_t out_frame1 = { 0 };
    out_frame1.raw_data.buffer = esp_h264_aligned_calloc(16, 1, 128, &out_actual_size, ESP_H264_MEM_INTERNAL_DMA);
    TEST_ASSERT_NOT_NULL(out_frame1.raw_data.buffer);

    esp_h264_enc_in_frame_t *in_frame_dual[2] = { &in_frame0, &in_frame1 };
    esp_h264_enc_out_frame_t *out_frame_dual[2] = { &out_frame0, &out_frame1 };

    /* stream0's buffer is too small: stream1 must not be touched */
    out_frame0.raw_data.len = 4;
    out_frame1.raw_data.len = out_actual_size;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_MEM, esp_h264_enc_dual_process(enc, in_frame_dual, out_frame_dual));
    TEST_ASSERT_EQUAL(0, out_frame0.length);
    TEST_ASSERT_EQUAL(0, out_frame1.length);

    /* stream0's buffer is fine, stream1's is too small: stream0's result must stand */
    out_frame0.raw_data.len = out_actual_size;
    out_frame1.raw_data.len = 4;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_MEM, esp_h264_enc_dual_process(enc, in_frame_dual, out_frame_dual));
    TEST_ASSERT_GREATER_THAN(0, out_frame0.length);
    TEST_ASSERT_EQUAL(0, out_frame1.length);

    esp_h264_free(in_frame0.raw_data.buffer);
    esp_h264_free(in_frame1.raw_data.buffer);
    esp_h264_free(out_frame0.raw_data.buffer);
    esp_h264_free(out_frame1.raw_data.buffer);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_del(enc));
}

/* process_one is 0 then 1 and blocking. Stop after stream1 of pair N plus stream0 of
 * pair N+1 (stream1 of that pair never encoded), and stop after unpaired stream0.
 * Both must close/del without timeout or leak — the HW is idle once process_one returns. */
TEST_CASE("hw_enc_dual_process_one_stop_unpaired_test", "[esp_h264][process_one]")
{
    esp_h264_enc_cfg_dual_hw_t cfg = { 0 };
    cfg.cfg0.gop = 5;
    cfg.cfg0.fps = 30;
    cfg.cfg0.res.width = res_width;
    cfg.cfg0.res.height = res_height;
    cfg.cfg0.rc.bitrate = cfg.cfg0.res.width * cfg.cfg0.res.height * cfg.cfg0.fps / 20;
    cfg.cfg0.rc.qp_min = 26;
    cfg.cfg0.rc.qp_max = 26;
    cfg.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    cfg.cfg1 = cfg.cfg0;
    cfg.cfg1.res.width = res_width1;
    cfg.cfg1.res.height = res_height1;
    cfg.cfg1.rc.bitrate = cfg.cfg1.res.width * cfg.cfg1.res.height * cfg.cfg1.fps / 20;

    esp_h264_enc_dual_handle_t enc = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_hw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_open(enc));

    uint32_t in_len0 = (uint32_t)((float)cfg.cfg0.res.width * cfg.cfg0.res.height * ESP_H264_GET_BPP_BY_PIC_TYPE(cfg.cfg0.pic_type));
    uint32_t in_len1 = (uint32_t)((float)cfg.cfg1.res.width * cfg.cfg1.res.height * ESP_H264_GET_BPP_BY_PIC_TYPE(cfg.cfg1.pic_type));
    uint32_t out_len0 = in_len0;
    uint32_t out_len1 = in_len1;
    esp_h264_enc_in_frame_t in0 = { 0 };
    esp_h264_enc_in_frame_t in1 = { 0 };
    esp_h264_enc_out_frame_t out0 = { 0 };
    esp_h264_enc_out_frame_t out1 = { 0 };
    in0.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len0, &in_len0, ESP_H264_MEM_INTERNAL_DMA);
    in1.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len1, &in_len1, ESP_H264_MEM_INTERNAL_DMA);
    out0.raw_data.buffer = esp_h264_aligned_calloc(16, 1, out_len0, &out_len0, ESP_H264_MEM_INTERNAL_DMA);
    out1.raw_data.buffer = esp_h264_aligned_calloc(16, 1, out_len1, &out_len1, ESP_H264_MEM_INTERNAL_DMA);
    TEST_ASSERT_NOT_NULL(in0.raw_data.buffer);
    TEST_ASSERT_NOT_NULL(in1.raw_data.buffer);
    TEST_ASSERT_NOT_NULL(out0.raw_data.buffer);
    TEST_ASSERT_NOT_NULL(out1.raw_data.buffer);
    in0.raw_data.len = in_len0;
    in1.raw_data.len = in_len1;
    out0.raw_data.len = out_len0;
    out1.raw_data.len = out_len1;
    memset(in0.raw_data.buffer, 0x5A, in_len0);
    memset(in1.raw_data.buffer, 0xA5, in_len1);

    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_process_one(enc, 1, &in1, &out1));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_process_one(enc, 0, &in0, &out0));
    TEST_ASSERT_GREATER_THAN(0, out0.length);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_process_one(enc, 1, &in1, &out1));
    TEST_ASSERT_GREATER_THAN(0, out1.length);

    /* Stream1 of the last pair is done. Encode stream0 of the next pair, then stop
     * without stream1 — the case "enc1 finished, enc0 of the next pair has run". */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_process_one(enc, 0, &in0, &out0));
    TEST_ASSERT_GREATER_THAN(0, out0.length);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_del(enc));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_hw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_open(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_process_one(enc, 0, &in0, &out0));
    TEST_ASSERT_GREATER_THAN(0, out0.length);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_del(enc));

    esp_h264_free(in0.raw_data.buffer);
    esp_h264_free(in1.raw_data.buffer);
    esp_h264_free(out0.raw_data.buffer);
    esp_h264_free(out1.raw_data.buffer);
}

/* One 640x480 stream (to force overflow) plus one 128x128 stream. Two 640x480
 * refs do not fit in internal RAM; ref buffers are INTERNAL-only. */
static const char *process_one_overflow_case(uint8_t overflow_idx)
{
    const uint16_t large_w = 640;
    const uint16_t large_h = 480;
    const uint16_t small_w = 128;
    const uint16_t small_h = 128;
    const uint32_t small_out = 1200;
    static char fail_buf[80];
    const char *fail = NULL;
    esp_h264_enc_dual_handle_t enc = NULL;
    uint8_t *full0 = NULL;
    uint8_t *full1 = NULL;
    uint8_t *small_buf = NULL;
    esp_h264_enc_in_frame_t in0 = { 0 };
    esp_h264_enc_in_frame_t in1 = { 0 };
    esp_h264_enc_out_frame_t out0 = { 0 };
    esp_h264_enc_out_frame_t out1 = { 0 };
    uint32_t in_len0 = 0;
    uint32_t in_len1 = 0;
    uint32_t full0_len = 0;
    uint32_t full1_len = 0;
    uint32_t small_actual = 0;
    uint16_t w0 = (overflow_idx == 0) ? large_w : small_w;
    uint16_t h0 = (overflow_idx == 0) ? large_h : small_h;
    uint16_t w1 = (overflow_idx == 1) ? large_w : small_w;
    uint16_t h1 = (overflow_idx == 1) ? large_h : small_h;

    esp_h264_enc_cfg_dual_hw_t cfg = { 0 };
    cfg.cfg0.gop = 30;
    cfg.cfg0.fps = 30;
    cfg.cfg0.res.width = w0;
    cfg.cfg0.res.height = h0;
    cfg.cfg0.rc.bitrate = (uint32_t)w0 * h0 * cfg.cfg0.fps / 2;
    cfg.cfg0.rc.qp_min = 1;
    cfg.cfg0.rc.qp_max = 1;
    cfg.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    cfg.cfg1 = cfg.cfg0;
    cfg.cfg1.res.width = w1;
    cfg.cfg1.res.height = h1;
    cfg.cfg1.rc.bitrate = (uint32_t)w1 * h1 * cfg.cfg1.fps / 2;

    if (esp_h264_enc_dual_hw_new(&cfg, &enc) != ESP_H264_ERR_OK) {
        fail = "dual_hw_new";
        goto cleanup;
    }
    if (esp_h264_enc_dual_open(enc) != ESP_H264_ERR_OK) {
        fail = "dual_open";
        goto cleanup;
    }

    in_len0 = (uint32_t)((float)w0 * h0 * ESP_H264_GET_BPP_BY_PIC_TYPE(cfg.cfg0.pic_type));
    in_len1 = (uint32_t)((float)w1 * h1 * ESP_H264_GET_BPP_BY_PIC_TYPE(cfg.cfg1.pic_type));
    in0.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len0, &in_len0, ESP_H264_MEM_SPIRAM);
    in1.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len1, &in_len1, ESP_H264_MEM_SPIRAM);
    full0 = esp_h264_aligned_calloc(16, 1, in_len0, &full0_len, ESP_H264_MEM_SPIRAM);
    full1 = esp_h264_aligned_calloc(16, 1, in_len1, &full1_len, ESP_H264_MEM_SPIRAM);
    small_buf = esp_h264_aligned_calloc(16, 1, small_out, &small_actual, ESP_H264_MEM_SPIRAM);
    if (!in0.raw_data.buffer || !in1.raw_data.buffer || !full0 || !full1 || !small_buf) {
        fail = "alloc";
        goto cleanup;
    }
    in0.raw_data.len = in_len0;
    in1.raw_data.len = in_len1;

    out0.raw_data.buffer = full0;
    out0.raw_data.len = full0_len;
    out1.raw_data.buffer = full1;
    out1.raw_data.len = full1_len;
    if (read_enc_cb(&in0, w0, h0, cfg.cfg0.pic_type) <= 0 ||
            esp_h264_enc_dual_process_one(enc, 0, &in0, &out0) != ESP_H264_ERR_OK ||
            out0.frame_type != ESP_H264_FRAME_TYPE_IDR) {
        fail = "pair0 stream0 idr";
        goto cleanup;
    }
    if (read_enc_cb(&in1, w1, h1, cfg.cfg1.pic_type) <= 0 ||
            esp_h264_enc_dual_process_one(enc, 1, &in1, &out1) != ESP_H264_ERR_OK ||
            out1.frame_type != ESP_H264_FRAME_TYPE_IDR) {
        fail = "pair0 stream1 idr";
        goto cleanup;
    }

    if (overflow_idx == 0) {
        esp_h264_err_t ret;
        out0.raw_data.buffer = small_buf;
        out0.raw_data.len = small_actual;
        if (read_enc_cb(&in0, w0, h0, cfg.cfg0.pic_type) <= 0) {
            fail = "fill stream0";
            goto cleanup;
        }
        ret = esp_h264_enc_dual_process_one(enc, 0, &in0, &out0);
        if (ret != ESP_H264_ERR_OVERFLOW) {
            snprintf(fail_buf, sizeof(fail_buf), "stream0 overflow ret=%d len=%u", (int)ret, (unsigned)out0.length);
            fail = fail_buf;
            goto cleanup;
        }
        if (esp_h264_enc_dual_process_one(enc, 0, &in0, &out0) != ESP_H264_ERR_ARG) {
            fail = "stream0 retry";
            goto cleanup;
        }
        out1.raw_data.buffer = full1;
        out1.raw_data.len = full1_len;
        if (read_enc_cb(&in1, w1, h1, cfg.cfg1.pic_type) <= 0 ||
                esp_h264_enc_dual_process_one(enc, 1, &in1, &out1) != ESP_H264_ERR_OK) {
            fail = "stream1 after stream0 overflow";
            goto cleanup;
        }
    } else {
        if (read_enc_cb(&in0, w0, h0, cfg.cfg0.pic_type) <= 0 ||
                esp_h264_enc_dual_process_one(enc, 0, &in0, &out0) != ESP_H264_ERR_OK ||
                out0.frame_type != ESP_H264_FRAME_TYPE_P) {
            fail = "stream0 p before stream1 overflow";
            goto cleanup;
        }
        esp_h264_err_t ret;
        out1.raw_data.buffer = small_buf;
        out1.raw_data.len = small_actual;
        if (read_enc_cb(&in1, w1, h1, cfg.cfg1.pic_type) <= 0) {
            fail = "fill stream1";
            goto cleanup;
        }
        ret = esp_h264_enc_dual_process_one(enc, 1, &in1, &out1);
        if (ret != ESP_H264_ERR_OVERFLOW) {
            snprintf(fail_buf, sizeof(fail_buf), "stream1 overflow ret=%d len=%u", (int)ret, (unsigned)out1.length);
            fail = fail_buf;
            goto cleanup;
        }
    }

    out0.raw_data.buffer = full0;
    out0.raw_data.len = full0_len;
    out1.raw_data.buffer = full1;
    out1.raw_data.len = full1_len;
    if (read_enc_cb(&in0, w0, h0, cfg.cfg0.pic_type) <= 0 ||
            esp_h264_enc_dual_process_one(enc, 0, &in0, &out0) != ESP_H264_ERR_OK ||
            out0.frame_type != ESP_H264_FRAME_TYPE_IDR) {
        fail = "next pair stream0 idr";
        goto cleanup;
    }
    if (read_enc_cb(&in1, w1, h1, cfg.cfg1.pic_type) <= 0 ||
            esp_h264_enc_dual_process_one(enc, 1, &in1, &out1) != ESP_H264_ERR_OK ||
            out1.frame_type != ESP_H264_FRAME_TYPE_IDR) {
        fail = "next pair stream1 idr";
        goto cleanup;
    }

cleanup:
    if (in0.raw_data.buffer) {
        esp_h264_free(in0.raw_data.buffer);
    }
    if (in1.raw_data.buffer) {
        esp_h264_free(in1.raw_data.buffer);
    }
    if (full0) {
        esp_h264_free(full0);
    }
    if (full1) {
        esp_h264_free(full1);
    }
    if (small_buf) {
        esp_h264_free(small_buf);
    }
    if (enc) {
        (void)esp_h264_enc_dual_close(enc);
        (void)esp_h264_enc_dual_del(enc);
    }
    return fail;
}

TEST_CASE("hw_enc_dual_process_one_overflow_forces_idr_test", "[esp_h264][process_one]")
{
    const char *fail0 = process_one_overflow_case(0);
    TEST_ASSERT_NULL_MESSAGE(fail0, fail0);
    const char *fail1 = process_one_overflow_case(1);
    TEST_ASSERT_NULL_MESSAGE(fail1, fail1);
}

TEST_CASE("hw_enc_dual_process_one_fatal_resets_pair_test", "[esp_h264][process_one]")
{
    esp_h264_enc_cfg_dual_hw_t cfg = { 0 };
    cfg.cfg0.gop = 30;
    cfg.cfg0.fps = 30;
    cfg.cfg0.res.width = res_width;
    cfg.cfg0.res.height = res_height;
    cfg.cfg0.rc.bitrate = cfg.cfg0.res.width * cfg.cfg0.res.height * cfg.cfg0.fps / 20;
    cfg.cfg0.rc.qp_min = 26;
    cfg.cfg0.rc.qp_max = 26;
    cfg.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    cfg.cfg1 = cfg.cfg0;
    cfg.cfg1.res.width = res_width1;
    cfg.cfg1.res.height = res_height1;
    cfg.cfg1.rc.bitrate = cfg.cfg1.res.width * cfg.cfg1.res.height * cfg.cfg1.fps / 20;

    esp_h264_enc_dual_handle_t enc = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_hw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_open(enc));

    uint32_t in_len0 = (uint32_t)((float)cfg.cfg0.res.width * cfg.cfg0.res.height * ESP_H264_GET_BPP_BY_PIC_TYPE(cfg.cfg0.pic_type));
    uint32_t in_len1 = (uint32_t)((float)cfg.cfg1.res.width * cfg.cfg1.res.height * ESP_H264_GET_BPP_BY_PIC_TYPE(cfg.cfg1.pic_type));
    uint32_t full0_len = 0;
    uint32_t full1_len = 0;
    uint32_t tiny_len = 0;
    esp_h264_enc_in_frame_t in0 = { 0 };
    esp_h264_enc_in_frame_t in1 = { 0 };
    esp_h264_enc_out_frame_t out0 = { 0 };
    esp_h264_enc_out_frame_t out1 = { 0 };
    in0.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len0, &in_len0, ESP_H264_MEM_INTERNAL_DMA);
    in1.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len1, &in_len1, ESP_H264_MEM_INTERNAL_DMA);
    uint8_t *full0 = esp_h264_aligned_calloc(16, 1, in_len0, &full0_len, ESP_H264_MEM_INTERNAL_DMA);
    uint8_t *full1 = esp_h264_aligned_calloc(16, 1, in_len1, &full1_len, ESP_H264_MEM_INTERNAL_DMA);
    uint8_t *tiny = esp_h264_aligned_calloc(16, 1, 16, &tiny_len, ESP_H264_MEM_INTERNAL_DMA);
    TEST_ASSERT_NOT_NULL(in0.raw_data.buffer);
    TEST_ASSERT_NOT_NULL(in1.raw_data.buffer);
    TEST_ASSERT_NOT_NULL(full0);
    TEST_ASSERT_NOT_NULL(full1);
    TEST_ASSERT_NOT_NULL(tiny);
    in0.raw_data.len = in_len0;
    in1.raw_data.len = in_len1;
    memset(in0.raw_data.buffer, 0x5A, in_len0);
    memset(in1.raw_data.buffer, 0xA5, in_len1);

    /* Pair 0: both streams encode IDR normally. */
    out0.raw_data.buffer = full0;
    out0.raw_data.len = full0_len;
    out1.raw_data.buffer = full1;
    out1.raw_data.len = full1_len;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_process_one(enc, 0, &in0, &out0));
    TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_IDR, out0.frame_type);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_process_one(enc, 1, &in1, &out1));
    TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_IDR, out1.frame_type);

    /* Pair 1: stream 0 fails before HW start with a 4-byte output buffer (ESP_H264_ERR_MEM).
     * That aborts the pair and resets the next expected index to 0 as IDR. */
    out0.raw_data.buffer = tiny;
    out0.raw_data.len = 4;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_MEM, esp_h264_enc_dual_process_one(enc, 0, &in0, &out0));
    TEST_ASSERT_EQUAL_UINT32(0, out0.length);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_process_one(enc, 1, &in1, &out1));

    /* Pair 2: restarts cleanly from stream 0 IDR on both streams. */
    out0.raw_data.buffer = full0;
    out0.raw_data.len = full0_len;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_process_one(enc, 0, &in0, &out0));
    TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_IDR, out0.frame_type);
    TEST_ASSERT_GREATER_THAN(0, out0.length);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_process_one(enc, 1, &in1, &out1));
    TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_IDR, out1.frame_type);
    TEST_ASSERT_GREATER_THAN(0, out1.length);

    esp_h264_free(in0.raw_data.buffer);
    esp_h264_free(in1.raw_data.buffer);
    esp_h264_free(full0);
    esp_h264_free(full1);
    esp_h264_free(tiny);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_del(enc));
}

/* Round-trip test: feed every HW-encoded frame straight into the independent SW (tinyh264)
 * decoder. This is the strongest available check that the HW encoder produces a
 * spec-compliant bitstream (correct SPS/PPS, level_idc, slice headers, AUD, etc.), since
 * a real 3rd-party decoder implementation must be able to parse it without errors. */
TEST_CASE("hw_enc_sw_dec_roundtrip_test", "[esp_h264]")
{
    esp_h264_enc_cfg_hw_t enc_cfg = { 0 };
    enc_cfg.gop = 4;
    enc_cfg.fps = 30;
    enc_cfg.res.width = res_width;
    enc_cfg.res.height = res_height;
    enc_cfg.rc.bitrate = enc_cfg.res.width * enc_cfg.res.height * enc_cfg.fps / 10;
    enc_cfg.rc.qp_min = 15;
    enc_cfg.rc.qp_max = 30;
    enc_cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    esp_h264_enc_handle_t enc = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_new(&enc_cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));

    esp_h264_dec_cfg_sw_t dec_cfg = { 0 };
    dec_cfg.pic_type = ESP_H264_RAW_FMT_I420;
    esp_h264_dec_handle_t dec = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

    esp_h264_enc_in_frame_t in_frame = { 0 };
    uint32_t in_len = (uint32_t)((float)enc_cfg.res.width * enc_cfg.res.height * ESP_H264_GET_BPP_BY_PIC_TYPE(enc_cfg.pic_type));
    in_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len, &in_len, ESP_H264_MEM_INTERNAL_DMA);
    in_frame.raw_data.len = in_len;
    TEST_ASSERT_NOT_NULL(in_frame.raw_data.buffer);

    esp_h264_enc_out_frame_t out_frame = { 0 };
    uint32_t out_buf_len = in_len;
    out_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, out_buf_len, &out_buf_len, ESP_H264_MEM_INTERNAL_DMA);
    out_frame.raw_data.len = out_buf_len;
    TEST_ASSERT_NOT_NULL(out_frame.raw_data.buffer);

    uint32_t expect_dec_size = (uint32_t)enc_cfg.res.width * enc_cfg.res.height
                               + ((uint32_t)enc_cfg.res.width * enc_cfg.res.height >> 1);
    int frame_count = 0;
    int decoded_pic_count = 0;

    while (1) {
        int ret_w = read_enc_cb(&in_frame, enc_cfg.res.width, enc_cfg.res.height, enc_cfg.pic_type);
        if (ret_w <= 0) {
            break;
        }
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in_frame, &out_frame));
        TEST_ASSERT_GREATER_THAN(0, out_frame.length);
        if (frame_count == 0) {
            TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_IDR, out_frame.frame_type);
        }

        /* Feed the just-encoded bitstream straight into the SW decoder, one NAL unit at a time */
        esp_h264_dec_in_frame_t dec_in = { 0 };
        dec_in.raw_data.buffer = out_frame.raw_data.buffer;
        dec_in.raw_data.len = out_frame.length;
        while (dec_in.raw_data.len > 0) {
            esp_h264_dec_out_frame_t dec_out = { 0 };
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_process(dec, &dec_in, &dec_out));
            TEST_ASSERT_GREATER_THAN(0, dec_in.consume);
            dec_in.raw_data.buffer += dec_in.consume;
            dec_in.raw_data.len -= dec_in.consume;
            if (dec_out.out_size > 0) {
                TEST_ASSERT_EQUAL(expect_dec_size, dec_out.out_size);
                decoded_pic_count++;
            }
        }
        frame_count++;
    }
    /* Sanity: the input pattern must have produced more than one frame, so both an IDR and
     * at least one P frame went through the encode->decode round trip. */
    TEST_ASSERT_GREATER_THAN(1, frame_count);
    /* Every encoded access unit must decode into exactly one displayable picture: nothing
     * dropped, nothing stuck waiting for more data. */
    TEST_ASSERT_EQUAL(frame_count, decoded_pic_count);

    esp_h264_resolution_t dec_res = { 0 };
    esp_h264_dec_param_sw_handle_t dec_param_hd = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_get_param_hd(dec, &dec_param_hd));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_get_resolution(dec_param_hd, &dec_res));
    TEST_ASSERT_EQUAL(enc_cfg.res.width, dec_res.width);
    TEST_ASSERT_EQUAL(enc_cfg.res.height, dec_res.height);

    esp_h264_free(in_frame.raw_data.buffer);
    esp_h264_free(out_frame.raw_data.buffer);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
}

#if CONFIG_ESP_REV_MIN_FULL >= 300
static void gray_roundtrip(bool adaptive)
{
    const uint16_t width = 128;
    const uint16_t height = 128;
    const uint32_t y_size = (uint32_t)width * height;
    const uint32_t chroma_size = y_size >> 2;
    esp_h264_enc_cfg_hw_t enc_cfg = {
        .pic_type = ESP_H264_RAW_FMT_GREY,
        .gop = 4,
        .fps = 30,
        .res = {
            .width = width,
            .height = height,
        },
        .rc = {
            .bitrate = width * height * 30 / 10,
            .qp_min = adaptive ? 20 : 26,
            .qp_max = adaptive ? 35 : 26,
        },
    };
    esp_h264_enc_handle_t enc = NULL;
    esp_h264_dec_handle_t dec = NULL;
    esp_h264_enc_in_frame_t in_frame = {0};
    esp_h264_enc_out_frame_t out_frame = {0};
    uint32_t in_len = y_size;
    uint32_t out_len = y_size;

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_new(&enc_cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));
    esp_h264_dec_cfg_sw_t dec_cfg = {
        .pic_type = ESP_H264_RAW_FMT_I420,
    };
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

    in_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len, &in_len,
                               ESP_H264_MEM_INTERNAL_DMA);
    out_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, out_len, &out_len,
                                ESP_H264_MEM_INTERNAL_DMA);
    TEST_ASSERT_NOT_NULL(in_frame.raw_data.buffer);
    TEST_ASSERT_NOT_NULL(out_frame.raw_data.buffer);
    in_frame.raw_data.len = in_len;
    out_frame.raw_data.len = out_len;

    esp_h264_enc_param_hw_handle_t param = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_get_param_hd(enc, &param));
    for (uint32_t frame = 0; frame < (adaptive ? 20u : 7u); ++frame) {
        if (adaptive && frame == 4) {
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_set_fps(&param->base, 24));
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_set_bitrate(&param->base, 200000));
            uint8_t fps = 0;
            uint32_t bitrate = 0;
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_get_fps(&param->base, &fps));
            TEST_ASSERT_EQUAL_UINT8(24, fps);
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_get_bitrate(&param->base, &bitrate));
            TEST_ASSERT_EQUAL_UINT32(200000, bitrate);
        }
        if (frame == 5 || frame == 6) {
            memset(in_frame.raw_data.buffer, frame == 5 ? 16 : 235, y_size);
        } else {
            for (uint32_t y = 0; y < height; ++y) {
                for (uint32_t x = 0; x < width; ++x) {
                    in_frame.raw_data.buffer[y * width + x] =
                        (uint8_t)(16 + ((x * 3 + y * 5 + frame * 7) % 220));
                }
            }
        }
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK,
                          esp_h264_enc_process(enc, &in_frame, &out_frame));
        size_t bad_off = 0;
        TEST_ASSERT_FALSE(esp_h264_test_annexb_has_forbidden_sequence(
                              out_frame.raw_data.buffer, out_frame.length, &bad_off));

        esp_h264_dec_in_frame_t dec_in = {
            .raw_data = {
                .buffer = out_frame.raw_data.buffer,
                .len = out_frame.length,
            },
        };
        bool decoded = false;
        while (dec_in.raw_data.len > 0) {
            esp_h264_dec_out_frame_t dec_out = {0};
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK,
                              esp_h264_dec_process(dec, &dec_in, &dec_out));
            TEST_ASSERT_GREATER_THAN(0, dec_in.consume);
            dec_in.raw_data.buffer += dec_in.consume;
            dec_in.raw_data.len -= dec_in.consume;
            if (dec_out.out_size > 0) {
                decoded = true;
                TEST_ASSERT_EQUAL(y_size + 2 * chroma_size, dec_out.out_size);
                uint32_t y_sad = 0;
                for (uint32_t i = 0; i < y_size; ++i) {
                    int diff = (int)dec_out.outbuf[i] - (int)in_frame.raw_data.buffer[i];
                    y_sad += (uint32_t)abs(diff);
                }
                TEST_ASSERT_LESS_OR_EQUAL(y_size * (adaptive ? 20 : 12), y_sad);
                for (uint32_t i = y_size; i < y_size + 2 * chroma_size; ++i) {
                    TEST_ASSERT_EQUAL_UINT8(128, dec_out.outbuf[i]);
                }
            }
        }
        TEST_ASSERT_TRUE(decoded);
    }

    esp_h264_free(in_frame.raw_data.buffer);
    esp_h264_free(out_frame.raw_data.buffer);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
}

TEST_CASE("hw_gray_sw_dec_neutral_chroma_test", "[esp_h264][gray]")
{
    gray_roundtrip(false);
}

TEST_CASE("hw_gray_adaptive_rc_roundtrip_test", "[esp_h264][gray]")
{
    gray_roundtrip(true);
}

/* Decode each access unit independently of the frame-size/performance counters.
 * A successful encoder return is not sufficient: every U and V sample must
 * be neutral, and exactly one complete picture must reach the decoder. */
static const char *gray_check_decoded_frame(esp_h264_dec_handle_t dec, const esp_h264_enc_out_frame_t *out,
        const uint8_t *y_input, uint32_t y_size, uint32_t max_mae)
{
    if (out->length == 0 || out->length > out->raw_data.len) {
        return "invalid encoded length";
    }
    size_t bad_off = 0;
    if (esp_h264_test_annexb_has_forbidden_sequence(out->raw_data.buffer, out->length, &bad_off)) {
        return "forbidden Annex-B byte sequence";
    }
    esp_h264_dec_in_frame_t in = {
        .raw_data = {.buffer = out->raw_data.buffer, .len = out->length},
    };
    unsigned decoded = 0;
    while (in.raw_data.len > 0) {
        esp_h264_dec_out_frame_t pic = {0};
        esp_h264_err_t ret = esp_h264_dec_process(dec, &in, &pic);
        if (ret != ESP_H264_ERR_OK) {
            printf("GREY decoder status=%d encoded_bytes=%u remaining_bytes=%u\n",
                   (int)ret, (unsigned)out->length, (unsigned)in.raw_data.len);
            return "decoder rejected encoder output";
        }
        if (in.consume == 0 || in.consume > in.raw_data.len) {
            return "invalid decoder consumption";
        }
        in.raw_data.buffer += in.consume;
        in.raw_data.len -= in.consume;
        if (pic.out_size == 0) {
            continue;
        }
        if (pic.out_size != y_size + y_size / 2 || pic.outbuf == NULL) {
            return "invalid decoded picture";
        }
        uint32_t sad = 0;
        for (uint32_t i = 0; i < y_size; i++) {
            sad += abs((int)pic.outbuf[i] - y_input[i]);
        }
        if (sad > y_size * max_mae) {
            return "luma error exceeds tolerance";
        }
        for (uint32_t i = y_size; i < pic.out_size; i++) {
            if (pic.outbuf[i] != 128) {
                printf("GREY chroma mismatch: sample=%u plane=%c value=%u\n",
                       (unsigned)(i - y_size), i < y_size + y_size / 4 ? 'U' : 'V', pic.outbuf[i]);
                return "non-neutral chroma";
            }
        }
        decoded++;
    }
    return decoded == 1 ? NULL : "expected exactly one decoded picture";
}

typedef struct {
    uint16_t width;
    uint16_t height;
    uint8_t qp;
    uint8_t gop;
    uint32_t in_caps;
    uint32_t out_caps;
    bool export_stream;
} gray_matrix_case_t;

static uint32_t gray_fill_pattern(uint8_t *data, uint16_t width, uint16_t height, unsigned frame)
{
    uint32_t size = (uint32_t)width * height;
    switch (frame % 5) {
    case 0:
        /* Smooth moving image with both low and high luma values. */
        for (uint32_t y = 0; y < height; y++) {
            for (uint32_t x = 0; x < width; x++) {
                data[y * width + x] = (uint8_t)(16 + (x * 3 + y * 5 + frame * 7) % 220);
            }
        }
        return 40;
    case 1:
        memset(data, 16, size);
        return 12;
    case 2:
        memset(data, 235, size);
        return 12;
    case 3:
        /* High-contrast spatial structure and an abrupt scene change. */
        for (uint32_t y = 0; y < height; y++) {
            for (uint32_t x = 0; x < width; x++) {
                data[y * width + x] = ((x / 8 + y / 8 + frame) & 1) ? 235 : 16;
            }
        }
        return 70;
    default: {
        /* Deterministic noise; use high PRNG bits rather than the short
         * repeating low-byte sequence of a linear congruential generator. */
        uint32_t noise = 0x12345678u ^ frame;
        for (uint32_t i = 0; i < size; i++) {
            noise = noise * 1664525u + 1013904223u;
            data[i] = (uint8_t)(noise >> 24);
        }
        return 80;
    }
    }
}

static void gray_matrix_roundtrip(const gray_matrix_case_t *tc)
{
    const uint32_t y_size = (uint32_t)tc->width * tc->height;
    /* Run both flat extremes, structured and noisy pictures, plus at least
     * one repeated IDR boundary (GOP=1 included). */
    const unsigned frames = tc->gop < 5 ? 5 : tc->gop + 1;
    esp_h264_enc_cfg_hw_t cfg = {
        .pic_type = ESP_H264_RAW_FMT_GREY,
        .gop = tc->gop,
        .fps = 30,
        .res = {.width = tc->width, .height = tc->height},
        .rc = {.bitrate = 4 * 1000 * 1000, .qp_min = tc->qp, .qp_max = tc->qp},
    };
    esp_h264_enc_handle_t enc = NULL;
    esp_h264_dec_handle_t dec = NULL;
    esp_h264_enc_in_frame_t in = {0};
    esp_h264_enc_out_frame_t out = {0};
    bool enc_open = false;
    bool dec_open = false;
    const char *failure = NULL;
    unsigned frame = 0;
#define GRAY_REQUIRE(condition) do { \
        if (!(condition)) { \
            failure = #condition; \
            goto cleanup; \
        } \
    } while (0)
    uint32_t in_len = y_size;
    /* Allow worst-case noise and emulation-prevention growth (particularly
     * at low QP), plus room for the headers. */
    uint32_t out_len = y_size * 2 + 1024;
    printf("GREY roundtrip %ux%u QP=%u GOP=%u in_caps=0x%x out_caps=0x%x\n",
           tc->width, tc->height, tc->qp, tc->gop, (unsigned)tc->in_caps, (unsigned)tc->out_caps);
    in.raw_data.buffer = esp_h264_aligned_malloc(16, 1, in_len, &in_len, tc->in_caps);
    out.raw_data.buffer = esp_h264_aligned_malloc(16, 1, out_len, &out_len, tc->out_caps);
    GRAY_REQUIRE(in.raw_data.buffer != NULL);
    GRAY_REQUIRE(out.raw_data.buffer != NULL);
    in.raw_data.len = in_len;
    out.raw_data.len = out_len;
    GRAY_REQUIRE(esp_h264_enc_hw_new(&cfg, &enc) == ESP_H264_ERR_OK);
    GRAY_REQUIRE(esp_h264_enc_open(enc) == ESP_H264_ERR_OK);
    enc_open = true;
    esp_h264_dec_cfg_sw_t dec_cfg = {.pic_type = ESP_H264_RAW_FMT_I420};
    GRAY_REQUIRE(esp_h264_dec_sw_new(&dec_cfg, &dec) == ESP_H264_ERR_OK);
    GRAY_REQUIRE(esp_h264_dec_open(dec) == ESP_H264_ERR_OK);
    dec_open = true;
    if (tc->export_stream) {
        printf("GRAY_STREAM_BEGIN %u %u %u\n", tc->width, tc->height, frames);
    }
    for (frame = 0; frame < frames; frame++) {
        printf("GREY frame %u\n", frame);
        uint32_t max_mae = gray_fill_pattern(in.raw_data.buffer, tc->width, tc->height, frame);
        /* Deliberately dirty the output cache before DMA writes. The decoder
         * consumes the same buffer after the CPU bitstream patch. */
        memset(out.raw_data.buffer, 0xa5, out_len);
        GRAY_REQUIRE(esp_h264_enc_process(enc, &in, &out) == ESP_H264_ERR_OK);
        GRAY_REQUIRE(out.frame_type == (frame % tc->gop == 0 ? ESP_H264_FRAME_TYPE_IDR : ESP_H264_FRAME_TYPE_P));
        GRAY_REQUIRE(out.length > 0 && out.length <= out.raw_data.len);
        if (tc->export_stream) {
            /* Bounded lines allow USB/UART logs to be reconstructed without
             * any board filesystem or binary-mode serial dependency. */
            for (uint32_t i = 0; i < out.length;) {
                char line[2 * 48 + 1];
                uint32_t chunk = out.length - i;
                if (chunk > 48) {
                    chunk = 48;
                }
                static const char hex[] = "0123456789abcdef";
                for (uint32_t j = 0; j < chunk; j++) {
                    uint8_t byte = out.raw_data.buffer[i + j];
                    line[2 * j] = hex[byte >> 4];
                    line[2 * j + 1] = hex[byte & 15];
                }
                line[2 * chunk] = 0;
                printf("GRAY_STREAM_HEX %s\n", line);
                i += chunk;
            }
        }
        failure = gray_check_decoded_frame(dec, &out, in.raw_data.buffer, y_size, max_mae);
        if (failure != NULL) {
            goto cleanup;
        }
    }
    if (tc->export_stream) {
        printf("GRAY_STREAM_END\n");
    }
cleanup:
    if (dec_open && esp_h264_dec_close(dec) != ESP_H264_ERR_OK && failure == NULL) {
        failure = "decoder close failed";
    }
    if (dec != NULL && esp_h264_dec_del(dec) != ESP_H264_ERR_OK && failure == NULL) {
        failure = "decoder deletion failed";
    }
    if (enc_open && esp_h264_enc_close(enc) != ESP_H264_ERR_OK && failure == NULL) {
        failure = "encoder close failed";
    }
    if (enc != NULL && esp_h264_enc_del(enc) != ESP_H264_ERR_OK && failure == NULL) {
        failure = "encoder deletion failed";
    }
    esp_h264_free(in.raw_data.buffer);
    esp_h264_free(out.raw_data.buffer);
#undef GRAY_REQUIRE
    if (failure != NULL) {
        char message[160];
        snprintf(message, sizeof(message), "GREY %ux%u QP=%u GOP=%u frame=%u: %s",
                 tc->width, tc->height, tc->qp, tc->gop, frame, failure);
        TEST_FAIL_MESSAGE(message);
    }
}

TEST_CASE("hw_gray_roundtrip_qp_gop_cache_matrix_test", "[esp_h264][gray]")
{
    const gray_matrix_case_t cases[] = {
        {128, 128, 18, 1, ESP_H264_MEM_INTERNAL_DMA, ESP_H264_MEM_INTERNAL_DMA, false},
        {128, 128, 26, 4, ESP_H264_MEM_INTERNAL_DMA, ESP_H264_MEM_SPIRAM, false},
        {128, 128, 40, 8, ESP_H264_MEM_SPIRAM, ESP_H264_MEM_INTERNAL_DMA, false},
        {128, 128, 51, 4, ESP_H264_MEM_SPIRAM, ESP_H264_MEM_SPIRAM, false},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        gray_matrix_roundtrip(&cases[i]);
    }
}

TEST_CASE("hw_gray_1080p_neutral_chroma_roundtrip_test", "[esp_h264][gray]")
{
    /* Coded MB-aligned 1080p size, separate from the unmodified performance test. */
    const gray_matrix_case_t tc = {1920, 1088, 26, 4, ESP_H264_MEM_SPIRAM, ESP_H264_MEM_SPIRAM, false};
    gray_matrix_roundtrip(&tc);
}

#ifndef IDF_CI_BUILD
/* The independent FFmpeg verifier is a local host tool. Keep its serial
 * export out of the CI firmware and out of local run-all selections. */
TEST_CASE("hw_gray_ffmpeg_export_test", "[esp_h264][gray_export][ignore]")
{
    const gray_matrix_case_t tc = {128, 128, 26, 4, ESP_H264_MEM_SPIRAM, ESP_H264_MEM_SPIRAM, true};
    gray_matrix_roundtrip(&tc);
}
#endif

static void gray_dual_roundtrip(bool one, int color_stream)
{
    const uint16_t width = 128;
    const uint16_t height = 128;
    const uint32_t y_size = (uint32_t)width * height;
    const uint32_t chroma_size = y_size >> 2;
    esp_h264_enc_cfg_hw_t stream_cfg = {
        .pic_type = ESP_H264_RAW_FMT_GREY,
        .gop = 4,
        .fps = 30,
        .res = {
            .width = width,
            .height = height,
        },
        .rc = {
            .bitrate = width * height * 30 / 10,
            .qp_min = 26,
            .qp_max = 26,
        },
    };
    esp_h264_enc_cfg_dual_hw_t enc_cfg = {
        .cfg0 = stream_cfg,
        .cfg1 = stream_cfg,
    };
    if (color_stream == 0) {
        enc_cfg.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    } else if (color_stream == 1) {
        enc_cfg.cfg1.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    }
    esp_h264_enc_dual_handle_t enc = NULL;
    esp_h264_dec_handle_t dec[2] = {NULL, NULL};
    esp_h264_enc_in_frame_t in_frame[2] = {0};
    esp_h264_enc_out_frame_t out_frame[2] = {0};
    esp_h264_enc_in_frame_t *in_ptr[2] = {&in_frame[0], &in_frame[1]};
    esp_h264_enc_out_frame_t *out_ptr[2] = {&out_frame[0], &out_frame[1]};

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_hw_new(&enc_cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_open(enc));
    esp_h264_dec_cfg_sw_t dec_cfg = {
        .pic_type = ESP_H264_RAW_FMT_I420,
    };
    for (int stream = 0; stream < 2; ++stream) {
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec[stream]));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec[stream]));
        uint32_t in_len = stream == color_stream ? y_size + chroma_size * 2 : y_size;
        uint32_t out_len = y_size;
        in_frame[stream].raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len, &in_len,
                                           ESP_H264_MEM_INTERNAL_DMA);
        out_frame[stream].raw_data.buffer = esp_h264_aligned_calloc(16, 1, out_len, &out_len,
                                            ESP_H264_MEM_INTERNAL_DMA);
        TEST_ASSERT_NOT_NULL(in_frame[stream].raw_data.buffer);
        TEST_ASSERT_NOT_NULL(out_frame[stream].raw_data.buffer);
        in_frame[stream].raw_data.len = in_len;
        out_frame[stream].raw_data.len = out_len;
    }

    for (uint32_t frame = 0; frame < 5; ++frame) {
        for (int stream = 0; stream < 2; ++stream) {
            if (stream == color_stream) {
                /* Packed O_UYY_E_VYY: odd rows carry U, even rows V.
                 * Non-neutral chroma catches accidentally patching the color stream. */
                uint8_t *packed = in_frame[stream].raw_data.buffer;
                for (uint32_t y = 0; y < height; y++) {
                    uint8_t c = (y & 1) ? 192 : 64;
                    for (uint32_t x = 0; x < width; x += 2) {
                        *packed++ = c;
                        *packed++ = 128;
                        *packed++ = 128;
                    }
                }
                continue;
            }
            for (uint32_t y = 0; y < height; ++y) {
                for (uint32_t x = 0; x < width; ++x) {
                    in_frame[stream].raw_data.buffer[y * width + x] =
                        (uint8_t)(16 + ((x * 3 + y * 5 + frame * 7 + stream * 11) % 220));
                }
            }
        }
        /* Exercise dirty output lines in both DMA destinations. */
        for (int stream = 0; stream < 2; ++stream) {
            memset(out_frame[stream].raw_data.buffer, stream == 0 ? 0xa5 : 0x5a,
                   out_frame[stream].raw_data.len);
        }
        if (one) {
            TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_process_one(enc, 1, in_ptr[1], out_ptr[1]));
            for (int stream = 0; stream < 2; ++stream) {
                TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_process_one(enc, stream, in_ptr[stream], out_ptr[stream]));
            }
        } else {
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_process(enc, in_ptr, out_ptr));
        }
        for (int stream = 0; stream < 2; ++stream) {
            TEST_ASSERT_EQUAL(frame % stream_cfg.gop == 0 ? ESP_H264_FRAME_TYPE_IDR : ESP_H264_FRAME_TYPE_P,
                              out_frame[stream].frame_type);
            esp_h264_dec_in_frame_t dec_in = {
                .raw_data = {
                    .buffer = out_frame[stream].raw_data.buffer,
                    .len = out_frame[stream].length,
                },
            };
            bool decoded = false;
            while (dec_in.raw_data.len > 0) {
                esp_h264_dec_out_frame_t dec_out = {0};
                TEST_ASSERT_EQUAL(ESP_H264_ERR_OK,
                                  esp_h264_dec_process(dec[stream], &dec_in, &dec_out));
                TEST_ASSERT_GREATER_THAN(0, dec_in.consume);
                dec_in.raw_data.buffer += dec_in.consume;
                dec_in.raw_data.len -= dec_in.consume;
                if (dec_out.out_size > 0) {
                    decoded = true;
                    TEST_ASSERT_EQUAL(y_size + 2 * chroma_size, dec_out.out_size);
                    uint32_t y_sad = 0;
                    for (uint32_t i = 0; i < y_size; ++i) {
                        int expected = stream == color_stream ? 128 : in_frame[stream].raw_data.buffer[i];
                        int diff = (int)dec_out.outbuf[i] - expected;
                        y_sad += (uint32_t)abs(diff);
                    }
                    TEST_ASSERT_LESS_OR_EQUAL(y_size * 12, y_sad);
                    for (uint32_t i = y_size; i < y_size + 2 * chroma_size; ++i) {
                        if (stream == color_stream) {
                            int expected = i < y_size + chroma_size ? 64 : 192;
                            TEST_ASSERT_LESS_OR_EQUAL(12, abs((int)dec_out.outbuf[i] - expected));
                        } else {
                            TEST_ASSERT_EQUAL_UINT8(128, dec_out.outbuf[i]);
                        }
                    }
                }
            }
            TEST_ASSERT_TRUE(decoded);
        }
    }

    for (int stream = 0; stream < 2; ++stream) {
        esp_h264_free(in_frame[stream].raw_data.buffer);
        esp_h264_free(out_frame[stream].raw_data.buffer);
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec[stream]));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec[stream]));
    }
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_dual_del(enc));
}

TEST_CASE("hw_gray_dual_sw_dec_neutral_chroma_test", "[esp_h264][gray]")
{
    gray_dual_roundtrip(false, -1);
    gray_dual_roundtrip(false, 0);
    gray_dual_roundtrip(false, 1);
}

TEST_CASE("hw_gray_dual_process_one_mixed_formats_test", "[esp_h264][gray][process_one]")
{
    gray_dual_roundtrip(true, -1);
    gray_dual_roundtrip(true, 0);
    gray_dual_roundtrip(true, 1);
}

typedef struct {
    uint8_t y;
    uint8_t u;
    uint8_t v;
    uint8_t tolerance;
} runtime_color_t;

static runtime_color_t runtime_fill_input(esp_h264_enc_in_frame_t *in, esp_h264_raw_format_t fmt,
        uint16_t width, uint16_t height)
{
    uint32_t pixels = (uint32_t)width * height;
    uint8_t *p = in->raw_data.buffer;
    in->raw_data.len = (uint32_t)(pixels * ESP_H264_GET_BPP_BY_PIC_TYPE(fmt));
    /* Distinct chroma for RGB and YUV makes same-BPP VUY/BGR888 switches
     * observable in decoded pixels, not just in the frame type. */
    runtime_color_t color = {150, 200, 48, 16};
    switch (fmt) {
    case ESP_H264_RAW_FMT_BGR888:
    case ESP_H264_RAW_FMT_RGB565_LE:
        color = (runtime_color_t) {
            100, 94, 187, 25
        };
        for (uint32_t i = 0; i < pixels; i++) {
            if (fmt == ESP_H264_RAW_FMT_BGR888) {
                *p++ = 32;
                *p++ = 64;
                *p++ = 192;
            } else {
                *p++ = 0x04; /* RGB565 LE: R=24, G=16, B=4. */
                *p++ = 0xc2;
            }
        }
        break;
    case ESP_H264_RAW_FMT_VUY:
        for (uint32_t i = 0; i < pixels; i++) {
            *p++ = color.v;
            *p++ = color.u;
            *p++ = color.y;
        }
        break;
    case ESP_H264_RAW_FMT_UYVY:
        for (uint32_t i = 0; i < pixels; i += 2) {
            *p++ = color.u;
            *p++ = color.y;
            *p++ = color.v;
            *p++ = color.y;
        }
        break;
    case ESP_H264_RAW_FMT_O_UYY_E_VYY:
        for (uint32_t y = 0; y < height; y++) {
            for (uint32_t x = 0; x < width; x += 2) {
                *p++ = y & 1 ? color.v : color.u;
                *p++ = color.y;
                *p++ = color.y;
            }
        }
        break;
    case ESP_H264_RAW_FMT_GREY:
        color = (runtime_color_t) {
            96, 128, 128, 16
        };
        memset(p, color.y, pixels);
        break;
    default:
        TEST_FAIL_MESSAGE("Unexpected hardware input format");
        break;
    }
    return color;
}

static void runtime_check_color(esp_h264_dec_handle_t dec, const esp_h264_enc_out_frame_t *out,
                                runtime_color_t color, uint32_t y_size, bool grey)
{
    const uint32_t c_size = y_size / 4;
    esp_h264_dec_in_frame_t in = {
        .raw_data = {.buffer = out->raw_data.buffer, .len = out->length},
    };
    unsigned count = 0;
    TEST_ASSERT_GREATER_THAN(0, out->length);
    while (in.raw_data.len) {
        esp_h264_dec_out_frame_t pic = {0};
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_process(dec, &in, &pic));
        TEST_ASSERT_GREATER_THAN(0, in.consume);
        TEST_ASSERT_LESS_OR_EQUAL(in.raw_data.len, in.consume);
        in.raw_data.buffer += in.consume;
        in.raw_data.len -= in.consume;
        if (!pic.out_size) {
            continue;
        }
        TEST_ASSERT_EQUAL_UINT32(y_size + 2 * c_size, pic.out_size);
        for (uint32_t i = 0; i < pic.out_size; i++) {
            int expected = i < y_size ? color.y : i < y_size + c_size ? color.u : color.v;
            int tolerance = grey && i >= y_size ? 0 : color.tolerance;
            if (abs((int)pic.outbuf[i] - expected) > tolerance) {
                printf("Format switch pixel mismatch: offset=%u expected=%d got=%u\n",
                       (unsigned)i, expected, pic.outbuf[i]);
                TEST_ASSERT_LESS_OR_EQUAL(tolerance, abs((int)pic.outbuf[i] - expected));
            }
        }
        count++;
    }
    TEST_ASSERT_EQUAL_UINT32(1, count);
}

TEST_CASE("hw_input_format_runtime_switch_test", "[esp_h264][hw][format]")
{
    const uint16_t width = 128;
    const uint16_t height = 128;
    const uint32_t pixels = (uint32_t)width * height;
    const uint32_t max_frame_size = pixels * 3;
    const esp_h264_raw_format_t formats[] = {
        ESP_H264_RAW_FMT_RGB565_LE,
        ESP_H264_RAW_FMT_VUY,
        ESP_H264_RAW_FMT_BGR888, /* VUY and BGR888 have the same byte count. */
        ESP_H264_RAW_FMT_UYVY,
        ESP_H264_RAW_FMT_O_UYY_E_VYY,
        ESP_H264_RAW_FMT_GREY,
        ESP_H264_RAW_FMT_VUY,
        ESP_H264_RAW_FMT_BGR888,
    };
    esp_h264_enc_cfg_hw_t cfg = {
        .pic_type = ESP_H264_RAW_FMT_BGR888,
        .gop = 30,
        .fps = 30,
        .res = {.width = width, .height = height},
        .rc = {.bitrate = width * height * 30, .qp_min = 26, .qp_max = 26},
    };
    esp_h264_enc_handle_t enc = NULL;
    esp_h264_dec_handle_t dec = NULL;
    esp_h264_enc_in_frame_t in_frame = {0};
    esp_h264_enc_out_frame_t out_frame = {0};
    uint32_t in_len = max_frame_size;
    uint32_t out_len = max_frame_size;
    in_frame.raw_data.buffer = esp_h264_aligned_malloc(16, 1, in_len, &in_len, ESP_H264_MEM_INTERNAL_DMA);
    out_frame.raw_data.buffer = esp_h264_aligned_malloc(16, 1, out_len, &out_len, ESP_H264_MEM_INTERNAL_DMA);
    TEST_ASSERT_NOT_NULL(in_frame.raw_data.buffer);
    TEST_ASSERT_NOT_NULL(out_frame.raw_data.buffer);
    out_frame.raw_data.len = out_len;

    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_set_input_format(NULL, cfg.pic_type));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));
    esp_h264_dec_cfg_sw_t dec_cfg = {.pic_type = ESP_H264_RAW_FMT_I420};
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

    runtime_color_t color = runtime_fill_input(&in_frame, cfg.pic_type, width, height);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in_frame, &out_frame));
    TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_IDR, out_frame.frame_type);
    runtime_check_color(dec, &out_frame, color, pixels, false);

    for (unsigned i = 0; i < sizeof(formats) / sizeof(formats[0]); i++) {
        esp_h264_raw_format_t fmt = formats[i];
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_set_input_format(enc, fmt));
        /* An invalid request must not replace the pending valid format. */
        TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_set_input_format(enc, ESP_H264_RAW_FMT_I420));
        color = runtime_fill_input(&in_frame, fmt, width, height);

        uint32_t valid_len = in_frame.raw_data.len;
        in_frame.raw_data.len = valid_len - 1;
        out_frame.length = 123;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_process(enc, &in_frame, &out_frame));
        TEST_ASSERT_EQUAL_UINT32(0, out_frame.length);
        in_frame.raw_data.len = valid_len;
        /* The rejected short frame must not consume the pending format/IDR. */
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in_frame, &out_frame));
        TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_IDR, out_frame.frame_type);
        runtime_check_color(dec, &out_frame, color, pixels, fmt == ESP_H264_RAW_FMT_GREY);

        /* A redundant format request must not generate another IDR. */
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_set_input_format(enc, fmt));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in_frame, &out_frame));
        TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_P, out_frame.frame_type);
        runtime_check_color(dec, &out_frame, color, pixels, fmt == ESP_H264_RAW_FMT_GREY);
    }

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
    esp_h264_free(in_frame.raw_data.buffer);
    esp_h264_free(out_frame.raw_data.buffer);
}

typedef struct {
    esp_h264_enc_handle_t enc;
    esp_h264_enc_in_frame_t *in;
    esp_h264_enc_out_frame_t *out;
    SemaphoreHandle_t app_mutex;
    SemaphoreHandle_t ready;
    SemaphoreHandle_t done;
    esp_h264_err_t ret;
    runtime_color_t color;
} runtime_switch_task_ctx_t;

static void runtime_switch_task(void *arg)
{
    runtime_switch_task_ctx_t *ctx = arg;
    xSemaphoreGive(ctx->ready);
    xSemaphoreTake(ctx->app_mutex, portMAX_DELAY);
    ctx->ret = esp_h264_enc_hw_set_input_format(ctx->enc, ESP_H264_RAW_FMT_BGR888);
    if (ctx->ret == ESP_H264_ERR_OK) {
        ctx->color = runtime_fill_input(ctx->in, ESP_H264_RAW_FMT_BGR888, 128, 128);
        ctx->ret = esp_h264_enc_process(ctx->enc, ctx->in, ctx->out);
    }
    xSemaphoreGive(ctx->app_mutex);
    xSemaphoreGive(ctx->done);
    vTaskDelete(NULL);
}

TEST_CASE("hw_input_format_runtime_switch_serialized_tasks_test", "[esp_h264][hw][format]")
{
    const uint32_t pixels = 128 * 128;
    esp_h264_enc_cfg_hw_t cfg = {
        .pic_type = ESP_H264_RAW_FMT_VUY,
        .gop = 30,
        .fps = 30,
        .res = {.width = 128, .height = 128},
        .rc = {.bitrate = 128 * 128 * 30, .qp_min = 26, .qp_max = 26},
    };
    esp_h264_enc_handle_t enc = NULL;
    esp_h264_dec_handle_t dec = NULL;
    esp_h264_enc_in_frame_t in = {0};
    esp_h264_enc_out_frame_t old_out = {0};
    esp_h264_enc_out_frame_t new_out = {0};
    uint32_t in_len = pixels * 3;
    uint32_t old_len = pixels;
    uint32_t new_len = pixels;
    in.raw_data.buffer = esp_h264_aligned_malloc(16, 1, in_len, &in_len, ESP_H264_MEM_SPIRAM);
    old_out.raw_data.buffer = esp_h264_aligned_malloc(16, 1, old_len, &old_len, ESP_H264_MEM_SPIRAM);
    new_out.raw_data.buffer = esp_h264_aligned_malloc(16, 1, new_len, &new_len, ESP_H264_MEM_SPIRAM);
    TEST_ASSERT_NOT_NULL(in.raw_data.buffer);
    TEST_ASSERT_NOT_NULL(old_out.raw_data.buffer);
    TEST_ASSERT_NOT_NULL(new_out.raw_data.buffer);
    old_out.raw_data.len = old_len;
    new_out.raw_data.len = new_len;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));
    esp_h264_dec_cfg_sw_t dec_cfg = {.pic_type = ESP_H264_RAW_FMT_I420};
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));
    runtime_color_t old_color = runtime_fill_input(&in, cfg.pic_type, 128, 128);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in, &old_out));
    TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_IDR, old_out.frame_type);
    runtime_check_color(dec, &old_out, old_color, pixels, false);

    runtime_switch_task_ctx_t ctx = {
        .enc = enc,
        .in = &in,
        .out = &new_out,
        .app_mutex = xSemaphoreCreateMutex(),
        .ready = xSemaphoreCreateBinary(),
        .done = xSemaphoreCreateBinary(),
        .ret = ESP_H264_ERR_FAIL,
    };
    TEST_ASSERT_NOT_NULL(ctx.app_mutex);
    TEST_ASSERT_NOT_NULL(ctx.ready);
    TEST_ASSERT_NOT_NULL(ctx.done);

    /* Task A owns the format/buffer/submission transaction. Task B requests
     * a differently colored format with identical byte count, but cannot
     * enter the transaction until the already prepared VUY frame completes. */
    xSemaphoreTake(ctx.app_mutex, portMAX_DELAY);
    old_color = runtime_fill_input(&in, cfg.pic_type, 128, 128);
    BaseType_t created = xTaskCreatePinnedToCore(runtime_switch_task, "fmt_switch", 3072,
                         &ctx, 5, NULL, (xPortGetCoreID() + 1) % portNUM_PROCESSORS);
    if (created == pdPASS) {
        xSemaphoreTake(ctx.ready, portMAX_DELAY);
    }
    esp_h264_err_t old_ret = esp_h264_enc_process(enc, &in, &old_out);
    xSemaphoreGive(ctx.app_mutex);
    if (created == pdPASS) {
        xSemaphoreTake(ctx.done, portMAX_DELAY);
    }
    vSemaphoreDelete(ctx.done);
    vSemaphoreDelete(ctx.ready);
    vSemaphoreDelete(ctx.app_mutex);
    TEST_ASSERT_EQUAL(pdPASS, created);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, old_ret);
    TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_P, old_out.frame_type);
    runtime_check_color(dec, &old_out, old_color, pixels, false);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, ctx.ret);
    TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_IDR, new_out.frame_type);
    runtime_check_color(dec, &new_out, ctx.color, pixels, false);

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
    esp_h264_free(in.raw_data.buffer);
    esp_h264_free(old_out.raw_data.buffer);
    esp_h264_free(new_out.raw_data.buffer);
}

TEST_CASE("hw_gray_1080p_stream_patch_perf_test", "[esp_h264][gray][perf]")
{
    const uint16_t width = 1920;
    const uint16_t height = 1088;
    const uint32_t frame_size = (uint32_t)width * height;
    const uint32_t frames = 30;
    esp_h264_enc_cfg_hw_t cfg = {
        .pic_type = ESP_H264_RAW_FMT_GREY,
        .gop = 30,
        .fps = 30,
        .res = {
            .width = width,
            .height = height,
        },
        .rc = {
            .bitrate = 4 * 1000 * 1000,
            .qp_min = 26,
            .qp_max = 26,
        },
    };
    esp_h264_enc_handle_t enc = NULL;
    esp_h264_enc_in_frame_t in_frame = {0};
    esp_h264_enc_out_frame_t out_frame = {0};
    uint32_t in_len = frame_size;
    uint32_t out_len = frame_size;
    uint32_t noise = 0x12345678;
    int64_t total_us = 0;
    int64_t max_us = 0;
    int64_t idr_us = 0;
    uint64_t total_bytes = 0;

    in_frame.raw_data.buffer = esp_h264_aligned_malloc(16, 1, in_len, &in_len,
                               ESP_H264_MEM_SPIRAM);
    out_frame.raw_data.buffer = esp_h264_aligned_malloc(16, 1, out_len, &out_len,
                                ESP_H264_MEM_SPIRAM);
    TEST_ASSERT_NOT_NULL(in_frame.raw_data.buffer);
    TEST_ASSERT_NOT_NULL(out_frame.raw_data.buffer);
    in_frame.raw_data.len = in_len;
    out_frame.raw_data.len = out_len;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));

    for (uint32_t frame = 0; frame < frames; ++frame) {
        for (uint32_t i = 0; i < frame_size; ++i) {
            noise = noise * 1664525u + 1013904223u;
            in_frame.raw_data.buffer[i] = (uint8_t)noise;
        }
        int64_t start = esp_timer_get_time();
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK,
                          esp_h264_enc_process(enc, &in_frame, &out_frame));
        int64_t elapsed = esp_timer_get_time() - start;
        if (frame == 0) {
            idr_us = elapsed;
        }
        total_us += elapsed;
        total_bytes += out_frame.length;
        if (elapsed > max_us) {
            max_us = elapsed;
        }
    }
    printf("gray stream patch 1080p frames=%u avg_us=%d max_us=%d idr_us=%d fps_x100=%d avg_len=%u\n",
           (unsigned)frames, (int)(total_us / frames), (int)max_us, (int)idr_us,
           total_us > 0 ? (int)(frames * 100000000LL / total_us) : 0,
           (unsigned)(total_bytes / frames));

    total_us = 0;
    max_us = 0;
    idr_us = 0;
    total_bytes = 0;
    for (uint32_t frame = 0; frame < frames; ++frame) {
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                in_frame.raw_data.buffer[y * width + x] =
                    (uint8_t)(16 + ((x * 3 + y * 5 + frame * 7) % 220));
            }
        }
        int64_t start = esp_timer_get_time();
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK,
                          esp_h264_enc_process(enc, &in_frame, &out_frame));
        int64_t elapsed = esp_timer_get_time() - start;
        if (frame == 0) {
            idr_us = elapsed;
        }
        total_us += elapsed;
        total_bytes += out_frame.length;
        if (elapsed > max_us) {
            max_us = elapsed;
        }
    }
    printf("gray gradient patch 1080p frames=%u avg_us=%d max_us=%d idr_us=%d fps_x100=%d avg_len=%u\n",
           (unsigned)frames, (int)(total_us / frames), (int)max_us, (int)idr_us,
           total_us > 0 ? (int)(frames * 100000000LL / total_us) : 0,
           (unsigned)(total_bytes / frames));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
    esp_h264_free(in_frame.raw_data.buffer);
    esp_h264_free(out_frame.raw_data.buffer);
}

TEST_CASE("hw_gray_min_width_test", "[esp_h264][gray]")
{
    const uint16_t width = 80;
    const uint16_t height = 80;
    esp_h264_enc_cfg_hw_t cfg = {
        .pic_type = ESP_H264_RAW_FMT_GREY,
        .gop = 1,
        .fps = 30,
        .res = {
            .width = width,
            .height = height,
        },
        .rc = {
            .bitrate = (uint32_t)width * height * 3,
            .qp_min = 26,
            .qp_max = 26,
        },
    };
    esp_h264_enc_handle_t enc = NULL;
    esp_h264_enc_in_frame_t in_frame = {0};
    esp_h264_enc_out_frame_t out_frame = {0};
    uint32_t in_len = (uint32_t)width * height;
    uint32_t out_len = in_len;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));
    in_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len, &in_len, ESP_H264_MEM_INTERNAL_DMA);
    out_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, out_len, &out_len, ESP_H264_MEM_INTERNAL_DMA);
    TEST_ASSERT_NOT_NULL(in_frame.raw_data.buffer);
    TEST_ASSERT_NOT_NULL(out_frame.raw_data.buffer);
    in_frame.raw_data.len = in_len;
    out_frame.raw_data.len = out_len;
    memset(in_frame.raw_data.buffer, 128, (uint32_t)width * height);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in_frame, &out_frame));
    size_t bad_off = 0;
    TEST_ASSERT_FALSE(esp_h264_test_annexb_has_forbidden_sequence(
                          out_frame.raw_data.buffer, out_frame.length, &bad_off));
    esp_h264_free(in_frame.raw_data.buffer);
    esp_h264_free(out_frame.raw_data.buffer);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
}
#else
TEST_CASE("hw_input_format_runtime_switch_unsupported_test", "[esp_h264][hw][format]")
{
    esp_h264_enc_cfg_hw_t cfg = {
        .pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY,
        .gop = 4,
        .fps = 30,
        .res = {.width = 128, .height = 128},
        .rc = {.bitrate = 128 * 128 * 3, .qp_min = 26, .qp_max = 26},
    };
    esp_h264_enc_handle_t enc = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_set_input_format(NULL, cfg.pic_type));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_UNSUPPORTED, esp_h264_enc_hw_set_input_format(enc, ESP_H264_RAW_FMT_GREY));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_UNSUPPORTED, esp_h264_enc_hw_set_input_format(enc, ESP_H264_RAW_FMT_BGR888));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_UNSUPPORTED, esp_h264_enc_hw_set_input_format(enc, cfg.pic_type));
    uint32_t in_len = 128 * 128 * 3 / 2;
    uint32_t out_len = in_len;
    esp_h264_enc_in_frame_t in = {0};
    esp_h264_enc_out_frame_t out = {0};
    in.raw_data.buffer = esp_h264_aligned_malloc(16, 1, in_len, &in_len, ESP_H264_MEM_INTERNAL_DMA);
    out.raw_data.buffer = esp_h264_aligned_malloc(16, 1, out_len, &out_len, ESP_H264_MEM_INTERNAL_DMA);
    TEST_ASSERT_NOT_NULL(in.raw_data.buffer);
    TEST_ASSERT_NOT_NULL(out.raw_data.buffer);
    in.raw_data.len = in_len;
    out.raw_data.len = out_len;
    memset(in.raw_data.buffer, 128, in_len);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in, &out));
    TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_IDR, out.frame_type);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_UNSUPPORTED, esp_h264_enc_hw_set_input_format(enc, ESP_H264_RAW_FMT_GREY));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in, &out));
    TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_P, out.frame_type);
    esp_h264_free(in.raw_data.buffer);
    esp_h264_free(out.raw_data.buffer);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
}

TEST_CASE("hw_gray_rejected_below_rev3_test", "[esp_h264][gray]")
{
    esp_h264_enc_cfg_hw_t cfg = {
        .pic_type = ESP_H264_RAW_FMT_GREY,
        .gop = 4,
        .fps = 30,
        .res = {
            .width = 128,
            .height = 128,
        },
        .rc = {
            .bitrate = 128 * 128 * 3,
            .qp_min = 26,
            .qp_max = 26,
        },
    };
    esp_h264_enc_handle_t enc = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_hw_new(&cfg, &enc));
    TEST_ASSERT_NULL(enc);

    /* Reject GREY on either channel before allocating or configuring HW. */
    esp_h264_enc_cfg_dual_hw_t dual_cfg = {.cfg0 = cfg, .cfg1 = cfg};
    esp_h264_enc_dual_handle_t dual = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&dual_cfg, &dual));
    TEST_ASSERT_NULL(dual);
    dual_cfg.cfg0.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&dual_cfg, &dual));
    TEST_ASSERT_NULL(dual);
    dual_cfg.cfg0.pic_type = ESP_H264_RAW_FMT_GREY;
    dual_cfg.cfg1.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_dual_hw_new(&dual_cfg, &dual));
    TEST_ASSERT_NULL(dual);
}
#endif

/* Same round-trip idea as `hw_enc_sw_dec_roundtrip_test`, but swept across several
 * resolutions (min/typical/max-ish, all MB-aligned) and GOP sizes: for every combination,
 * each individual encoded frame must be immediately decodable by the SW decoder, and IDR
 * frames must land exactly on GOP boundaries. */
TEST_CASE("hw_enc_sw_dec_roundtrip_multi_res_gop_test", "[esp_h264]")
{
    typedef struct {
        uint16_t width;
        uint16_t height;
    } res_case_t;
    const res_case_t resolutions[] = {
        { 80, 80 },     /* ESP_H264_MIN_WIDTH/HEIGHT */
        { 160, 128 },
        { 320, 240 },
        { 640, 480 },
    };
    const uint8_t gops[] = { 1, 5, 15 };

    for (size_t ri = 0; ri < sizeof(resolutions) / sizeof(resolutions[0]); ri++) {
        for (size_t gi = 0; gi < sizeof(gops) / sizeof(gops[0]); gi++) {
            uint16_t width = resolutions[ri].width;
            uint16_t height = resolutions[ri].height;
            uint8_t gop = gops[gi];

            esp_h264_enc_cfg_hw_t enc_cfg = { 0 };
            enc_cfg.gop = gop;
            enc_cfg.fps = 30;
            enc_cfg.res.width = width;
            enc_cfg.res.height = height;
            enc_cfg.rc.bitrate = (uint32_t)width * height * enc_cfg.fps / 10;
            enc_cfg.rc.qp_min = 15;
            enc_cfg.rc.qp_max = 30;
            enc_cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

            esp_h264_enc_handle_t enc = NULL;
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_new(&enc_cfg, &enc));
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));

            esp_h264_dec_cfg_sw_t dec_cfg = { 0 };
            dec_cfg.pic_type = ESP_H264_RAW_FMT_I420;
            esp_h264_dec_handle_t dec = NULL;
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

            /* PSRAM for all sizes here: keeps this test independent of internal-RAM budget
             * regardless of which resolution is currently under test. */
            esp_h264_enc_in_frame_t in_frame = { 0 };
            uint32_t in_len = (uint32_t)((float)width * height * ESP_H264_GET_BPP_BY_PIC_TYPE(enc_cfg.pic_type));
            in_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len, &in_len, ESP_H264_MEM_SPIRAM);
            in_frame.raw_data.len = in_len;
            TEST_ASSERT_NOT_NULL(in_frame.raw_data.buffer);

            esp_h264_enc_out_frame_t out_frame = { 0 };
            uint32_t out_buf_len = in_len;
            out_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, out_buf_len, &out_buf_len, ESP_H264_MEM_SPIRAM);
            out_frame.raw_data.len = out_buf_len;
            TEST_ASSERT_NOT_NULL(out_frame.raw_data.buffer);

            uint32_t expect_dec_size = (uint32_t)width * height + ((uint32_t)width * height >> 1);
            /* Run past at least one full GOP boundary: IDR, gop-1 P frames, next IDR. */
            int frames_to_run = gop + 2;

            for (int f = 0; f < frames_to_run; f++) {
                int ret_w = read_enc_cb(&in_frame, width, height, enc_cfg.pic_type);
                if (ret_w <= 0) {
                    /* Hit the shared color-table wraparound (index_c resets internally); retry once. */
                    ret_w = read_enc_cb(&in_frame, width, height, enc_cfg.pic_type);
                }
                TEST_ASSERT_GREATER_THAN(0, ret_w);

                TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in_frame, &out_frame));
                TEST_ASSERT_GREATER_THAN(0, out_frame.length);
                esp_h264_frame_type_t expect_type = ((f % gop) == 0) ? ESP_H264_FRAME_TYPE_IDR : ESP_H264_FRAME_TYPE_P;
                TEST_ASSERT_EQUAL(expect_type, out_frame.frame_type);

                /* The point of this test: encode exactly one frame, decode it immediately. */
                esp_h264_dec_in_frame_t dec_in = { 0 };
                dec_in.raw_data.buffer = out_frame.raw_data.buffer;
                dec_in.raw_data.len = out_frame.length;
                int decoded_this_frame = 0;
                while (dec_in.raw_data.len > 0) {
                    esp_h264_dec_out_frame_t dec_out = { 0 };
                    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_process(dec, &dec_in, &dec_out));
                    TEST_ASSERT_GREATER_THAN(0, dec_in.consume);
                    dec_in.raw_data.buffer += dec_in.consume;
                    dec_in.raw_data.len -= dec_in.consume;
                    if (dec_out.out_size > 0) {
                        TEST_ASSERT_EQUAL(expect_dec_size, dec_out.out_size);
                        decoded_this_frame++;
                    }
                }
                TEST_ASSERT_EQUAL(1, decoded_this_frame);
            }

            esp_h264_free(in_frame.raw_data.buffer);
            esp_h264_free(out_frame.raw_data.buffer);
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
        }
    }
}

/* GOP=1 I-frames at 800x800 with a 64-byte-aligned (not 128-byte) out slot.
 * On P4 L2 the CPU slice header and DMA2D first MB share a cache line; a silent
 * M2C miss plus the 4-byte start-code writeback produced
 * `mb_type in I slice too large at 0 0`. Each encoded AU must SW-decode. */
TEST_CASE("hw_enc_800x800_gop1_64b_out_cache_test", "[esp_h264][issue22]")
{
    const uint16_t width = 800;
    const uint16_t height = 800;
    const int frames_to_run = 8;
    const uint32_t out_slot = 65536;
    const char *fail = NULL;
    esp_h264_enc_handle_t enc = NULL;
    esp_h264_dec_handle_t dec = NULL;
    uint8_t *pool = NULL;
    esp_h264_enc_in_frame_t in_frame = { 0 };

    esp_h264_enc_cfg_hw_t enc_cfg = { 0 };
    enc_cfg.gop = 1;
    enc_cfg.fps = 25;
    enc_cfg.res.width = width;
    enc_cfg.res.height = height;
    enc_cfg.rc.bitrate = 400000;
    enc_cfg.rc.qp_min = 26;
    enc_cfg.rc.qp_max = 38;
    enc_cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    if (esp_h264_enc_hw_new(&enc_cfg, &enc) != ESP_H264_ERR_OK ||
            esp_h264_enc_open(enc) != ESP_H264_ERR_OK) {
        fail = "enc new/open";
        goto cleanup;
    }

    esp_h264_dec_cfg_sw_t dec_cfg = { 0 };
    dec_cfg.pic_type = ESP_H264_RAW_FMT_I420;
    if (esp_h264_dec_sw_new(&dec_cfg, &dec) != ESP_H264_ERR_OK ||
            esp_h264_dec_open(dec) != ESP_H264_ERR_OK) {
        fail = "dec new/open";
        goto cleanup;
    }

    uint32_t in_len = (uint32_t)((float)width * height * ESP_H264_GET_BPP_BY_PIC_TYPE(enc_cfg.pic_type));
    in_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len, &in_len, ESP_H264_MEM_SPIRAM);
    in_frame.raw_data.len = in_len;
    if (!in_frame.raw_data.buffer) {
        fail = "in alloc";
        goto cleanup;
    }

    /* 128-aligned pool, then +64 so the encoder sees the reporter's 64B / 64 KB slot. */
    uint32_t pool_len = out_slot + 128;
    pool = (uint8_t *)esp_h264_aligned_calloc(128, 1, pool_len, &pool_len, ESP_H264_MEM_SPIRAM);
    if (!pool) {
        fail = "out alloc";
        goto cleanup;
    }
    uint8_t *out_buf = pool + 64;
    if (((uintptr_t)out_buf % 64) != 0 || ((uintptr_t)out_buf % 128) == 0) {
        fail = "out align";
        goto cleanup;
    }

    esp_h264_enc_out_frame_t out_frame = { 0 };
    out_frame.raw_data.buffer = out_buf;
    out_frame.raw_data.len = out_slot;

    uint32_t expect_dec_size = (uint32_t)width * height + ((uint32_t)width * height >> 1);
    for (int f = 0; f < frames_to_run; f++) {
        if (read_enc_cb(&in_frame, width, height, enc_cfg.pic_type) <= 0) {
            if (read_enc_cb(&in_frame, width, height, enc_cfg.pic_type) <= 0) {
                fail = "fill";
                goto cleanup;
            }
        }
        if (esp_h264_enc_process(enc, &in_frame, &out_frame) != ESP_H264_ERR_OK ||
                out_frame.length == 0 ||
                out_frame.frame_type != ESP_H264_FRAME_TYPE_IDR) {
            fail = "encode";
            goto cleanup;
        }

        esp_h264_dec_in_frame_t dec_in = { 0 };
        dec_in.raw_data.buffer = out_frame.raw_data.buffer;
        dec_in.raw_data.len = out_frame.length;
        int decoded_this_frame = 0;
        while (dec_in.raw_data.len > 0) {
            esp_h264_dec_out_frame_t dec_out = { 0 };
            if (esp_h264_dec_process(dec, &dec_in, &dec_out) != ESP_H264_ERR_OK ||
                    dec_in.consume == 0) {
                fail = "decode";
                goto cleanup;
            }
            dec_in.raw_data.buffer += dec_in.consume;
            dec_in.raw_data.len -= dec_in.consume;
            if (dec_out.out_size > 0) {
                if (dec_out.out_size != expect_dec_size) {
                    fail = "dec size";
                    goto cleanup;
                }
                decoded_this_frame++;
            }
        }
        if (decoded_this_frame != 1) {
            fail = "dec count";
            goto cleanup;
        }
    }

cleanup:
    if (in_frame.raw_data.buffer) {
        esp_h264_free(in_frame.raw_data.buffer);
    }
    if (pool) {
        esp_h264_free(pool);
    }
    if (enc) {
        (void)esp_h264_enc_close(enc);
        (void)esp_h264_enc_del(enc);
    }
    if (dec) {
        (void)esp_h264_dec_close(dec);
        (void)esp_h264_dec_del(dec);
    }
    TEST_ASSERT_NULL_MESSAGE(fail, fail);
}

/* Regression test for the Annex-B `emulation_prevention_three_byte` fix: scan every
 * encoded access unit (IDR with SPS/PPS/slice, and plain P slices) for any forbidden,
 * un-escaped byte sequence. This directly validates the bit-writer's escaping logic
 * without depending on a 3rd-party decoder. */
TEST_CASE("hw_enc_annexb_no_forbidden_sequence_test", "[esp_h264]")
{
    esp_h264_enc_cfg_hw_t cfg = { 0 };
    cfg.gop = 4;
    cfg.fps = 30;
    cfg.res.width = res_width;
    cfg.res.height = res_height;
    cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 10;
    cfg.rc.qp_min = 15;
    cfg.rc.qp_max = 30;
    cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    esp_h264_enc_handle_t enc = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));

    esp_h264_enc_in_frame_t in_frame = { 0 };
    uint32_t in_len = (uint32_t)((float)cfg.res.width * cfg.res.height * ESP_H264_GET_BPP_BY_PIC_TYPE(cfg.pic_type));
    in_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len, &in_len, ESP_H264_MEM_INTERNAL_DMA);
    in_frame.raw_data.len = in_len;
    TEST_ASSERT_NOT_NULL(in_frame.raw_data.buffer);

    esp_h264_enc_out_frame_t out_frame = { 0 };
    uint32_t out_buf_len = in_len;
    out_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, out_buf_len, &out_buf_len, ESP_H264_MEM_INTERNAL_DMA);
    out_frame.raw_data.len = out_buf_len;
    TEST_ASSERT_NOT_NULL(out_frame.raw_data.buffer);

    int frame_count = 0;
    while (frame_count < cfg.gop * 3) {
        int ret_w = read_enc_cb(&in_frame, cfg.res.width, cfg.res.height, cfg.pic_type);
        if (ret_w <= 0) {
            break;
        }
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in_frame, &out_frame));
        TEST_ASSERT_GREATER_THAN(0, out_frame.length);
        size_t bad_off = 0;
        bool has_forbidden = esp_h264_test_annexb_has_forbidden_sequence(out_frame.raw_data.buffer, out_frame.length, &bad_off);
        if (has_forbidden) {
            printf("forbidden seq at frame %d (type %d), offset %u of %u\n",
                   frame_count, out_frame.frame_type, (unsigned)bad_off, (unsigned)out_frame.length);
        }
        TEST_ASSERT_FALSE(has_forbidden);
        frame_count++;
    }
    /* Sanity: must have covered at least one full GOP (IDR + several P frames). */
    TEST_ASSERT_GREATER_THAN(1, frame_count);

    esp_h264_free(in_frame.raw_data.buffer);
    esp_h264_free(out_frame.raw_data.buffer);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
}

/* Regression test for the `set_fps` fix: it must regenerate the full SPS+PPS blob
 * (not just the fps field) since the SPS length itself can change with VUI timing_info,
 * and the *next* IDR frame must embed the newly configured fps. */
TEST_CASE("hw_enc_set_fps_regenerates_sps_test", "[esp_h264]")
{
    esp_h264_enc_cfg_hw_t cfg = { 0 };
    cfg.gop = 10;
    cfg.fps = 15;
    cfg.res.width = res_width;
    cfg.res.height = res_height;
    cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
    cfg.rc.qp_min = 26;
    cfg.rc.qp_max = 26;
    cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    esp_h264_enc_handle_t enc = NULL;
    esp_h264_enc_param_hw_handle_t param_hd = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_hw_get_param_hd(enc, &param_hd));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));

    esp_h264_enc_in_frame_t in_frame = { 0 };
    uint32_t in_len = (uint32_t)((float)cfg.res.width * cfg.res.height * ESP_H264_GET_BPP_BY_PIC_TYPE(cfg.pic_type));
    in_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len, &in_len, ESP_H264_MEM_INTERNAL_DMA);
    in_frame.raw_data.len = in_len;
    TEST_ASSERT_NOT_NULL(in_frame.raw_data.buffer);

    esp_h264_enc_out_frame_t out_frame = { 0 };
    uint32_t out_buf_len = in_len;
    out_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, out_buf_len, &out_buf_len, ESP_H264_MEM_INTERNAL_DMA);
    out_frame.raw_data.len = out_buf_len;
    TEST_ASSERT_NOT_NULL(out_frame.raw_data.buffer);

    /* Frame 0: natural IDR, SPS must embed the fps configured at open() time. */
    TEST_ASSERT_GREATER_THAN(0, read_enc_cb(&in_frame, cfg.res.width, cfg.res.height, cfg.pic_type));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in_frame, &out_frame));
    TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_IDR, out_frame.frame_type);
    TEST_ASSERT_EQUAL(cfg.fps, esp_h264_test_parse_sps_vui_fps(out_frame.raw_data.buffer, out_frame.length));

    /* Change fps, then force an IDR: the *new* SPS must reflect the updated fps. */
    const uint8_t new_fps = 24;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_set_fps(&param_hd->base, new_fps));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_force_idr(&param_hd->base));
    TEST_ASSERT_GREATER_THAN(0, read_enc_cb(&in_frame, cfg.res.width, cfg.res.height, cfg.pic_type));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in_frame, &out_frame));
    TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_IDR, out_frame.frame_type);
    TEST_ASSERT_EQUAL(new_fps, esp_h264_test_parse_sps_vui_fps(out_frame.raw_data.buffer, out_frame.length));

    uint8_t readback_fps = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_get_fps(&param_hd->base, &readback_fps));
    TEST_ASSERT_EQUAL(new_fps, readback_fps);

    esp_h264_free(in_frame.raw_data.buffer);
    esp_h264_free(out_frame.raw_data.buffer);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
}

/* Regression test for the overflow-handling design decision: `ESP_H264_ERR_OVERFLOW` now forces
 * the next frame back to IDR (frame_num is reset), exactly like other (fatal) encode errors.
 * Rationale (see the reference-desync investigation this test replaces): even though the HW's
 * internal reconstructed-picture pipeline completes the whole frame on overflow -- only the
 * *compressed output* was truncated because the caller's buffer was too small -- any external
 * decoder never received that frame's bitstream at all and cannot track the HW's internal
 * reference. Continuing to encode ordinary P frames against it would silently desync every
 * downstream decoder. Forcing a fresh IDR after overflow means a caller that simply discards
 * the truncated frame and keeps calling esp_h264_enc_process gets an automatic, correct
 * resync point on the very next call, with no extra logic required on its part.
 *
 * This test proves both the bookkeeping (frame_type == IDR on the next call) and the practical
 * consequence (that IDR decodes correctly with a decoder whose reference is still the stale,
 * pre-overflow picture -- proving the resync actually works end-to-end, not just in theory). */
TEST_CASE("hw_enc_overflow_forces_idr_test", "[esp_h264]")
{
    /* read_enc_cb walks a 38-entry palette whose second half is the same color.
     * After a full CI suite the next two fills can be identical, so a 640x480 QP=1
     * P-frame collapses to a few hundred bytes and fits the old magic 1200 B slot
     * (which aligned_calloc also rounds up to a cache line). Measure a high-residual
     * P-frame and declare a gentle shortfall instead of a fixed size. */
    const uint32_t overflow_shortfall = 64;
    const uint32_t min_p_len = 256;
    const char *fail = NULL;
    char fail_buf[96];
    esp_h264_enc_handle_t enc = NULL;
    esp_h264_dec_handle_t dec = NULL;
    uint8_t *full_buf = NULL;
    uint8_t *small_buf = NULL;
    esp_h264_enc_in_frame_t in_frame = { 0 };
    esp_h264_enc_out_frame_t out_frame = { 0 };
    uint32_t out_full_size = 0;
    uint32_t expect_dec_size = 0;

    esp_h264_enc_cfg_hw_t cfg = { 0 };
    cfg.gop = 30;
    cfg.fps = 30;
    cfg.res.width = 640;
    cfg.res.height = 480;
    cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 2;
    cfg.rc.qp_min = 1;
    cfg.rc.qp_max = 1;
    cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;

    if (esp_h264_enc_hw_new(&cfg, &enc) != ESP_H264_ERR_OK ||
            esp_h264_enc_open(enc) != ESP_H264_ERR_OK) {
        fail = "enc new/open";
        goto cleanup;
    }

    esp_h264_dec_cfg_sw_t dec_cfg = { 0 };
    dec_cfg.pic_type = ESP_H264_RAW_FMT_I420;
    if (esp_h264_dec_sw_new(&dec_cfg, &dec) != ESP_H264_ERR_OK ||
            esp_h264_dec_open(dec) != ESP_H264_ERR_OK) {
        fail = "dec new/open";
        goto cleanup;
    }

    uint32_t in_len = (uint32_t)((float)cfg.res.width * cfg.res.height * ESP_H264_GET_BPP_BY_PIC_TYPE(cfg.pic_type));
    in_frame.raw_data.buffer = esp_h264_aligned_calloc(16, 1, in_len, &in_len, ESP_H264_MEM_SPIRAM);
    in_frame.raw_data.len = in_len;
    full_buf = esp_h264_aligned_calloc(16, 1, in_len, &out_full_size, ESP_H264_MEM_SPIRAM);
    out_frame.raw_data.buffer = full_buf;
    out_frame.raw_data.len = out_full_size;
    if (!in_frame.raw_data.buffer || !full_buf) {
        fail = "alloc";
        goto cleanup;
    }

    if (read_enc_cb(&in_frame, cfg.res.width, cfg.res.height, cfg.pic_type) <= 0 &&
            read_enc_cb(&in_frame, cfg.res.width, cfg.res.height, cfg.pic_type) <= 0) {
        fail = "fill idr";
        goto cleanup;
    }
    if (esp_h264_enc_process(enc, &in_frame, &out_frame) != ESP_H264_ERR_OK ||
            out_frame.frame_type != ESP_H264_FRAME_TYPE_IDR) {
        fail = "idr0";
        goto cleanup;
    }
    expect_dec_size = (uint32_t)cfg.res.width * cfg.res.height + ((uint32_t)cfg.res.width * cfg.res.height >> 1);
    {
        esp_h264_dec_in_frame_t dec_in0 = { 0 };
        dec_in0.raw_data.buffer = out_frame.raw_data.buffer;
        dec_in0.raw_data.len = out_frame.length;
        int decoded0 = 0;
        while (dec_in0.raw_data.len > 0) {
            esp_h264_dec_out_frame_t dec_out = { 0 };
            if (esp_h264_dec_process(dec, &dec_in0, &dec_out) != ESP_H264_ERR_OK ||
                    dec_in0.consume == 0) {
                fail = "dec0";
                goto cleanup;
            }
            dec_in0.raw_data.buffer += dec_in0.consume;
            dec_in0.raw_data.len -= dec_in0.consume;
            if (dec_out.out_size > 0) {
                if (dec_out.out_size != expect_dec_size) {
                    fail = "dec0 size";
                    goto cleanup;
                }
                decoded0++;
            }
        }
        if (decoded0 != 1) {
            fail = "dec0 count";
            goto cleanup;
        }
    }

    /* XOR the current IDR picture so the next P cannot collapse to skip MBs, even
     * when the palette would have produced the same solid color twice. */
    for (uint32_t i = 0; i < in_frame.raw_data.len; i++) {
        in_frame.raw_data.buffer[i] ^= 0x80;
    }
    if (esp_h264_enc_process(enc, &in_frame, &out_frame) != ESP_H264_ERR_OK ||
            out_frame.frame_type != ESP_H264_FRAME_TYPE_P) {
        fail = "measure p";
        goto cleanup;
    }
    uint32_t p_len = out_frame.length;
    if (p_len <= (min_p_len + overflow_shortfall)) {
        snprintf(fail_buf, sizeof(fail_buf), "p_len %u too small", (unsigned)p_len);
        fail = fail_buf;
        goto cleanup;
    }

    /* Gentle shortfall: close to the real coded size so HW finishes and the
     * driver reports OVERFLOW, not a DMA stall (MEM/TIMEOUT). Declare the
     * intended length; do not use the cache-line-rounded actual allocation. */
    uint32_t overflow_len = p_len - overflow_shortfall;
    uint32_t small_actual = 0;
    small_buf = esp_h264_aligned_calloc(16, 1, overflow_len, &small_actual, ESP_H264_MEM_SPIRAM);
    if (!small_buf) {
        fail = "small alloc";
        goto cleanup;
    }
    out_frame.raw_data.buffer = small_buf;
    out_frame.raw_data.len = overflow_len;

    for (uint32_t i = 0; i < in_frame.raw_data.len; i++) {
        in_frame.raw_data.buffer[i] ^= 0x5a;
    }
    {
        esp_h264_err_t overflow_ret = esp_h264_enc_process(enc, &in_frame, &out_frame);
        if (overflow_ret != ESP_H264_ERR_OVERFLOW) {
            snprintf(fail_buf, sizeof(fail_buf), "overflow ret=%d p=%u decl=%u",
                     (int)overflow_ret, (unsigned)p_len, (unsigned)overflow_len);
            fail = fail_buf;
            goto cleanup;
        }
    }

    out_frame.raw_data.buffer = full_buf;
    out_frame.raw_data.len = out_full_size;

    if (read_enc_cb(&in_frame, cfg.res.width, cfg.res.height, cfg.pic_type) <= 0 &&
            read_enc_cb(&in_frame, cfg.res.width, cfg.res.height, cfg.pic_type) <= 0) {
        fail = "fill idr2";
        goto cleanup;
    }
    uint8_t expect_y2 = in_frame.raw_data.buffer[1];
    if (esp_h264_enc_process(enc, &in_frame, &out_frame) != ESP_H264_ERR_OK ||
            out_frame.frame_type != ESP_H264_FRAME_TYPE_IDR) {
        fail = "idr after overflow";
        goto cleanup;
    }

    {
        esp_h264_dec_in_frame_t dec_in2 = { 0 };
        dec_in2.raw_data.buffer = out_frame.raw_data.buffer;
        dec_in2.raw_data.len = out_frame.length;
        int decoded2 = 0;
        uint8_t decoded_y2 = 0;
        while (dec_in2.raw_data.len > 0) {
            esp_h264_dec_out_frame_t dec_out = { 0 };
            if (esp_h264_dec_process(dec, &dec_in2, &dec_out) != ESP_H264_ERR_OK ||
                    dec_in2.consume == 0) {
                fail = "dec2";
                goto cleanup;
            }
            dec_in2.raw_data.buffer += dec_in2.consume;
            dec_in2.raw_data.len -= dec_in2.consume;
            if (dec_out.out_size > 0 && dec_out.outbuf != NULL) {
                if (dec_out.out_size != expect_dec_size) {
                    fail = "dec2 size";
                    goto cleanup;
                }
                decoded_y2 = dec_out.outbuf[0];
                decoded2++;
            }
        }
        if (decoded2 != 1) {
            fail = "dec2 count";
            goto cleanup;
        }
        printf("post-overflow forced-IDR decode: expect_y=%u decoded_y=%u p_len=%u decl=%u\n",
               expect_y2, decoded_y2, (unsigned)p_len, (unsigned)overflow_len);
        if (abs((int)decoded_y2 - (int)expect_y2) > 8) {
            fail = "idr y";
            goto cleanup;
        }
    }

cleanup:
    if (in_frame.raw_data.buffer) {
        esp_h264_free(in_frame.raw_data.buffer);
    }
    if (full_buf) {
        esp_h264_free(full_buf);
    }
    if (small_buf) {
        esp_h264_free(small_buf);
    }
    if (enc) {
        (void)esp_h264_enc_close(enc);
        (void)esp_h264_enc_del(enc);
    }
    if (dec) {
        (void)esp_h264_dec_close(dec);
        (void)esp_h264_dec_del(dec);
    }
    TEST_ASSERT_NULL_MESSAGE(fail, fail);
}
#endif //CONFIG_IDF_TARGET_ESP32P4

/* error test */
TEST_CASE("sw_dec_error_test", "[esp_h264]")
{
    esp_h264_dec_cfg_sw_t cfg;
    cfg.pic_type = ESP_H264_RAW_FMT_I420;
    esp_h264_dec_handle_t dec = NULL;

    /* cfg is NULL*/
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_dec_sw_new(NULL, &dec));

    /* dec handle is NULL*/
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_dec_sw_new(&cfg, NULL));

    /* pic_type isn't ESP_H264_RAW_FMT_I420*/
    cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_dec_sw_new(&cfg, NULL));

    cfg.pic_type = ESP_H264_RAW_FMT_I420;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&cfg, &dec));

    esp_h264_dec_param_handle_t param_hd = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_get_param_hd(dec, &param_hd));

    /* get_resolution: param_hd is NULL */
    esp_h264_resolution_t res;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_dec_get_resolution(NULL, &res));

    /* get_resolution: resolution is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_dec_get_resolution(param_hd, NULL));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_dec_open(NULL));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_dec_close(NULL));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_dec_del(NULL));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
}

/* configure test */
TEST_CASE("sw_dec_data_error_test", "[esp_h264]")
{
    uint8_t *yuv = NULL;
    esp_h264_dec_cfg_sw_t cfg;
    cfg.pic_type = ESP_H264_RAW_FMT_I420;

    //start code error
    uint32_t inbuf_len = 4;
    uint8_t inbuf[30] = {0x00, 0x00, 0x00, 0x02};
    TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, single_sw_dec_process(cfg, inbuf, inbuf_len, yuv));

    //forbidden_zero_bit is not 0
    inbuf_len = 5;
    inbuf[3] = 0x01;
    inbuf[4] = 0xFF;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, single_sw_dec_process(cfg, inbuf, inbuf_len, yuv));

    //nal_uint_type is error
    inbuf_len = 5;
    inbuf[3] = 0x01;
    inbuf[4] = 0x63;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, single_sw_dec_process(cfg, inbuf, inbuf_len, yuv));

    //profile id is error
    inbuf_len = 6;
    inbuf[3] = 0x01;
    inbuf[4] = 0x67;
    inbuf[5] = 0x43;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, single_sw_dec_process(cfg, inbuf, inbuf_len, yuv));

    //level id is error
    inbuf_len = 7;
    inbuf[5] = 0x42;
    inbuf[6] = 0xff;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, single_sw_dec_process(cfg, inbuf, inbuf_len, yuv));

    //SPS ID is greater than 31
    inbuf_len = 8;
    inbuf[6] = 0xc0;
    inbuf[7] = 0xff;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL,  single_sw_dec_process(cfg, inbuf, inbuf_len, yuv));

    //SPS error
    inbuf_len = 10;
    inbuf[7] = 0x0b;
    inbuf[8] = 0x8c;
    inbuf[9] = 0x8d;
    inbuf[10] = 0x4f;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, single_sw_dec_process(cfg, inbuf, inbuf_len, yuv));

    //entropy_coding_mode_flag error
    inbuf_len = 30;
    uint8_t sps[50] = {0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0xc0, 0x0b, 0x8c, 0x8d, 0x41, 0x02, 0x24, 0x03, 0xc2, 0x21, 0x1a, 0x80, 0x00, 0x00, 0x00, 0x01, 0x68};
    sps[23] = 0xff;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, single_sw_dec_process(cfg, sps, inbuf_len, yuv));

    //weighted_bipred_idc error
    inbuf_len = 30;
    sps[23] = 0xCE;
    sps[24] = 0xff;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, single_sw_dec_process(cfg, sps, inbuf_len, yuv));

    printf("Slice header error testing. \n");
    //ACCESS UNIT BOUNDARY CHECK
    inbuf_len = 50;
    sps[24] = 0x3c;
    sps[25] = 0x80;
    sps[26] = 0x00;
    sps[27] = 0x00;
    sps[28] = 0x00;
    sps[29] = 0x01;
    sps[30] = 0x65;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, single_sw_dec_process(cfg, sps, inbuf_len, yuv));

    //Slice data error
    sps[31] = 0xB8;
    sps[32] = 0x00;
    sps[33] = 0x00;
    sps[34] = 0x50;
    sps[35] = 0x8c;
    sps[36] = 0x56;
    sps[37] = 0x38;
    sps[38] = 0x00;
    sps[39] = 0x19;
    sps[40] = 0xff;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, single_sw_dec_process(cfg, sps, inbuf_len, yuv));
}

/* Regression test for NULL pointer dereference in `h264bsdDecode` when a corrupted
 * slice header leaves `picStarted = 1` and `validSliceInAccessUnit = 0`, and the caller
 * continues feeding the next access unit into the same decoder instance without re-init. */
TEST_CASE("sw_dec_corrupt_slice_header_recovery_test", "[esp_h264]")
{
    esp_h264_enc_cfg_sw_t enc_cfg = { 0 };
    enc_cfg.gop = 2;
    enc_cfg.fps = 30;
    enc_cfg.res.width = res_width;
    enc_cfg.res.height = res_height;
    enc_cfg.rc.bitrate = enc_cfg.res.width * enc_cfg.res.height * enc_cfg.fps / 10;
    enc_cfg.rc.qp_min = 20;
    enc_cfg.rc.qp_max = 30;
    enc_cfg.pic_type = ESP_H264_RAW_FMT_I420;

    esp_h264_enc_handle_t enc = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_sw_new(&enc_cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));

    uint32_t raw_len = (uint32_t)enc_cfg.res.width * enc_cfg.res.height * 3 / 2;
    esp_h264_enc_in_frame_t enc_in = { 0 };
    enc_in.raw_data.buffer = esp_h264_aligned_calloc(16, 1, raw_len, &raw_len, MALLOC_CAP_INTERNAL);
    enc_in.raw_data.len = raw_len;
    TEST_ASSERT_NOT_NULL(enc_in.raw_data.buffer);

    esp_h264_enc_out_frame_t enc_out = { 0 };
    uint32_t out_buf_len = raw_len;
    enc_out.raw_data.buffer = esp_h264_aligned_calloc(16, 1, out_buf_len, &out_buf_len, MALLOC_CAP_INTERNAL);
    enc_out.raw_data.len = out_buf_len;
    TEST_ASSERT_NOT_NULL(enc_out.raw_data.buffer);

    TEST_ASSERT_GREATER_THAN(0, read_enc_cb(&enc_in, enc_cfg.res.width, enc_cfg.res.height, enc_cfg.pic_type));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &enc_in, &enc_out));
    TEST_ASSERT_GREATER_THAN(0, enc_out.length);

    esp_h264_dec_cfg_sw_t dec_cfg = {
        .pic_type = ESP_H264_RAW_FMT_I420,
    };
    esp_h264_dec_handle_t dec = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

    /* Step 1: Take a copy of the valid encoded IDR AU (SPS + PPS + IDR slice) and corrupt
     * the slice header (`slice_qp_delta` area) so that `h264bsdCheckAccessUnitBoundary`
     * succeeds, `picStarted` is set to 1, SPS/PPS are activated, and `h264bsdDecodeSliceHeader`
     * fails with `validSliceInAccessUnit = 0` and `dpb->numOut = 0`. */
    uint8_t corrupt_au[128] = {
        0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0xc0, 0x0b, 0x8c, 0x8d, 0x41, 0x02, 0x24, 0x03, 0xc2, 0x21, 0x1a, 0x80,
        0x00, 0x00, 0x00, 0x01, 0x68, 0xce, 0x3c, 0x80,
        0x00, 0x00, 0x00, 0x01, 0x65, 0xb8, 0x00, 0x04, 0x00, 0x03, 0x00, 0x03, 0x00, 0x03, 0x00, 0x03, 0x80
    };
    esp_h264_dec_in_frame_t dec_in = {
        .raw_data = {
            .buffer = corrupt_au,
            .len = 43,
        },
    };
    esp_h264_dec_out_frame_t dec_out = { 0 };
    TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, esp_h264_dec_process(dec, &dec_in, &dec_out));

    /* Step 2: Feed a valid encoded AU to the SAME decoder without closing/re-opening it.
     * Previously, the AU boundary check finalized the broken picture and called
     * `h264bsdDpbOutputPicture(pStorage->dpb)->data` on a NULL return, crashing at line 513. */
    dec_in.raw_data.buffer = enc_out.raw_data.buffer;
    dec_in.raw_data.len = enc_out.length;
    int decoded_pics = 0;
    int guard = 0;
    while (dec_in.raw_data.len > 0 && guard++ < 16) {
        memset(&dec_out, 0, sizeof(dec_out));
        esp_h264_err_t ret = esp_h264_dec_process(dec, &dec_in, &dec_out);
        printf("recovery step %d: ret=%d consume=%u rem=%u out_size=%u outbuf=%p\n",
               guard, (int)ret, (unsigned)dec_in.consume, (unsigned)dec_in.raw_data.len,
               (unsigned)dec_out.out_size, dec_out.outbuf);
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, ret);
        TEST_ASSERT_GREATER_THAN(0, dec_in.consume);
        dec_in.raw_data.buffer += dec_in.consume;
        dec_in.raw_data.len -= dec_in.consume;
        if (dec_out.out_size > 0) {
            TEST_ASSERT_NOT_NULL(dec_out.outbuf);
            TEST_ASSERT_EQUAL(raw_len, dec_out.out_size);
            decoded_pics++;
        } else {
            TEST_ASSERT_NULL(dec_out.outbuf);
        }
    }
    TEST_ASSERT_EQUAL(1, decoded_pics);

    esp_h264_free(enc_in.raw_data.buffer);
    esp_h264_free(enc_out.raw_data.buffer);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
}

TEST_CASE("sw_enc_bitrate_update_test", "[esp_h264]")
{
    enum { INITIAL_BITRATE = 100000, HIGH_BITRATE = 300000, LOW_BITRATE = 80000 };
    const esp_h264_enc_cfg_sw_t cfg = {
        .pic_type = ESP_H264_RAW_FMT_I420,
        .gop = 4,
        .fps = 30,
        .res = {.width = 64, .height = 64},
        .rc = {.bitrate = INITIAL_BITRATE, .qp_min = 20, .qp_max = 30},
    };
    esp_h264_enc_handle_t enc = NULL;
    esp_h264_enc_param_handle_t param = NULL;
    uint32_t bitrate = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_sw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_sw_get_param_hd(enc, &param));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_set_bitrate(param, HIGH_BITRATE));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_get_bitrate(param, &bitrate));
    TEST_ASSERT_EQUAL_UINT32(HIGH_BITRATE, bitrate);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_set_bitrate(param, 0));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_set_bitrate(param, cfg.fps - 1));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_set_bitrate(param, UINT32_MAX));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_get_bitrate(param, &bitrate));
    TEST_ASSERT_EQUAL_UINT32(HIGH_BITRATE, bitrate);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_set_bitrate(param, LOW_BITRATE));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_get_bitrate(param, &bitrate));
    TEST_ASSERT_EQUAL_UINT32(LOW_BITRATE, bitrate);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
}

TEST_CASE("sw_enc_set_get_param_single_thread_test", "[esp_h264]")
{
    esp_h264_enc_cfg_sw_t cfg = { 0 };
    cfg.gop = 5;
    cfg.fps = 30;
    cfg.res.width = res_width;
    cfg.res.height = res_height;
    cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
    cfg.rc.qp_min = 26;
    cfg.rc.qp_max = 26;
    cfg.pic_type = ESP_H264_RAW_FMT_I420;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, single_sw_enc_thread_test(cfg));
}

TEST_CASE("sw_enc_single_hw_enc_gop_test", "[esp_h264]")
{
    for (int16_t gop = 1; gop < 256; gop++) {
        esp_h264_enc_cfg_sw_t cfg = { 0 };
        cfg.gop = gop;
        cfg.fps = 30;
        cfg.res.width = res_width;
        cfg.res.height = res_height;
        cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
        cfg.rc.qp_min = 26;
        cfg.rc.qp_max = 26;
        cfg.pic_type = ESP_H264_RAW_FMT_I420;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, single_sw_enc_thread_test(cfg));
    }
}

TEST_CASE("sw_enc_single_hw_enc_fps_test", "[esp_h264]")
{
    for (int16_t fps = 1; fps < 256; fps++) {
        esp_h264_enc_cfg_sw_t cfg = { 0 };
        cfg.gop = 5;
        cfg.fps = fps;
        cfg.res.width = res_width;
        cfg.res.height = res_height;
        cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
        cfg.rc.qp_min = 26;
        cfg.rc.qp_max = 26;
        cfg.pic_type = ESP_H264_RAW_FMT_I420;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, single_sw_enc_thread_test(cfg));
    }
}

TEST_CASE("sw_enc_single_hw_enc_pic_type_test", "[esp_h264]")
{
    esp_h264_enc_cfg_sw_t cfg = { 0 };
    cfg.gop = 5;
    cfg.fps = 30;
    cfg.res.width = res_width;
    cfg.res.height = res_height;
    cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
    cfg.rc.qp_min = 26;
    cfg.rc.qp_max = 26;
    cfg.pic_type = ESP_H264_RAW_FMT_YUYV;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, single_sw_enc_thread_test(cfg));
}

/* error test */
TEST_CASE("sw_enc_error_test", "[esp_h264]")
{
    esp_h264_enc_cfg_sw_t cfg = { 0 };
    esp_h264_enc_handle_t enc = NULL;
    cfg.gop = 255;
    cfg.fps = 30;
    cfg.res.width = res_width;
    cfg.res.height = res_height;
    cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
    cfg.rc.qp_min = 26;
    cfg.rc.qp_max = 26;
    cfg.pic_type = ESP_H264_RAW_FMT_I420;

    /* cfg is NULL*/
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_sw_new(NULL, &enc));

    /* enc handle is NULL*/
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_sw_new(&cfg, NULL));

    /* pic_type is ESP_H264_RAW_FMT_O_UYY_E_VYY */
    cfg.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_sw_new(&cfg, &enc));
    cfg.pic_type = ESP_H264_RAW_FMT_I420;

    /* width is less than 16 */
    cfg.res.width = 15;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_sw_new(&cfg, &enc));
    cfg.res.width = res_width;

    /* height is less than 15 */
    cfg.res.height = 15;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_sw_new(&cfg, &enc));
    cfg.res.height = res_height;

    /* qp_min is greater than 51 */
    cfg.rc.qp_min = 52;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_sw_new(&cfg, &enc));
    cfg.rc.qp_min = 26;

    /* qp_max is greater than 51 */
    cfg.rc.qp_max = 52;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_sw_new(&cfg, &enc));

    /* qp_min is greater than qp_max */
    cfg.rc.qp_max = cfg.rc.qp_min - 1;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_sw_new(&cfg, &enc));
    cfg.rc.qp_max = 26;

    /* GOP is 0 */
    cfg.gop = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_sw_new(&cfg, &enc));
    cfg.gop = 255;

    /* FPS is 0 */
    cfg.fps = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_sw_new(&cfg, &enc));
    cfg.fps = 30;

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_sw_new(&cfg, &enc));
    // printf("ret %d\n", esp_h264_enc_sw_new(&cfg, &enc));

    esp_h264_enc_param_handle_t param_hd = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_sw_get_param_hd(enc, &param_hd));

    /* get_resolution: param_hd is NULL */
    esp_h264_resolution_t res;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_resolution(NULL, &res));

    /* get_resolution: resolution is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_resolution(param_hd, NULL));

    /* set_fps: param_hd is NULL */
    uint8_t fps;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_set_fps(NULL, fps));

    /* get_fps: param_hd is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_fps(NULL, &fps));

    /* get_fps: fps is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_fps(param_hd, NULL));

    /* set_gop: param_hd is NULL */
    uint8_t gop;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_set_gop(NULL, gop));

    /* get_gop: param_hd is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_gop(NULL, &gop));

    /* get_gop: gop is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_gop(param_hd, NULL));

    /* set_bitrate: param_hd is NULL */
    esp_h264_enc_rc_t rc = {
        .qp_min = 26,
        .qp_max = 27,
    };
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_set_bitrate(NULL, rc.bitrate));

    /* get_bitrate: param_hd is NULL  */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_bitrate(NULL, &rc.bitrate));

    /* get_bitrate: bitrate is NULL  */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_get_bitrate(param_hd, NULL));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_open(NULL));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));

    esp_h264_enc_in_frame_t in_frame = {
        .raw_data.buffer = (uint8_t *)1,
        .raw_data.len = 1,
    };
    esp_h264_enc_out_frame_t out_frame = {
        .raw_data.buffer = (uint8_t *)1,
        .raw_data.len = 1,
    };

    /* enc is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_process(NULL, &in_frame, &out_frame));
    /* in_frame is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_process(enc, NULL, &out_frame));
    /* in_frame.raw_data.buffer is NULL */
    in_frame.raw_data.buffer = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_process(enc, &in_frame, &out_frame));
    in_frame.raw_data.buffer = (uint8_t *)1;

    /* out_frame is NULL */
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_process(enc, &in_frame, NULL));
    /* out_frame.raw_data.buffer is NULL */
    out_frame.raw_data.buffer = 0;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_process(enc, &in_frame, &out_frame));
    out_frame.raw_data.buffer = (uint8_t *)1;

    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_close(NULL));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_del(NULL));

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
}

/** ESP_H264_SW_MIN_WIDTH/HEIGHT are both 16, and the resolution check must accept the
 *  minimum value itself, not only strictly-greater values. This only exercises
 *  `esp_h264_enc_sw_new`'s resolution validation, not the full encode pipeline, so it
 *  isn't sensitive to output-buffer sizing at such a tiny resolution. */
TEST_CASE("sw_enc_min_resolution_boundary_test", "[esp_h264]")
{
    esp_h264_enc_cfg_sw_t cfg = { 0 };
    cfg.gop = 5;
    cfg.fps = 30;
    cfg.rc.qp_min = 26;
    cfg.rc.qp_max = 26;
    cfg.pic_type = ESP_H264_RAW_FMT_I420;

    /* width == ESP_H264_SW_MIN_WIDTH, height == ESP_H264_SW_MIN_HEIGHT: must succeed */
    esp_h264_enc_handle_t enc = NULL;
    cfg.res.width = 16;
    cfg.res.height = 16;
    cfg.rc.bitrate = cfg.res.width * cfg.res.height * cfg.fps / 20;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_sw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));

    /* width == ESP_H264_SW_MIN_WIDTH - 1: must still fail */
    cfg.res.width = 15;
    cfg.res.height = 16;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_sw_new(&cfg, &enc));

    /* height == ESP_H264_SW_MIN_HEIGHT - 1: must still fail */
    cfg.res.width = 16;
    cfg.res.height = 15;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_ARG, esp_h264_enc_sw_new(&cfg, &enc));
}

/* Encode two software frames and decode the Annex-B buffer in place. The
 * decoder must not rewrite that buffer. */
TEST_CASE("sw_enc_sw_dec_const_roundtrip_test", "[esp_h264][sw_dual_task]")
{
    const uint16_t width = 64;
    const uint16_t height = 64;
    const uint32_t y_size = (uint32_t)width * height;
    const uint32_t frame_len = y_size + (y_size >> 1);
    const int frames = 2;

    esp_h264_enc_cfg_sw_t enc_cfg = { 0 };
    enc_cfg.gop = 4;
    enc_cfg.fps = 30;
    enc_cfg.res.width = width;
    enc_cfg.res.height = height;
    enc_cfg.rc.bitrate = width * height * enc_cfg.fps / 10;
    enc_cfg.rc.qp_min = 26;
    enc_cfg.rc.qp_max = 26;
    enc_cfg.pic_type = ESP_H264_RAW_FMT_I420;

    esp_h264_enc_handle_t enc = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_sw_new(&enc_cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));

    uint32_t in_cap = frame_len;
    uint8_t *yuv = esp_h264_aligned_calloc(16, 1, frame_len, &in_cap, ESP_H264_MEM_INTERNAL);
    TEST_ASSERT_NOT_NULL(yuv);
    memset(yuv, 0x10, y_size);
    memset(yuv + y_size, 0x80, frame_len - y_size);

    uint32_t out_cap = frame_len;
    uint8_t *bitstream = esp_h264_aligned_calloc(16, 1, frame_len, &out_cap, ESP_H264_MEM_INTERNAL);
    TEST_ASSERT_NOT_NULL(bitstream);

    esp_h264_dec_cfg_sw_t dec_cfg = { 0 };
    dec_cfg.pic_type = ESP_H264_RAW_FMT_I420;
    esp_h264_dec_handle_t dec = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

    int decoded = 0;
    for (int i = 0; i < frames; i++) {
        esp_h264_enc_in_frame_t in_frame = { 0 };
        in_frame.raw_data.buffer = yuv;
        in_frame.raw_data.len = frame_len;
        in_frame.pts = (uint32_t)i * 33;
        esp_h264_enc_out_frame_t out_frame = { 0 };
        out_frame.raw_data.buffer = bitstream;
        out_frame.raw_data.len = out_cap;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in_frame, &out_frame));
        TEST_ASSERT_GREATER_THAN(0, out_frame.length);
        if (i == 0) {
            TEST_ASSERT_EQUAL(ESP_H264_FRAME_TYPE_IDR, out_frame.frame_type);
        }

        uint8_t *saved = malloc(out_frame.length);
        TEST_ASSERT_NOT_NULL(saved);
        memcpy(saved, bitstream, out_frame.length);

        esp_h264_dec_in_frame_t dec_in = { 0 };
        dec_in.raw_data.buffer = bitstream;
        dec_in.raw_data.len = out_frame.length;
        while (dec_in.raw_data.len > 0) {
            esp_h264_dec_out_frame_t dec_out = { 0 };
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_process(dec, &dec_in, &dec_out));
            TEST_ASSERT_GREATER_THAN(0, dec_in.consume);
            dec_in.raw_data.buffer += dec_in.consume;
            dec_in.raw_data.len -= dec_in.consume;
            if (dec_out.out_size > 0) {
                TEST_ASSERT_EQUAL(frame_len, dec_out.out_size);
                decoded++;
            }
        }
        TEST_ASSERT_EQUAL_MEMORY(saved, bitstream, out_frame.length);
        free(saved);
    }
    TEST_ASSERT_EQUAL(frames, decoded);

    esp_h264_free(yuv);
    esp_h264_free(bitstream);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
}

static void sw_fill_i420(uint8_t *yuv, uint16_t width, uint16_t height, uint8_t y, uint8_t u, uint8_t v)
{
    uint32_t y_size = (uint32_t)width * height;
    memset(yuv, y, y_size);
    memset(yuv + y_size, u, y_size >> 2);
    memset(yuv + y_size + (y_size >> 2), v, y_size >> 2);
}

static void sw_assert_near(const uint8_t *got, uint32_t n, uint8_t expect, int tol)
{
    for (uint32_t i = 0; i < n; i++) {
        int diff = (int)got[i] - (int)expect;
        if (diff < 0) {
            diff = -diff;
        }
        TEST_ASSERT_TRUE(diff <= tol);
    }
}

/* 16x16 exercises the narrow-picture filter path. A flat second frame is a P
 * picture, and the decoded samples stay close to the source. */
TEST_CASE("sw_enc_sw_dec_flat_picture_test", "[esp_h264][sw_dual_task]")
{
    const uint16_t sizes[][2] = { { 16, 16 }, { 64, 64 } };
    for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        const uint16_t width = sizes[si][0];
        const uint16_t height = sizes[si][1];
        const uint32_t y_size = (uint32_t)width * height;
        const uint32_t frame_len = y_size + (y_size >> 1);

        esp_h264_enc_cfg_sw_t enc_cfg = { 0 };
        enc_cfg.gop = 4;
        enc_cfg.fps = 30;
        enc_cfg.res.width = width;
        enc_cfg.res.height = height;
        enc_cfg.rc.bitrate = width * height * enc_cfg.fps / 10;
        enc_cfg.rc.qp_min = 26;
        enc_cfg.rc.qp_max = 26;
        enc_cfg.pic_type = ESP_H264_RAW_FMT_I420;

        esp_h264_enc_handle_t enc = NULL;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_sw_new(&enc_cfg, &enc));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));

        uint32_t in_cap = frame_len;
        uint8_t *yuv = esp_h264_aligned_calloc(16, 1, frame_len, &in_cap, ESP_H264_MEM_SPIRAM);
        TEST_ASSERT_NOT_NULL(yuv);
        sw_fill_i420(yuv, width, height, 0x10, 0x80, 0x80);

        uint32_t out_cap = frame_len;
        uint8_t *bitstream = esp_h264_aligned_calloc(16, 1, frame_len, &out_cap, ESP_H264_MEM_SPIRAM);
        TEST_ASSERT_NOT_NULL(bitstream);

        esp_h264_dec_cfg_sw_t dec_cfg = { 0 };
        dec_cfg.pic_type = ESP_H264_RAW_FMT_I420;
        esp_h264_dec_handle_t dec = NULL;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

        int decoded = 0;
        for (int i = 0; i < 2; i++) {
            uint8_t y_value = (i == 0) ? 0x10 : 0x40;
            sw_fill_i420(yuv, width, height, y_value, 0x80, 0x80);
            esp_h264_enc_in_frame_t in_frame = { 0 };
            in_frame.raw_data.buffer = yuv;
            in_frame.raw_data.len = frame_len;
            esp_h264_enc_out_frame_t out_frame = { 0 };
            out_frame.raw_data.buffer = bitstream;
            out_frame.raw_data.len = out_cap;
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in_frame, &out_frame));
            TEST_ASSERT_GREATER_THAN(0, out_frame.length);
            esp_h264_frame_type_t expect_type = (i == 0) ? ESP_H264_FRAME_TYPE_IDR : ESP_H264_FRAME_TYPE_P;
            TEST_ASSERT_EQUAL(expect_type, out_frame.frame_type);

            uint8_t *saved = malloc(out_frame.length);
            TEST_ASSERT_NOT_NULL(saved);
            memcpy(saved, bitstream, out_frame.length);

            esp_h264_dec_in_frame_t dec_in = { 0 };
            dec_in.raw_data.buffer = bitstream;
            dec_in.raw_data.len = out_frame.length;
            while (dec_in.raw_data.len > 0) {
                esp_h264_dec_out_frame_t dec_out = { 0 };
                TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_process(dec, &dec_in, &dec_out));
                TEST_ASSERT_GREATER_THAN(0, dec_in.consume);
                dec_in.raw_data.buffer += dec_in.consume;
                dec_in.raw_data.len -= dec_in.consume;
                if (dec_out.out_size > 0) {
                    TEST_ASSERT_EQUAL(frame_len, dec_out.out_size);
                    sw_assert_near(dec_out.outbuf, y_size, y_value, 8);
                    sw_assert_near(dec_out.outbuf + y_size, y_size >> 1, 0x80, 8);
                    decoded++;
                }
            }
            TEST_ASSERT_EQUAL_MEMORY(saved, bitstream, out_frame.length);
            free(saved);
        }
        TEST_ASSERT_EQUAL(2, decoded);

        esp_h264_resolution_t dec_res = { 0 };
        esp_h264_dec_param_sw_handle_t dec_param = NULL;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_get_param_hd(dec, &dec_param));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_get_resolution(dec_param, &dec_res));
        TEST_ASSERT_EQUAL(width, dec_res.width);
        TEST_ASSERT_EQUAL(height, dec_res.height);

        esp_h264_free(yuv);
        esp_h264_free(bitstream);
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
    }
}

static void sw_check_normal_roundtrip(bool row_pattern)
{
    const uint16_t width = 128;
    const uint16_t height = 128;
    const uint32_t y_size = (uint32_t)width * height;
    const uint32_t frame_len = y_size * 3 / 2;
    const uint8_t gop = 4;
    const int frames = 12;

#if CONFIG_ESP_H264_DUAL_TASK
    printf("dualTaskEnable=1 dualTaskCore=%d dualTaskPriority=%d target=%s\n",
           CONFIG_ESP_H264_DUAL_TASK_CORE, CONFIG_ESP_H264_DUAL_TASK_PRIORITY, CONFIG_IDF_TARGET);
#endif

    esp_h264_enc_cfg_sw_t cfg = {
        .pic_type = ESP_H264_RAW_FMT_I420,
        .res = {.width = width, .height = height},
        .gop = gop,
        .fps = 30,
        .rc = {.bitrate = 500000, .qp_min = 26, .qp_max = 26},
    };
    esp_h264_enc_handle_t enc = NULL;
    esp_h264_dec_handle_t dec = NULL;
    esp_h264_dec_cfg_sw_t dec_cfg = {.pic_type = ESP_H264_RAW_FMT_I420};
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_sw_new(&cfg, &enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

    uint32_t in_cap = frame_len;
    uint32_t out_cap = frame_len;
    uint8_t *yuv = esp_h264_aligned_calloc(16, 1, frame_len, &in_cap, ESP_H264_MEM_SPIRAM);
    uint8_t *bs = esp_h264_aligned_calloc(16, 1, frame_len, &out_cap, ESP_H264_MEM_SPIRAM);
    TEST_ASSERT_NOT_NULL(yuv);
    TEST_ASSERT_NOT_NULL(bs);

    int decoded = 0;
    for (int i = 0; i < frames; ++i) {
        const uint8_t luma = (uint8_t)(32 + i * 12);
        sw_fill_i420(yuv, width, height, luma, 128, 128);
        if (row_pattern) {
            for (uint16_t row = 0; row < height; ++row) {
                memset(yuv + (uint32_t)row * width, 40 + 24 * ((row / 16 + i) % 6), width);
            }
            for (uint16_t row = 0; row < height / 2; ++row) {
                memset(yuv + y_size + (uint32_t)row * (width / 2), 80 + 16 * ((row / 8 + i) % 5), width / 2);
                memset(yuv + y_size + y_size / 4 + (uint32_t)row * (width / 2), 160 - 16 * ((row / 8 + i) % 5), width / 2);
            }
        }
        esp_h264_enc_in_frame_t input = {
            .raw_data = {.buffer = yuv, .len = frame_len},
            .pts = (uint32_t)i * 33,
        };
        esp_h264_enc_out_frame_t output = {.raw_data = {.buffer = bs, .len = out_cap}};
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &input, &output));
        TEST_ASSERT_GREATER_THAN(0, output.length);
        TEST_ASSERT_EQUAL(i % gop == 0 ? ESP_H264_FRAME_TYPE_IDR : ESP_H264_FRAME_TYPE_P, output.frame_type);
        esp_h264_dec_in_frame_t dec_in = {.raw_data = {.buffer = bs, .len = output.length}};
        int before = decoded;
        while (dec_in.raw_data.len > 0) {
            esp_h264_dec_out_frame_t pic = {0};
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_process(dec, &dec_in, &pic));
            TEST_ASSERT_GREATER_THAN(0, dec_in.consume);
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(dec_in.raw_data.len, dec_in.consume);
            dec_in.raw_data.buffer += dec_in.consume;
            dec_in.raw_data.len -= dec_in.consume;
            if (pic.out_size > 0) {
                TEST_ASSERT_NOT_NULL(pic.outbuf);
                TEST_ASSERT_EQUAL_UINT32(frame_len, pic.out_size);
                if (row_pattern) {
                    // Check the interior of every band independently of lossy boundary filtering.
                    for (uint16_t row = 0; row < height; ++row) {
                        if (row % 16 >= 2 && row % 16 < 14) {
                            sw_assert_near(pic.outbuf + (uint32_t)row * width, width,
                                           40 + 24 * ((row / 16 + i) % 6), 12);
                        }
                    }
                    for (uint16_t row = 0; row < height / 2; ++row) {
                        if (row % 8 >= 2 && row % 8 < 6) {
                            sw_assert_near(pic.outbuf + y_size + (uint32_t)row * (width / 2), width / 2,
                                           80 + 16 * ((row / 8 + i) % 5), 12);
                            sw_assert_near(pic.outbuf + y_size + y_size / 4 + (uint32_t)row * (width / 2), width / 2,
                                           160 - 16 * ((row / 8 + i) % 5), 12);
                        }
                    }
                } else {
                    sw_assert_near(pic.outbuf, y_size, luma, 12);
                    sw_assert_near(pic.outbuf + y_size, frame_len - y_size, 128, 12);
                }
                ++decoded;
            }
        }
        TEST_ASSERT_EQUAL(before + 1, decoded);
    }

    TEST_ASSERT_EQUAL(frames, decoded);
    printf("Normal roundtrip (row pattern=%d): decoded=%d/%d\n", row_pattern, decoded, frames);
    esp_h264_free(yuv);
    esp_h264_free(bs);
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
}

#if CONFIG_ESP_H264_DUAL_TASK
TEST_CASE("sw_dual_task_normal_roundtrip_test", "[esp_h264][sw_dual_task]")
{
    sw_check_normal_roundtrip(false);
}
#endif

TEST_CASE("sw_enc_sw_dec_multirow_pixel_test", "[esp_h264][sw_dual_task]")
{
    sw_check_normal_roundtrip(true);
}

/* Replay one valid sequence after releasing the decoder. Every output byte,
 * including the chroma planes and macroblock-row boundaries, must be stable. */
static void sw_check_valid_sequence_replay(bool check_rejected_call)
{
    const uint16_t width = 64;
    const uint16_t height = 64;
    const uint32_t y_size = (uint32_t)width * height;
    const uint32_t frame_len = y_size * 3 / 2;
    enum { frames = 8 };
    uint32_t in_cap = frame_len;
    uint32_t stream_cap = frames * frame_len;
    uint32_t ref_cap = frames * frame_len;
    uint8_t *yuv = NULL;
    uint8_t *stream = NULL;
    uint8_t *reference = NULL;
    esp_h264_enc_handle_t enc = NULL;
    esp_h264_dec_handle_t dec = NULL;
    bool enc_open = false;
    bool dec_open = false;
    const char *phase = "allocation";
    int pass = -1;
    int frame = -1;
    char failure[256] = {0};

#define REPLAY_RECORD_IMPL(condition, text) do { \
        if (!(condition) && failure[0] == '\0') { \
            snprintf(failure, sizeof(failure), "%s pass=%d frame=%d line=%d: %s", \
                     phase, pass, frame, __LINE__, text); \
            printf("Replay failure: %s\n", failure); \
        } \
    } while (0)
#define REPLAY_RECORD(condition) REPLAY_RECORD_IMPL(condition, #condition)
#define REPLAY_REQUIRE(condition) do { \
        REPLAY_RECORD_IMPL(condition, #condition); \
        if (failure[0] != '\0') { \
            goto cleanup; \
        } \
    } while (0)

    yuv = esp_h264_aligned_calloc(16, 1, frame_len, &in_cap, ESP_H264_MEM_SPIRAM);
    REPLAY_REQUIRE(yuv != NULL);
    stream = esp_h264_aligned_calloc(16, 1, stream_cap, &stream_cap, ESP_H264_MEM_SPIRAM);
    REPLAY_REQUIRE(stream != NULL);
    reference = esp_h264_aligned_calloc(16, 1, ref_cap, &ref_cap, ESP_H264_MEM_SPIRAM);
    REPLAY_REQUIRE(reference != NULL);

    esp_h264_enc_cfg_sw_t cfg = {
        .pic_type = ESP_H264_RAW_FMT_I420,
        .res = {.width = width, .height = height},
        .gop = 4,
        .fps = 30,
        .rc = {.bitrate = 500000, .qp_min = 26, .qp_max = 26},
    };
    phase = "encoder setup";
    REPLAY_REQUIRE(esp_h264_enc_sw_new(&cfg, &enc) == ESP_H264_ERR_OK);
    REPLAY_REQUIRE(enc != NULL);
    REPLAY_REQUIRE(esp_h264_enc_open(enc) == ESP_H264_ERR_OK);
    enc_open = true;

    uint32_t lengths[frames] = {0};
    phase = "encode";
    for (int i = 0; i < frames; ++i) {
        frame = i;
        sw_fill_i420(yuv, width, height, 48 + 16 * i, 96 + 8 * i, 160 - 8 * i);
        for (uint16_t row = 0; row < height; ++row) {
            memset(yuv + (uint32_t)row * width, 48 + 16 * i + 24 * (row / 16), width);
        }
        esp_h264_enc_in_frame_t in = {
            .raw_data = {.buffer = yuv, .len = frame_len},
            .pts = (uint32_t)i * 33,
        };
        esp_h264_enc_out_frame_t out = {
            .raw_data = {.buffer = stream + (uint32_t)i * frame_len, .len = frame_len},
        };
        REPLAY_REQUIRE(esp_h264_enc_process(enc, &in, &out) == ESP_H264_ERR_OK);
        REPLAY_REQUIRE(out.length > 0 && out.length <= frame_len);
        lengths[i] = out.length;
    }
    phase = "encoder release";
    REPLAY_RECORD(esp_h264_enc_close(enc) == ESP_H264_ERR_OK);
    enc_open = false;
    REPLAY_RECORD(esp_h264_enc_del(enc) == ESP_H264_ERR_OK);
    enc = NULL;
    if (failure[0] != '\0') {
        goto cleanup;
    }

    for (pass = 0; pass < 2; ++pass) {
        phase = "decoder setup";
        frame = -1;
        esp_h264_dec_cfg_sw_t dec_cfg = {.pic_type = ESP_H264_RAW_FMT_I420};
        REPLAY_REQUIRE(esp_h264_dec_sw_new(&dec_cfg, &dec) == ESP_H264_ERR_OK);
        REPLAY_REQUIRE(dec != NULL);
        REPLAY_REQUIRE(esp_h264_dec_open(dec) == ESP_H264_ERR_OK);
        dec_open = true;
        int decoded = 0;
        phase = "decode";
        for (int i = 0; i < frames; ++i) {
            frame = i;
            if (check_rejected_call && pass == 1 && i == 1) {
                phase = "public API rejection";
                esp_h264_dec_param_sw_handle_t param = NULL;
                esp_h264_resolution_t before_res = {0};
                esp_h264_resolution_t after_res = {0};
                esp_h264_dec_out_frame_t rejected = {0};

                REPLAY_REQUIRE(esp_h264_dec_sw_get_param_hd(dec, &param) == ESP_H264_ERR_OK);
                REPLAY_REQUIRE(param != NULL);
                REPLAY_REQUIRE(esp_h264_dec_get_resolution(param, &before_res) == ESP_H264_ERR_OK);
                REPLAY_REQUIRE(before_res.width == width && before_res.height == height);
                // Rejected by the public interface before the codec processes any input.
                REPLAY_REQUIRE(esp_h264_dec_process(dec, NULL, &rejected) == ESP_H264_ERR_ARG);
                REPLAY_REQUIRE(esp_h264_dec_get_resolution(param, &after_res) == ESP_H264_ERR_OK);
                REPLAY_REQUIRE(after_res.width == before_res.width && after_res.height == before_res.height);
                phase = "decode";
            }
            esp_h264_dec_in_frame_t in = {
                .raw_data = {.buffer = stream + (uint32_t)i * frame_len, .len = lengths[i]},
            };
            int before = decoded;
            while (in.raw_data.len > 0) {
                esp_h264_dec_out_frame_t out = {0};
                REPLAY_REQUIRE(esp_h264_dec_process(dec, &in, &out) == ESP_H264_ERR_OK);
                REPLAY_REQUIRE(in.consume > 0 && in.consume <= in.raw_data.len);
                in.raw_data.buffer += in.consume;
                in.raw_data.len -= in.consume;
                if (out.out_size > 0) {
                    REPLAY_REQUIRE(out.outbuf != NULL);
                    REPLAY_REQUIRE(out.out_size == frame_len);
                    REPLAY_REQUIRE(decoded < frames);
                    uint8_t *expected = reference + (uint32_t)decoded * frame_len;
                    if (pass == 0) {
                        memcpy(expected, out.outbuf, frame_len);
                    } else {
                        phase = "pixel comparison";
                        REPLAY_REQUIRE(memcmp(expected, out.outbuf, frame_len) == 0);
                        phase = "decode";
                    }
                    ++decoded;
                }
            }
            REPLAY_REQUIRE(decoded == before + 1);
        }
        REPLAY_REQUIRE(decoded == frames);
        phase = "decoder release";
        REPLAY_RECORD(esp_h264_dec_close(dec) == ESP_H264_ERR_OK);
        dec_open = false;
        REPLAY_RECORD(esp_h264_dec_del(dec) == ESP_H264_ERR_OK);
        dec = NULL;
        if (failure[0] != '\0') {
            goto cleanup;
        }
    }

cleanup:
    phase = "cleanup";
    if (dec != NULL) {
        if (dec_open) {
            REPLAY_RECORD(esp_h264_dec_close(dec) == ESP_H264_ERR_OK);
        }
        REPLAY_RECORD(esp_h264_dec_del(dec) == ESP_H264_ERR_OK);
    }
    if (enc != NULL) {
        if (enc_open) {
            REPLAY_RECORD(esp_h264_enc_close(enc) == ESP_H264_ERR_OK);
        }
        REPLAY_RECORD(esp_h264_enc_del(enc) == ESP_H264_ERR_OK);
    }
    esp_h264_free(reference);
    esp_h264_free(stream);
    esp_h264_free(yuv);

#undef REPLAY_REQUIRE
#undef REPLAY_RECORD
#undef REPLAY_RECORD_IMPL

    if (failure[0] != '\0') {
        TEST_FAIL_MESSAGE(failure);
    }
}


TEST_CASE("sw_dec_valid_sequence_replay_test", "[esp_h264][sw_dual_task]")
{
    sw_check_valid_sequence_replay(false);
}

/* A rejected API request must not disturb the active decoder or the output
 * of subsequent valid frames. This exercises interface validation only. */
TEST_CASE("sw_dec_api_rejection_state_test", "[esp_h264][sw_dual_task]")
{
    sw_check_valid_sequence_replay(true);
}

/* IDR frames land on GOP boundaries, including a 16-pixel-wide picture. */
TEST_CASE("sw_enc_sw_dec_gop_test", "[esp_h264][sw_dual_task]")
{
    const uint16_t sizes[][2] = { { 16, 16 }, { 32, 16 } };
    const uint8_t gops[] = { 1, 4 };
    for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        for (size_t gi = 0; gi < sizeof(gops) / sizeof(gops[0]); gi++) {
            const uint16_t width = sizes[si][0];
            const uint16_t height = sizes[si][1];
            const uint8_t gop = gops[gi];
            const uint32_t frame_len = (uint32_t)width * height * 3 / 2;
            const int frames = gop + 1;

            esp_h264_enc_cfg_sw_t enc_cfg = { 0 };
            enc_cfg.gop = gop;
            enc_cfg.fps = 30;
            enc_cfg.res.width = width;
            enc_cfg.res.height = height;
            enc_cfg.rc.bitrate = width * height * enc_cfg.fps / 10;
            enc_cfg.rc.qp_min = 26;
            enc_cfg.rc.qp_max = 26;
            enc_cfg.pic_type = ESP_H264_RAW_FMT_I420;

            esp_h264_enc_handle_t enc = NULL;
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_sw_new(&enc_cfg, &enc));
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));

            uint32_t in_cap = frame_len;
            uint8_t *yuv = esp_h264_aligned_calloc(16, 1, frame_len, &in_cap, ESP_H264_MEM_SPIRAM);
            TEST_ASSERT_NOT_NULL(yuv);

            uint32_t out_cap = frame_len;
            uint8_t *bitstream = esp_h264_aligned_calloc(16, 1, frame_len, &out_cap, ESP_H264_MEM_SPIRAM);
            TEST_ASSERT_NOT_NULL(bitstream);

            esp_h264_dec_cfg_sw_t dec_cfg = { 0 };
            dec_cfg.pic_type = ESP_H264_RAW_FMT_I420;
            esp_h264_dec_handle_t dec = NULL;
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

            int decoded = 0;
            for (int i = 0; i < frames; i++) {
                sw_fill_i420(yuv, width, height, (uint8_t)(0x20 + i * 16), 0x80, 0x80);
                esp_h264_enc_in_frame_t in_frame = { 0 };
                in_frame.raw_data.buffer = yuv;
                in_frame.raw_data.len = frame_len;
                in_frame.pts = (uint32_t)i * 33;
                esp_h264_enc_out_frame_t out_frame = { 0 };
                out_frame.raw_data.buffer = bitstream;
                out_frame.raw_data.len = out_cap;
                TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in_frame, &out_frame));
                TEST_ASSERT_GREATER_THAN(0, out_frame.length);
                esp_h264_frame_type_t expect_type = ((i % gop) == 0) ? ESP_H264_FRAME_TYPE_IDR : ESP_H264_FRAME_TYPE_P;
                TEST_ASSERT_EQUAL(expect_type, out_frame.frame_type);
                TEST_ASSERT_TRUE(out_frame.length + 4 <= out_cap);

                uint8_t *saved = malloc(out_frame.length);
                TEST_ASSERT_NOT_NULL(saved);
                memcpy(saved, bitstream, out_frame.length);
                memset(bitstream + out_frame.length, 0x5a, 4);

                esp_h264_dec_in_frame_t dec_in = { 0 };
                dec_in.raw_data.buffer = bitstream;
                dec_in.raw_data.len = out_frame.length;
                while (dec_in.raw_data.len > 0) {
                    esp_h264_dec_out_frame_t dec_out = { 0 };
                    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_process(dec, &dec_in, &dec_out));
                    TEST_ASSERT_GREATER_THAN(0, dec_in.consume);
                    dec_in.raw_data.buffer += dec_in.consume;
                    dec_in.raw_data.len -= dec_in.consume;
                    if (dec_out.out_size > 0) {
                        TEST_ASSERT_EQUAL(frame_len, dec_out.out_size);
                        decoded++;
                    }
                }
                TEST_ASSERT_EQUAL_MEMORY(saved, bitstream, out_frame.length);
                TEST_ASSERT_EQUAL_HEX8(0x5a, bitstream[out_frame.length]);
                TEST_ASSERT_EQUAL_HEX8(0x5a, bitstream[out_frame.length + 3]);
                free(saved);
            }
            TEST_ASSERT_EQUAL(frames, decoded);

            esp_h264_free(yuv);
            esp_h264_free(bitstream);
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
        }
    }
}

/* Level 0 and an oversized width are rejected, and the Annex-B bytes stay put. */
TEST_CASE("sw_dec_reject_bad_sps_test", "[esp_h264]")
{
    const uint8_t level0[] = { 0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x00, 0xda, 0x60 };
    const uint8_t too_wide[] = { 0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x0a, 0xda, 0x00, 0x00, 0x90, 0x01 };
    const uint8_t *patterns[] = { level0, too_wide };
    const uint32_t lengths[] = { sizeof(level0), sizeof(too_wide) };

    for (size_t i = 0; i < 2; i++) {
        uint8_t buf[16];
        memcpy(buf, patterns[i], lengths[i]);
        esp_h264_dec_cfg_sw_t cfg = { 0 };
        cfg.pic_type = ESP_H264_RAW_FMT_I420;
        esp_h264_dec_handle_t dec = NULL;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&cfg, &dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

        esp_h264_dec_in_frame_t in_frame = { 0 };
        in_frame.raw_data.buffer = buf;
        in_frame.raw_data.len = lengths[i];
        esp_h264_dec_out_frame_t out_frame = { 0 };
        TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, esp_h264_dec_process(dec, &in_frame, &out_frame));
        TEST_ASSERT_EQUAL(0, out_frame.out_size);
        TEST_ASSERT_NULL(out_frame.outbuf);
        TEST_ASSERT_EQUAL_MEMORY(patterns[i], buf, lengths[i]);

        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
    }
}

/* A zero-length or tiny caller buffer is rejected and is not written past. */
TEST_CASE("sw_enc_short_output_buffer_test", "[esp_h264]")
{
    const uint32_t declared[] = { 0, 4 };
    for (size_t i = 0; i < 2; i++) {
        esp_h264_enc_cfg_sw_t cfg = { 0 };
        cfg.gop = 4;
        cfg.fps = 30;
        cfg.res.width = 16;
        cfg.res.height = 16;
        cfg.rc.bitrate = 16 * 16 * cfg.fps / 10;
        cfg.rc.qp_min = 26;
        cfg.rc.qp_max = 26;
        cfg.pic_type = ESP_H264_RAW_FMT_I420;

        esp_h264_enc_handle_t enc = NULL;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_sw_new(&cfg, &enc));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));

        uint32_t in_cap = 16 * 16 * 3 / 2;
        uint8_t *yuv = esp_h264_aligned_calloc(16, 1, in_cap, &in_cap, ESP_H264_MEM_INTERNAL);
        TEST_ASSERT_NOT_NULL(yuv);
        sw_fill_i420(yuv, 16, 16, 0x10, 0x80, 0x80);

        uint32_t out_cap = 0;
        uint8_t *bitstream = esp_h264_aligned_calloc(16, 1, 64, &out_cap, ESP_H264_MEM_INTERNAL);
        TEST_ASSERT_NOT_NULL(bitstream);
        memset(bitstream, 0xa5, out_cap);

        esp_h264_enc_in_frame_t in_frame = { 0 };
        in_frame.raw_data.buffer = yuv;
        in_frame.raw_data.len = 16 * 16 * 3 / 2;
        esp_h264_enc_out_frame_t out_frame = { 0 };
        out_frame.raw_data.buffer = bitstream;
        out_frame.raw_data.len = declared[i];
        TEST_ASSERT_EQUAL(ESP_H264_ERR_MEM, esp_h264_enc_process(enc, &in_frame, &out_frame));
        TEST_ASSERT_EQUAL(0, out_frame.length);
        for (uint32_t b = declared[i]; b < out_cap; b++) {
            TEST_ASSERT_EQUAL_HEX8(0xa5, bitstream[b]);
        }

        esp_h264_free(yuv);
        esp_h264_free(bitstream);
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
    }
}

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t bit_pos;
} sw_bit_writer_t;

static void sw_bw_init(sw_bit_writer_t *bw, uint8_t *buf, size_t cap)
{
    memset(buf, 0, cap);
    bw->buf = buf;
    bw->cap = cap;
    bw->bit_pos = 0;
}

static void sw_bw_put_bit(sw_bit_writer_t *bw, uint32_t bit)
{
    size_t byte_idx = bw->bit_pos >> 3;
    size_t bit_idx = 7 - (bw->bit_pos & 7);
    TEST_ASSERT_LESS_THAN_UINT(bw->cap, byte_idx);
    if (bit & 1u) {
        bw->buf[byte_idx] |= (uint8_t)(1u << bit_idx);
    }
    bw->bit_pos++;
}

static void sw_bw_put_bits(sw_bit_writer_t *bw, uint32_t val, int n)
{
    for (int i = n - 1; i >= 0; i--) {
        sw_bw_put_bit(bw, (val >> i) & 1u);
    }
}

static void sw_bw_put_ue(sw_bit_writer_t *bw, uint32_t v)
{
    uint32_t x = v + 1;
    int bits = 0;
    for (uint32_t t = x; t > 1; t >>= 1) {
        bits++;
    }
    sw_bw_put_bits(bw, 0, bits);
    sw_bw_put_bits(bw, x, bits + 1);
}

static void sw_bw_put_se(sw_bit_writer_t *bw, int32_t v)
{
    uint32_t u = (v <= 0) ? (uint32_t)(-2 * v) : (uint32_t)(2 * v - 1);
    sw_bw_put_ue(bw, u);
}

static void sw_bw_align_zero(sw_bit_writer_t *bw)
{
    while (bw->bit_pos & 7) {
        sw_bw_put_bit(bw, 0);
    }
}

static size_t sw_bw_finish_rbsp(sw_bit_writer_t *bw)
{
    sw_bw_put_bit(bw, 1);
    sw_bw_align_zero(bw);
    return bw->bit_pos >> 3;
}

static size_t sw_emit_annexb_nal(uint8_t *out, size_t cap, uint8_t nal_hdr, const uint8_t *rbsp, size_t rbsp_len)
{
    size_t pos = 0;
    int zeros = 0;
    TEST_ASSERT_GREATER_OR_EQUAL_UINT(5, cap);
    out[pos++] = 0x00;
    out[pos++] = 0x00;
    out[pos++] = 0x00;
    out[pos++] = 0x01;
    out[pos++] = nal_hdr;
    for (size_t i = 0; i < rbsp_len; i++) {
        if (zeros == 2 && rbsp[i] <= 3) {
            TEST_ASSERT_LESS_THAN_UINT(cap, pos);
            out[pos++] = 0x03;
            zeros = 0;
        }
        TEST_ASSERT_LESS_THAN_UINT(cap, pos);
        out[pos++] = rbsp[i];
        zeros = (rbsp[i] == 0) ? (zeros + 1) : 0;
    }
    return pos;
}

static size_t sw_build_sps_id(uint8_t *out, size_t cap, uint32_t sps_id,
                              uint32_t w_mbs, uint32_t h_mbs, uint32_t max_ref)
{
    uint8_t rbsp[64];
    sw_bit_writer_t bw;
    sw_bw_init(&bw, rbsp, sizeof(rbsp));
    sw_bw_put_bits(&bw, 66, 8);       /* profile_idc = Baseline */
    sw_bw_put_bits(&bw, 0xC0, 8);     /* constraint flags */
    sw_bw_put_bits(&bw, 30, 8);       /* level_idc */
    sw_bw_put_ue(&bw, sps_id);        /* seq_parameter_set_id */
    sw_bw_put_ue(&bw, 0);             /* log2_max_frame_num_minus4 */
    sw_bw_put_ue(&bw, 0);             /* pic_order_cnt_type */
    sw_bw_put_ue(&bw, 0);             /* log2_max_pic_order_cnt_lsb_minus4 */
    sw_bw_put_ue(&bw, max_ref);       /* num_ref_frames */
    sw_bw_put_bit(&bw, 1);            /* gaps_in_frame_num_value_allowed_flag */
    sw_bw_put_ue(&bw, w_mbs - 1);     /* pic_width_in_mbs_minus1 */
    sw_bw_put_ue(&bw, h_mbs - 1);     /* pic_height_in_map_units_minus1 */
    sw_bw_put_bit(&bw, 1);            /* frame_mbs_only_flag */
    sw_bw_put_bit(&bw, 1);            /* direct_8x8_inference_flag */
    sw_bw_put_bit(&bw, 0);            /* frame_cropping_flag */
    sw_bw_put_bit(&bw, 0);            /* vui_parameters_present_flag */
    size_t len = sw_bw_finish_rbsp(&bw);
    return sw_emit_annexb_nal(out, cap, (3u << 5) | 7u, rbsp, len);
}

static size_t sw_build_sps(uint8_t *out, size_t cap, uint32_t w_mbs, uint32_t h_mbs, uint32_t max_ref)
{
    return sw_build_sps_id(out, cap, 0, w_mbs, h_mbs, max_ref);
}

static size_t sw_build_pps_id(uint8_t *out, size_t cap, uint32_t pps_id,
                              uint32_t sps_id, uint32_t redundant_present)
{
    uint8_t rbsp[64];
    sw_bit_writer_t bw;
    sw_bw_init(&bw, rbsp, sizeof(rbsp));
    sw_bw_put_ue(&bw, pps_id);            /* pic_parameter_set_id */
    sw_bw_put_ue(&bw, sps_id);            /* seq_parameter_set_id */
    sw_bw_put_bit(&bw, 0);                /* entropy_coding_mode_flag */
    sw_bw_put_bit(&bw, 0);                /* pic_order_present_flag */
    sw_bw_put_ue(&bw, 0);                 /* num_slice_groups_minus1 */
    sw_bw_put_ue(&bw, 0);                 /* num_ref_idx_l0_active_minus1 */
    sw_bw_put_ue(&bw, 0);                 /* num_ref_idx_l1_active_minus1 */
    sw_bw_put_bit(&bw, 0);                /* weighted_pred_flag */
    sw_bw_put_bits(&bw, 0, 2);            /* weighted_bipred_idc */
    sw_bw_put_se(&bw, 0);                 /* pic_init_qp_minus26 */
    sw_bw_put_se(&bw, 0);                 /* pic_init_qs_minus26 */
    sw_bw_put_se(&bw, 0);                 /* chroma_qp_index_offset */
    sw_bw_put_bit(&bw, 1);                /* deblocking_filter_control_present_flag */
    sw_bw_put_bit(&bw, 0);                /* constrained_intra_pred_flag */
    sw_bw_put_bit(&bw, redundant_present);
    size_t len = sw_bw_finish_rbsp(&bw);
    return sw_emit_annexb_nal(out, cap, (3u << 5) | 8u, rbsp, len);
}

static size_t sw_build_pps(uint8_t *out, size_t cap, uint32_t redundant_present)
{
    return sw_build_pps_id(out, cap, 0, 0, redundant_present);
}

static size_t sw_build_ipcm_slice_ex(uint8_t *out, size_t cap, int is_idr, uint32_t pps_id,
                                     uint32_t idr_pic_id, uint32_t first_mb, uint32_t mb_count,
                                     uint32_t frame_num, uint32_t poc_lsb, int redundant_present,
                                     uint32_t redundant_cnt, uint32_t deblock_idc,
                                     uint8_t y, uint8_t cb, uint8_t cr, int truncate_tail)
{
    uint8_t *rbsp = malloc(mb_count * 400 + 128);
    TEST_ASSERT_NOT_NULL(rbsp);
    sw_bit_writer_t bw;
    sw_bw_init(&bw, rbsp, mb_count * 400 + 128);
    sw_bw_put_ue(&bw, first_mb);
    sw_bw_put_ue(&bw, 2); /* I_SLICE */
    sw_bw_put_ue(&bw, pps_id);
    sw_bw_put_bits(&bw, frame_num & 0x0Fu, 4);
    if (is_idr) {
        sw_bw_put_ue(&bw, idr_pic_id);
    }
    sw_bw_put_bits(&bw, poc_lsb & 0x0Fu, 4);
    if (redundant_present) {
        sw_bw_put_ue(&bw, redundant_cnt);
    }
    if (is_idr) {
        sw_bw_put_bit(&bw, 0); /* no_output_of_prior_pics_flag */
        sw_bw_put_bit(&bw, 0); /* long_term_reference_flag */
    } else {
        sw_bw_put_bit(&bw, 0); /* adaptive_ref_pic_marking_mode_flag */
    }
    sw_bw_put_se(&bw, 0); /* slice_qp_delta */
    sw_bw_put_ue(&bw, deblock_idc);
    if (deblock_idc != 1) {
        sw_bw_put_se(&bw, 0);
        sw_bw_put_se(&bw, 0);
    }
    for (uint32_t i = 0; i < mb_count; i++) {
        sw_bw_put_ue(&bw, 25); /* I_PCM in I-slice */
        sw_bw_align_zero(&bw);
        for (int p = 0; p < 256; p++) {
            sw_bw_put_bits(&bw, y, 8);
        }
        for (int p = 0; p < 64; p++) {
            sw_bw_put_bits(&bw, cb, 8);
        }
        for (int p = 0; p < 64; p++) {
            sw_bw_put_bits(&bw, cr, 8);
        }
    }

    size_t len;
    if (truncate_tail) {
        sw_bw_put_ue(&bw, 25);
        sw_bw_align_zero(&bw);
        sw_bw_put_bits(&bw, 0x55, 8);
        len = (bw.bit_pos + 7) >> 3;
    } else {
        len = sw_bw_finish_rbsp(&bw);
    }
    uint8_t nal_hdr = (uint8_t)((3u << 5) | (is_idr ? 5u : 1u));
    size_t nal_len = sw_emit_annexb_nal(out, cap, nal_hdr, rbsp, len);
    free(rbsp);
    return nal_len;
}

static size_t sw_build_ipcm_slice(uint8_t *out, size_t cap, int is_idr, uint32_t first_mb,
                                  uint32_t mb_count, uint32_t frame_num, uint32_t poc_lsb,
                                  int redundant_present, uint32_t redundant_cnt,
                                  uint32_t deblock_idc, uint8_t y, uint8_t cb, uint8_t cr,
                                  int truncate_tail)
{
    return sw_build_ipcm_slice_ex(out, cap, is_idr, 0, 0, first_mb, mb_count, frame_num,
                                  poc_lsb, redundant_present, redundant_cnt, deblock_idc,
                                  y, cb, cr, truncate_tail);
}

static void sw_assert_mb_exact(const uint8_t *pic, uint32_t w_mbs, uint32_t h_mbs,
                               uint32_t mb_row, uint32_t mb_col,
                               uint8_t exp_y, uint8_t exp_cb, uint8_t exp_cr)
{
    uint32_t w = w_mbs * 16;
    uint32_t size_in_mbs = w_mbs * h_mbs;
    const uint8_t *y_plane = pic;
    const uint8_t *cb_plane = pic + (size_in_mbs << 8);
    const uint8_t *cr_plane = cb_plane + (size_in_mbs << 6);

    for (uint32_t r = 0; r < 16; r++) {
        for (uint32_t c = 0; c < 16; c++) {
            TEST_ASSERT_EQUAL_HEX8(exp_y, y_plane[(mb_row * 16 + r) * w + mb_col * 16 + c]);
        }
    }
    for (uint32_t r = 0; r < 8; r++) {
        for (uint32_t c = 0; c < 8; c++) {
            TEST_ASSERT_EQUAL_HEX8(exp_cb, cb_plane[(mb_row * 8 + r) * (w / 2) + mb_col * 8 + c]);
            TEST_ASSERT_EQUAL_HEX8(exp_cr, cr_plane[(mb_row * 8 + r) * (w / 2) + mb_col * 8 + c]);
        }
    }
}

static esp_h264_err_t sw_dec_feed_nal(esp_h264_dec_handle_t dec, uint8_t *nal, uint32_t nal_len,
                                      esp_h264_dec_out_frame_t *last_pic)
{
    esp_h264_dec_in_frame_t in = { 0 };
    in.raw_data.buffer = nal;
    in.raw_data.len = nal_len;
    while (in.raw_data.len > 0) {
        esp_h264_dec_out_frame_t out = { 0 };
        esp_h264_err_t ret = esp_h264_dec_process(dec, &in, &out);
        if (ret != ESP_H264_ERR_OK) {
            return ret;
        }
        if (out.out_size > 0 && last_pic != NULL) {
            *last_pic = out;
        }
        if (in.consume == 0) {
            break;
        }
        in.raw_data.buffer += in.consume;
        in.raw_data.len -= in.consume;
    }
    return ESP_H264_ERR_OK;
}

/* Redundant slice revisiting an already-flushed row must preserve primary
 * pixels instead of publishing stale currBuffer data, with deblocking enabled. */
TEST_CASE("sw_dec_redundant_slice_revisit_test", "[esp_h264]")
{
    uint8_t *sps = malloc(128);
    uint8_t *pps = malloc(128);
    uint8_t *s0 = malloc(2048);
    uint8_t *s_red = malloc(2048);
    uint8_t *s1 = malloc(1024);
    TEST_ASSERT_TRUE(sps && pps && s0 && s_red && s1);

    uint32_t sps_len = (uint32_t)sw_build_sps(sps, 128, 2, 2, 1);
    uint32_t pps_len = (uint32_t)sw_build_pps(pps, 128, 1);
    uint32_t s0_len = (uint32_t)sw_build_ipcm_slice(s0, 2048, 1, 0, 3, 0, 0, 1, 0, 0, 0x40, 0x50, 0x60, 0);
    uint32_t sred_len = (uint32_t)sw_build_ipcm_slice(s_red, 2048, 1, 0, 2, 0, 0, 1, 1, 0, 0xAA, 0xBB, 0xCC, 0);
    uint32_t s1_len = (uint32_t)sw_build_ipcm_slice(s1, 1024, 1, 3, 1, 0, 0, 1, 0, 0, 0x40, 0x50, 0x60, 0);

    esp_h264_dec_cfg_sw_t dec_cfg = { .pic_type = ESP_H264_RAW_FMT_I420 };
    esp_h264_dec_handle_t dec = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

    esp_h264_dec_out_frame_t pic = { 0 };
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, sps, sps_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, pps, pps_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s0, s0_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s_red, sred_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s1, s1_len, &pic));
    TEST_ASSERT_NOT_NULL(pic.outbuf);
    TEST_ASSERT_EQUAL_UINT32(32 * 32 * 3 / 2, pic.out_size);

    for (uint32_t r = 0; r < 2; r++) {
        for (uint32_t c = 0; c < 2; c++) {
            sw_assert_mb_exact(pic.outbuf, 2, 2, r, c, 0x40, 0x50, 0x60);
        }
    }

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
    free(sps);
    free(pps);
    free(s0);
    free(s_red);
    free(s1);
}

/* A multi-row redundant slice that fills a Row-0 hole and fails on Row 1 must
 * roll back cleanly so a subsequent primary slice can decode that hole. */
TEST_CASE("sw_dec_failed_multirow_redundant_slice_test", "[esp_h264][sw_dual_task]")
{
    uint8_t *sps = malloc(128);
    uint8_t *pps = malloc(128);
    uint8_t *s0 = malloc(1024);
    uint8_t *s_red_bad = malloc(2048);
    uint8_t *s1 = malloc(2048);
    TEST_ASSERT_TRUE(sps && pps && s0 && s_red_bad && s1);

    uint32_t sps_len = (uint32_t)sw_build_sps(sps, 128, 2, 2, 1);
    uint32_t pps_len = (uint32_t)sw_build_pps(pps, 128, 1);
    uint32_t s0_len = (uint32_t)sw_build_ipcm_slice(s0, 1024, 1, 0, 1, 0, 0, 1, 0, 1, 0x20, 0x30, 0x40, 0);
    uint32_t sbad_len = (uint32_t)sw_build_ipcm_slice(s_red_bad, 2048, 1, 0, 2, 0, 0, 1, 1, 1, 0x99, 0x88, 0x77, 1);
    uint32_t s1_len = (uint32_t)sw_build_ipcm_slice(s1, 2048, 1, 1, 3, 0, 0, 1, 0, 1, 0x55, 0x66, 0x77, 0);

    esp_h264_dec_cfg_sw_t dec_cfg = { .pic_type = ESP_H264_RAW_FMT_I420 };
    esp_h264_dec_handle_t dec = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

    esp_h264_dec_out_frame_t pic = { 0 };
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, sps, sps_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, pps, pps_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s0, s0_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, sw_dec_feed_nal(dec, s_red_bad, sbad_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s1, s1_len, &pic));
    TEST_ASSERT_NOT_NULL(pic.outbuf);
    TEST_ASSERT_EQUAL_UINT32(32 * 32 * 3 / 2, pic.out_size);

    sw_assert_mb_exact(pic.outbuf, 2, 2, 0, 0, 0x20, 0x30, 0x40);
    sw_assert_mb_exact(pic.outbuf, 2, 2, 0, 1, 0x55, 0x66, 0x77);
    sw_assert_mb_exact(pic.outbuf, 2, 2, 1, 0, 0x55, 0x66, 0x77);
    sw_assert_mb_exact(pic.outbuf, 2, 2, 1, 1, 0x55, 0x66, 0x77);

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
    free(sps);
    free(pps);
    free(s0);
    free(s_red_bad);
    free(s1);
}

/* Out-of-order slices ending mid-row exercise row-switch flush, partial-row
 * publishing, and mid-row filter synchronization (including dual-task mode). */
TEST_CASE("sw_dec_multislice_midrow_finish_test", "[esp_h264][sw_dual_task]")
{
    uint8_t *sps = malloc(128);
    uint8_t *pps = malloc(128);
    uint8_t *s_row1 = malloc(3072);
    uint8_t *s_r0_right = malloc(2048);
    uint8_t *s_r0_left = malloc(2048);
    TEST_ASSERT_TRUE(sps && pps && s_row1 && s_r0_right && s_r0_left);

    uint32_t sps_len = (uint32_t)sw_build_sps(sps, 128, 4, 2, 1);
    uint32_t pps_len = (uint32_t)sw_build_pps(pps, 128, 0);
    uint32_t s_row1_len = (uint32_t)sw_build_ipcm_slice(s_row1, 3072, 1, 4, 4, 0, 0, 0, 0, 1, 0x30, 0x70, 0x90, 0);
    uint32_t s_r0r_len = (uint32_t)sw_build_ipcm_slice(s_r0_right, 2048, 1, 2, 2, 0, 0, 0, 0, 1, 0x50, 0x60, 0xA0, 0);
    uint32_t s_r0l_len = (uint32_t)sw_build_ipcm_slice(s_r0_left, 2048, 1, 0, 2, 0, 0, 0, 0, 1, 0x70, 0x80, 0xB0, 0);

    esp_h264_dec_cfg_sw_t dec_cfg = { .pic_type = ESP_H264_RAW_FMT_I420 };
    esp_h264_dec_handle_t dec = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

    esp_h264_dec_out_frame_t pic = { 0 };
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, sps, sps_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, pps, pps_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s_row1, s_row1_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s_r0_right, s_r0r_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s_r0_left, s_r0l_len, &pic));
    TEST_ASSERT_NOT_NULL(pic.outbuf);
    TEST_ASSERT_EQUAL_UINT32(64 * 32 * 3 / 2, pic.out_size);

    for (uint32_t c = 0; c < 4; c++) {
        sw_assert_mb_exact(pic.outbuf, 4, 2, 1, c, 0x30, 0x70, 0x90);
    }
    sw_assert_mb_exact(pic.outbuf, 4, 2, 0, 0, 0x70, 0x80, 0xB0);
    sw_assert_mb_exact(pic.outbuf, 4, 2, 0, 1, 0x70, 0x80, 0xB0);
    sw_assert_mb_exact(pic.outbuf, 4, 2, 0, 2, 0x50, 0x60, 0xA0);
    sw_assert_mb_exact(pic.outbuf, 4, 2, 0, 3, 0x50, 0x60, 0xA0);

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
    free(sps);
    free(pps);
    free(s_row1);
    free(s_r0_right);
    free(s_r0_left);
}

static size_t sw_build_bad_intra_slice(uint8_t *out, size_t cap, uint32_t first_mb,
                                       uint32_t redundant_cnt)
{
    uint8_t rbsp[256];
    sw_bit_writer_t bw;
    sw_bw_init(&bw, rbsp, sizeof(rbsp));
    sw_bw_put_ue(&bw, first_mb);
    sw_bw_put_ue(&bw, 2); /* I_SLICE */
    sw_bw_put_ue(&bw, 0); /* pps_id */
    sw_bw_put_bits(&bw, 0, 4); /* frame_num */
    sw_bw_put_ue(&bw, 0); /* idr_pic_id */
    sw_bw_put_bits(&bw, 0, 4); /* poc_lsb */
    sw_bw_put_ue(&bw, redundant_cnt);
    sw_bw_put_bit(&bw, 0); /* no_output_of_prior_pics_flag */
    sw_bw_put_bit(&bw, 0); /* long_term_reference_flag */
    sw_bw_put_se(&bw, 0); /* slice_qp_delta */
    sw_bw_put_ue(&bw, 1); /* disable_deblocking_filter_idc = 1 */
    /* I_16x16_0_0_0 (vertical prediction on row 0 without top neighbour) fails
     * in h264bsdIntraPrediction() after pMb->decoded has been incremented. */
    sw_bw_put_ue(&bw, 1);
    sw_bw_put_ue(&bw, 0); /* intra_chroma_pred_mode = DC */
    sw_bw_put_se(&bw, 0); /* mb_qp_delta = 0 */
    sw_bw_put_bit(&bw, 1); /* Intra16x16DCLevel totalCoeff = 0 */
    size_t len = sw_bw_finish_rbsp(&bw);
    return sw_emit_annexb_nal(out, cap, (3u << 5) | 5u, rbsp, len);
}

static size_t sw_build_ipcm_slice_extra_tail(uint8_t *out, size_t cap, uint32_t first_mb,
        uint32_t mb_count, uint32_t redundant_cnt,
        uint8_t y, uint8_t cb, uint8_t cr)
{
    uint8_t *rbsp = malloc(mb_count * 400 + 128);
    TEST_ASSERT_NOT_NULL(rbsp);
    sw_bit_writer_t bw;
    sw_bw_init(&bw, rbsp, mb_count * 400 + 128);
    sw_bw_put_ue(&bw, first_mb);
    sw_bw_put_ue(&bw, 2); /* I_SLICE */
    sw_bw_put_ue(&bw, 0); /* pps_id */
    sw_bw_put_bits(&bw, 0, 4); /* frame_num */
    sw_bw_put_ue(&bw, 0); /* idr_pic_id */
    sw_bw_put_bits(&bw, 0, 4); /* poc_lsb */
    sw_bw_put_ue(&bw, redundant_cnt);
    sw_bw_put_bit(&bw, 0); /* no_output_of_prior_pics_flag */
    sw_bw_put_bit(&bw, 0); /* long_term_reference_flag */
    sw_bw_put_se(&bw, 0); /* slice_qp_delta */
    sw_bw_put_ue(&bw, 1); /* disable_deblocking_filter_idc = 1 */
    for (uint32_t i = 0; i < mb_count; i++) {
        sw_bw_put_ue(&bw, 25); /* I_PCM in I-slice */
        sw_bw_align_zero(&bw);
        for (int p = 0; p < 256; p++) {
            sw_bw_put_bits(&bw, y, 8);
        }
        for (int p = 0; p < 64; p++) {
            sw_bw_put_bits(&bw, cb, 8);
        }
        for (int p = 0; p < 64; p++) {
            sw_bw_put_bits(&bw, cr, 8);
        }
    }
    sw_bw_put_bits(&bw, 0xAA, 8); /* trailing RBSP bits after last MB */
    size_t len = sw_bw_finish_rbsp(&bw);
    size_t nal_len = sw_emit_annexb_nal(out, cap, (3u << 5) | 5u, rbsp, len);
    free(rbsp);
    return nal_len;
}

/* When intra prediction fails after incrementing pMb->decoded, the current MB
 * must roll back so a subsequent primary or redundant slice decodes cleanly. */
TEST_CASE("sw_dec_failed_intra_mb_rollback_test", "[esp_h264][sw_dual_task]")
{
    uint8_t *sps = malloc(128);
    uint8_t *pps = malloc(128);
    uint8_t *bad = malloc(256);
    uint8_t *good = malloc(2048);
    TEST_ASSERT_TRUE(sps && pps && bad && good);

    uint32_t sps_len = (uint32_t)sw_build_sps(sps, 128, 2, 1, 1);
    uint32_t pps_len = (uint32_t)sw_build_pps(pps, 128, 1);
    uint32_t bad_len = (uint32_t)sw_build_bad_intra_slice(bad, 256, 0, 0);

    for (uint32_t redundant = 0; redundant <= 1; redundant++) {
        uint32_t good_len = (uint32_t)sw_build_ipcm_slice(good, 2048, 1, 0, 2, 0, 0, 1,
                            redundant, 1, 0x31, 0x42, 0x53, 0);
        esp_h264_dec_cfg_sw_t dec_cfg = { .pic_type = ESP_H264_RAW_FMT_I420 };
        esp_h264_dec_handle_t dec = NULL;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

        esp_h264_dec_out_frame_t pic = { 0 };
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, sps, sps_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, pps, pps_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, sw_dec_feed_nal(dec, bad, bad_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, good, good_len, &pic));
        TEST_ASSERT_NOT_NULL(pic.outbuf);
        TEST_ASSERT_EQUAL_UINT32(32 * 16 * 3 / 2, pic.out_size);
        sw_assert_mb_exact(pic.outbuf, 2, 1, 0, 0, 0x31, 0x42, 0x53);
        sw_assert_mb_exact(pic.outbuf, 2, 1, 0, 1, 0x31, 0x42, 0x53);

        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
    }

    free(sps);
    free(pps);
    free(bad);
    free(good);
}

/* When a slice aborts on unexpected extra macroblocks at the last MB before
 * currCol advances, currMb[currCol] must roll back so a subsequent primary or
 * redundant slice can decode that MB cleanly. */
TEST_CASE("sw_dec_unexpected_extra_mb_rollback_test", "[esp_h264][sw_dual_task]")
{
    uint8_t *sps = malloc(128);
    uint8_t *pps = malloc(128);
    uint8_t *bad = malloc(2048);
    uint8_t *s0 = malloc(2048);
    uint8_t *s1 = malloc(2048);
    TEST_ASSERT_TRUE(sps && pps && bad && s0 && s1);

    uint32_t sps_len = (uint32_t)sw_build_sps(sps, 128, 2, 1, 1);
    uint32_t pps_len = (uint32_t)sw_build_pps(pps, 128, 1);
    uint32_t bad_len = (uint32_t)sw_build_ipcm_slice_extra_tail(bad, 2048, 1, 1, 0, 0x99, 0x88, 0x77);
    uint32_t s0_len = (uint32_t)sw_build_ipcm_slice(s0, 2048, 1, 0, 1, 0, 0, 1, 0, 1, 0x11, 0x22, 0x33, 0);

    for (uint32_t redundant = 0; redundant <= 1; redundant++) {
        uint32_t s1_len = (uint32_t)sw_build_ipcm_slice(s1, 2048, 1, 1, 1, 0, 0, 1,
                          redundant, 1, 0x44, 0x55, 0x66, 0);
        esp_h264_dec_cfg_sw_t dec_cfg = { .pic_type = ESP_H264_RAW_FMT_I420 };
        esp_h264_dec_handle_t dec = NULL;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

        esp_h264_dec_out_frame_t pic = { 0 };
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, sps, sps_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, pps, pps_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, sw_dec_feed_nal(dec, bad, bad_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s0, s0_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s1, s1_len, &pic));
        TEST_ASSERT_NOT_NULL(pic.outbuf);
        TEST_ASSERT_EQUAL_UINT32(32 * 16 * 3 / 2, pic.out_size);
        sw_assert_mb_exact(pic.outbuf, 2, 1, 0, 0, 0x11, 0x22, 0x33);
        sw_assert_mb_exact(pic.outbuf, 2, 1, 0, 1, 0x44, 0x55, 0x66);

        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
    }

    free(sps);
    free(pps);
    free(bad);
    free(s0);
    free(s1);
}

static void sw_poison_small_heap(void)
{
    void *int_blocks[24] = { 0 };
    void *def_blocks[24] = { 0 };
    for (int i = 0; i < 24; i++) {
        size_t sz = (size_t)(4 + i * 8);
        int_blocks[i] = heap_caps_malloc(sz, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (int_blocks[i] != NULL) {
            memset(int_blocks[i], 0xFF, sz);
        }
        def_blocks[i] = malloc(sz);
        if (def_blocks[i] != NULL) {
            memset(def_blocks[i], 0xFF, sz);
        }
    }
    for (int i = 0; i < 24; i++) {
        heap_caps_free(int_blocks[i]);
        free(def_blocks[i]);
    }
}

/* Exercise 16-pixel-wide pictures, cross-row multi-slice mid-row picture
 * finish, and failed-slice recovery with deblocking enabled via the public
 * esp_h264 SW decoder API (covers dual-task filterThread when
 * CONFIG_ESP_H264_DUAL_TASK is enabled). */
TEST_CASE("sw_dec_16px_wide_and_deblock_multislice_test", "[esp_h264][sw_dual_task]")
{
    uint8_t *sps = malloc(128);
    uint8_t *pps = malloc(128);
    uint8_t *s0 = malloc(3072);
    uint8_t *s1 = malloc(3072);
    uint8_t *s2 = malloc(3072);
    TEST_ASSERT_TRUE(sps && pps && s0 && s1 && s2);

    esp_h264_dec_cfg_sw_t dec_cfg = { .pic_type = ESP_H264_RAW_FMT_I420 };

    /* Sub-case 1: 16x32 (1 MB wide) 2-slice IDR with deblocking enabled */
    {
        uint32_t sps_len = (uint32_t)sw_build_sps(sps, 128, 1, 2, 1);
        uint32_t pps_len = (uint32_t)sw_build_pps(pps, 128, 0);
        uint32_t s0_len = (uint32_t)sw_build_ipcm_slice(s0, 3072, 1, 0, 1, 0, 0, 0, 0, 0, 0x24, 0x50, 0x90, 0);
        uint32_t s1_len = (uint32_t)sw_build_ipcm_slice(s1, 3072, 1, 1, 1, 0, 0, 0, 0, 0, 0x48, 0x60, 0xA0, 0);

        esp_h264_dec_handle_t dec = NULL;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

        esp_h264_dec_out_frame_t pic = { 0 };
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, sps, sps_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, pps, pps_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s0, s0_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s1, s1_len, &pic));
        TEST_ASSERT_NOT_NULL(pic.outbuf);
        TEST_ASSERT_EQUAL_UINT32(16 * 32 * 3 / 2, pic.out_size);
        sw_assert_mb_exact(pic.outbuf, 1, 2, 0, 0, 0x24, 0x50, 0x90);
        sw_assert_mb_exact(pic.outbuf, 1, 2, 1, 0, 0x48, 0x60, 0xA0);

        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
    }

    /* Sub-case 2: 64x32 cross-row jump & mid-row finish with deblocking enabled */
    {
        uint32_t sps_len = (uint32_t)sw_build_sps(sps, 128, 4, 2, 1);
        uint32_t pps_len = (uint32_t)sw_build_pps(pps, 128, 0);
        uint32_t r1_len = (uint32_t)sw_build_ipcm_slice(s0, 3072, 1, 4, 4, 0, 0, 0, 0, 0, 0x30, 0x70, 0x90, 0);
        uint32_t r0r_len = (uint32_t)sw_build_ipcm_slice(s1, 3072, 1, 2, 2, 0, 0, 0, 0, 0, 0x50, 0x60, 0xA0, 0);
        uint32_t r0l_len = (uint32_t)sw_build_ipcm_slice(s2, 3072, 1, 0, 2, 0, 0, 0, 0, 0, 0x70, 0x80, 0xB0, 0);

        esp_h264_dec_handle_t dec = NULL;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

        esp_h264_dec_out_frame_t pic = { 0 };
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, sps, sps_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, pps, pps_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s0, r1_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s1, r0r_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s2, r0l_len, &pic));
        TEST_ASSERT_NOT_NULL(pic.outbuf);
        TEST_ASSERT_EQUAL_UINT32(64 * 32 * 3 / 2, pic.out_size);
        for (uint32_t c = 0; c < 4; c++) {
            sw_assert_mb_exact(pic.outbuf, 4, 2, 1, c, 0x30, 0x70, 0x90);
        }
        sw_assert_mb_exact(pic.outbuf, 4, 2, 0, 0, 0x70, 0x80, 0xB0);
        sw_assert_mb_exact(pic.outbuf, 4, 2, 0, 1, 0x70, 0x80, 0xB0);
        sw_assert_mb_exact(pic.outbuf, 4, 2, 0, 2, 0x50, 0x60, 0xA0);
        sw_assert_mb_exact(pic.outbuf, 4, 2, 0, 3, 0x50, 0x60, 0xA0);

        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
    }

    /* Sub-case 3: Failed multi-row redundant slice rollback + recovery with deblocking enabled */
    {
        uint32_t sps_len = (uint32_t)sw_build_sps(sps, 128, 2, 2, 1);
        uint32_t pps_len = (uint32_t)sw_build_pps(pps, 128, 1);
        uint32_t a0_len = (uint32_t)sw_build_ipcm_slice(s0, 3072, 1, 0, 1, 0, 0, 1, 0, 0, 0x20, 0x30, 0x40, 0);
        uint32_t bad_len = (uint32_t)sw_build_ipcm_slice(s1, 3072, 1, 0, 2, 0, 0, 1, 1, 0, 0x99, 0x88, 0x77, 1);
        uint32_t a1_len = (uint32_t)sw_build_ipcm_slice(s2, 3072, 1, 1, 3, 0, 0, 1, 0, 0, 0x55, 0x66, 0x77, 0);

        esp_h264_dec_handle_t dec = NULL;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

        esp_h264_dec_out_frame_t pic = { 0 };
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, sps, sps_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, pps, pps_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s0, a0_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, sw_dec_feed_nal(dec, s1, bad_len, &pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s2, a1_len, &pic));
        TEST_ASSERT_NOT_NULL(pic.outbuf);
        TEST_ASSERT_EQUAL_UINT32(32 * 32 * 3 / 2, pic.out_size);
        sw_assert_mb_exact(pic.outbuf, 2, 2, 0, 0, 0x20, 0x30, 0x40);
        sw_assert_mb_exact(pic.outbuf, 2, 2, 0, 1, 0x55, 0x66, 0x77);
        sw_assert_mb_exact(pic.outbuf, 2, 2, 1, 0, 0x55, 0x66, 0x77);
        sw_assert_mb_exact(pic.outbuf, 2, 2, 1, 1, 0x55, 0x66, 0x77);

        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
    }

    free(sps);
    free(pps);
    free(s0);
    free(s1);
    free(s2);
}

/* Verify frame_num gap handling (NON_EXISTING insertion) and consecutive IDR
 * DPB flushes through the public esp_h264 SW decoder API. */
TEST_CASE("sw_dec_frame_num_gap_and_idr_flush_test", "[esp_h264]")
{
    uint8_t *sps = malloc(128);
    uint8_t *pps = malloc(128);
    uint8_t *f0 = malloc(1024);
    uint8_t *f1 = malloc(1024);
    uint8_t *g4 = malloc(1024);
    uint8_t *f3 = malloc(1024);
    uint8_t *f4 = malloc(1024);
    TEST_ASSERT_TRUE(sps && pps && f0 && f1 && g4 && f3 && f4);

    uint32_t sps_len = (uint32_t)sw_build_sps(sps, 128, 1, 1, 2);
    uint32_t pps_len = (uint32_t)sw_build_pps(pps, 128, 0);
    uint32_t f0_len = (uint32_t)sw_build_ipcm_slice_ex(f0, 1024, 1, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0x20, 0x30, 0x40, 0);
    uint32_t f1_len = (uint32_t)sw_build_ipcm_slice_ex(f1, 1024, 0, 0, 0, 0, 1, 1, 2, 0, 0, 1, 0x40, 0x50, 0x60, 0);
    uint32_t g4_len = (uint32_t)sw_build_ipcm_slice_ex(g4, 1024, 0, 0, 0, 0, 1, 4, 6, 0, 0, 1, 0x56, 0x67, 0x78, 0);
    uint32_t f3_len = (uint32_t)sw_build_ipcm_slice_ex(f3, 1024, 1, 0, 1, 0, 1, 0, 0, 0, 0, 1, 0x60, 0x70, 0x80, 0);
    uint32_t f4_len = (uint32_t)sw_build_ipcm_slice_ex(f4, 1024, 1, 0, 2, 0, 1, 0, 0, 0, 0, 1, 0x80, 0x90, 0xA0, 0);

    esp_h264_dec_cfg_sw_t dec_cfg = { .pic_type = ESP_H264_RAW_FMT_I420 };
    esp_h264_dec_handle_t dec = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

    esp_h264_dec_out_frame_t pic = { 0 };
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, sps, sps_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, pps, pps_len, &pic));

    struct {
        uint8_t *nal;
        uint32_t len;
        uint8_t y;
        uint8_t cb;
        uint8_t cr;
    } seq[] = {
        { f0, f0_len, 0x20, 0x30, 0x40 },
        { f1, f1_len, 0x40, 0x50, 0x60 },
        { g4, g4_len, 0x56, 0x67, 0x78 },
        { f3, f3_len, 0x60, 0x70, 0x80 },
        { f4, f4_len, 0x80, 0x90, 0xA0 },
    };

    for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
        memset(&pic, 0, sizeof(pic));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, seq[i].nal, seq[i].len, &pic));
        TEST_ASSERT_NOT_NULL(pic.outbuf);
        TEST_ASSERT_EQUAL_UINT32(16 * 16 * 3 / 2, pic.out_size);
        sw_assert_mb_exact(pic.outbuf, 1, 1, 0, 0, seq[i].y, seq[i].cb, seq[i].cr);
    }

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
    free(sps);
    free(pps);
    free(f0);
    free(f1);
    free(g4);
    free(f3);
    free(f4);
}

/* Poison internal/default heap blocks with 0xFF before initial SPS activation
 * and before an SPS resolution resize so unzeroed ESP_PLATFORM mbDecoded
 * allocations are verified to be explicitly zero-initialized. */
TEST_CASE("sw_dec_dirty_heap_mb_decoded_init_test", "[esp_h264]")
{
    uint8_t *sps = malloc(128);
    uint8_t *pps = malloc(128);
    uint8_t *s0 = malloc(3072);
    uint8_t *s1 = malloc(3072);
    uint8_t *s2 = malloc(3072);
    TEST_ASSERT_TRUE(sps && pps && s0 && s1 && s2);

    uint32_t sps0_len = (uint32_t)sw_build_sps_id(sps, 128, 0, 2, 2, 1);
    uint32_t pps0_len = (uint32_t)sw_build_pps_id(pps, 128, 0, 0, 1);
    uint32_t a0_len = (uint32_t)sw_build_ipcm_slice_ex(s0, 3072, 1, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0x20, 0x30, 0x40, 0);
    uint32_t bad_len = (uint32_t)sw_build_ipcm_slice_ex(s1, 3072, 1, 0, 0, 0, 2, 0, 0, 1, 1, 0, 0x99, 0x88, 0x77, 1);
    uint32_t a1_len = (uint32_t)sw_build_ipcm_slice_ex(s2, 3072, 1, 0, 0, 1, 3, 0, 0, 1, 0, 0, 0x55, 0x66, 0x77, 0);

    sw_poison_small_heap();

    esp_h264_dec_cfg_sw_t dec_cfg = { .pic_type = ESP_H264_RAW_FMT_I420 };
    esp_h264_dec_handle_t dec = NULL;
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

    esp_h264_dec_out_frame_t pic = { 0 };
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, sps, sps0_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, pps, pps0_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s0, a0_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_FAIL, sw_dec_feed_nal(dec, s1, bad_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s2, a1_len, &pic));
    TEST_ASSERT_NOT_NULL(pic.outbuf);
    TEST_ASSERT_EQUAL_UINT32(32 * 32 * 3 / 2, pic.out_size);
    sw_assert_mb_exact(pic.outbuf, 2, 2, 0, 0, 0x20, 0x30, 0x40);
    sw_assert_mb_exact(pic.outbuf, 2, 2, 0, 1, 0x55, 0x66, 0x77);
    sw_assert_mb_exact(pic.outbuf, 2, 2, 1, 0, 0x55, 0x66, 0x77);
    sw_assert_mb_exact(pic.outbuf, 2, 2, 1, 1, 0x55, 0x66, 0x77);

    /* Poison again before SPS resize (32x32 -> 64x32) on the same decoder */
    sw_poison_small_heap();

    uint32_t sps1_len = (uint32_t)sw_build_sps_id(sps, 128, 1, 4, 2, 1);
    uint32_t pps1_len = (uint32_t)sw_build_pps_id(pps, 128, 1, 1, 0);
    uint32_t b0_len = (uint32_t)sw_build_ipcm_slice_ex(s0, 3072, 1, 1, 1, 4, 4, 0, 0, 0, 0, 0, 0x33, 0x44, 0x55, 0);
    uint32_t b1_len = (uint32_t)sw_build_ipcm_slice_ex(s1, 3072, 1, 1, 1, 0, 4, 0, 0, 0, 0, 0, 0x66, 0x77, 0x88, 0);

    memset(&pic, 0, sizeof(pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, sps, sps1_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, pps, pps1_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s0, b0_len, &pic));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, s1, b1_len, &pic));
    TEST_ASSERT_NOT_NULL(pic.outbuf);
    TEST_ASSERT_EQUAL_UINT32(64 * 32 * 3 / 2, pic.out_size);
    for (uint32_t c = 0; c < 4; c++) {
        sw_assert_mb_exact(pic.outbuf, 4, 2, 0, c, 0x66, 0x77, 0x88);
        sw_assert_mb_exact(pic.outbuf, 4, 2, 1, c, 0x33, 0x44, 0x55);
    }

    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
    TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
    free(sps);
    free(pps);
    free(s0);
    free(s1);
    free(s2);
}

static void sw_fill_moving_i420(uint8_t *yuv, uint16_t width, uint16_t height, int shift)
{
    uint32_t y_size = (uint32_t)width * height;
    for (uint16_t r = 0; r < height; r++) {
        for (uint16_t c = 0; c < width; c++) {
            uint16_t xr = (uint16_t)(r + shift);
            uint16_t xc = (uint16_t)(c + shift * 2);
            uint8_t checker = (((xr >> 3) ^ (xc >> 3)) & 1u) ? 0x20 : 0x00;
            yuv[(uint32_t)r * width + c] = (uint8_t)(0x30 + ((xr * 3 + xc * 2) & 0x5F) + checker);
        }
    }
    memset(yuv + y_size, 0x78, y_size >> 2);
    memset(yuv + y_size + (y_size >> 2), 0x88, y_size >> 2);
}

/* Exercise unaligned caller buffers and sub-pixel motion estimation/compensation
 * paths in OpenH264 (especially ESP32-S3 SIMD guards) and verify roundtrip
 * decode quality with tinyh264. */
TEST_CASE("sw_enc_unaligned_motion_roundtrip_test", "[esp_h264]")
{
    const uint16_t sizes[][2] = { { 64, 48 }, { 48, 32 } };
    const int frames = 6;
    const uint8_t guard = 0x5A;

    for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        const uint16_t width = sizes[si][0];
        const uint16_t height = sizes[si][1];
        const uint32_t y_size = (uint32_t)width * height;
        const uint32_t frame_len = y_size + (y_size >> 1);
        const uint32_t out_buf_len = frame_len * 2;

        esp_h264_enc_cfg_sw_t enc_cfg = { 0 };
        enc_cfg.gop = 4;
        enc_cfg.fps = 30;
        enc_cfg.res.width = width;
        enc_cfg.res.height = height;
        enc_cfg.rc.bitrate = width * height * enc_cfg.fps / 4;
        enc_cfg.rc.qp_min = 20;
        enc_cfg.rc.qp_max = 28;
        enc_cfg.pic_type = ESP_H264_RAW_FMT_I420;

        esp_h264_enc_handle_t enc = NULL;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_sw_new(&enc_cfg, &enc));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_open(enc));

        /* Deliberately offset caller input (+1) and output (+3) from 16-byte alignment. */
        uint32_t in_alloc = 0;
        uint8_t *yuv_base = esp_h264_aligned_calloc(16, 1, frame_len + 16, &in_alloc, ESP_H264_MEM_SPIRAM);
        TEST_ASSERT_NOT_NULL(yuv_base);
        uint8_t *yuv = yuv_base + 1;

        uint32_t out_alloc = 0;
        uint8_t *bs_base = esp_h264_aligned_calloc(16, 1, out_buf_len + 16, &out_alloc, ESP_H264_MEM_SPIRAM);
        TEST_ASSERT_NOT_NULL(bs_base);
        uint8_t *bitstream = bs_base + 3;

        esp_h264_dec_cfg_sw_t dec_cfg = { .pic_type = ESP_H264_RAW_FMT_I420 };
        esp_h264_dec_handle_t dec = NULL;
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_sw_new(&dec_cfg, &dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_open(dec));

        int decoded = 0;
        for (int i = 0; i < frames; i++) {
            sw_fill_moving_i420(yuv, width, height, i);
            memset(bs_base, guard, out_alloc);

            esp_h264_enc_in_frame_t in_frame = { 0 };
            in_frame.raw_data.buffer = yuv;
            in_frame.raw_data.len = frame_len;
            in_frame.pts = (uint32_t)i * 33;

            esp_h264_enc_out_frame_t out_frame = { 0 };
            out_frame.raw_data.buffer = bitstream;
            out_frame.raw_data.len = out_buf_len;

            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_process(enc, &in_frame, &out_frame));
            TEST_ASSERT_GREATER_THAN(0, out_frame.length);
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(out_buf_len, out_frame.length);
            TEST_ASSERT_EQUAL_HEX8(guard, bs_base[0]);
            TEST_ASSERT_EQUAL_HEX8(guard, bs_base[2]);
            TEST_ASSERT_EQUAL_HEX8(guard, bitstream[out_buf_len]);

            esp_h264_dec_out_frame_t dec_pic = { 0 };
            TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, sw_dec_feed_nal(dec, bitstream, out_frame.length, &dec_pic));
            TEST_ASSERT_NOT_NULL(dec_pic.outbuf);
            TEST_ASSERT_EQUAL_UINT32(frame_len, dec_pic.out_size);

            uint32_t abs_sum = 0;
            for (uint32_t p = 0; p < y_size; p++) {
                int diff = (int)dec_pic.outbuf[p] - (int)yuv[p];
                abs_sum += (uint32_t)(diff < 0 ? -diff : diff);
            }
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(12, abs_sum / y_size);
            decoded++;
        }
        TEST_ASSERT_EQUAL(frames, decoded);

        esp_h264_free(yuv_base);
        esp_h264_free(bs_base);
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_close(enc));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_enc_del(enc));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_close(dec));
        TEST_ASSERT_EQUAL(ESP_H264_ERR_OK, esp_h264_dec_del(dec));
    }
}
