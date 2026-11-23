/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "esp_h264_efuse.h"
#include "h264_sleep_retention.h"
#include "esp_h264_alloc.h"
#include "esp_h264_enc_single_hw.h"
#include "esp_h264_enc_hw_param.h"
#include "esp_h264_gray_patch.h"
#include "esp_h264_intr_alloc.h"

static const char *TAG = "H264_ENC.HW";

typedef struct esp_h264_hw_handle {
    esp_h264_enc_t              base;
    esp_h264_enc_param_hw_t    *param_hd;
    uint8_t                    *db_tmp;
    h264_hal_context_t          h264_hal;
    h264_dma_hal_context_t      dma2d_hal;
    h264_dma_desc_t            *dsc_yuv;
    h264_dma_desc_t            *dsc_dbtmp[2];
    h264_dma_desc_t            *dsc_bs;
    uint8_t                     frame_num;
    uint8_t                     gop;
    esp_h264_mutex_t            frame_done;
    esp_h264_intr_hd_t          intr_hd;
#if HAL_CONFIG(CHIP_SUPPORT_MIN_REV) >= 300
    bool                        bs_bit_overflow;
#endif
} esp_h264_hw_handle_t;

static void h264_gop_isr(void *arg)
{
    esp_h264_hw_handle_t *hw_hd = (esp_h264_hw_handle_t *)arg;
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    uint32_t status = 0;
    while (1) {
        status = h264_hal_get_intr_status(&hw_hd->h264_hal);
        if (!status) {
            break;
        } else if (status & H264_INTR_DB_TMP_READY) {
            h264_hal_clear_intr_status(&hw_hd->h264_hal, H264_INTR_DB_TMP_READY);
        } else if (status & H264_INTR_REC_READY && (!hw_hd->frame_num)) {
            h264_hal_clear_intr_status(&hw_hd->h264_hal, H264_INTR_REC_READY);
            h264_dma_hal_start_tx_db12_4_dma(&hw_hd->dma2d_hal);
            h264_hal_dma_move_start(&hw_hd->h264_hal);
        } else if (status & H264_INTR_REC_READY) {
            h264_hal_clear_intr_status(&hw_hd->h264_hal, H264_INTR_REC_READY);
        } else if (status & H264_INTR_2MB_LINE_DONE && (!hw_hd->frame_num)) {
            h264_hal_clear_intr_status(&hw_hd->h264_hal, H264_INTR_2MB_LINE_DONE);
            h264_dma_hal_start_ref_dma(&hw_hd->dma2d_hal);
        } else if (status & H264_INTR_2MB_LINE_DONE) {
            h264_hal_clear_intr_status(&hw_hd->h264_hal, H264_INTR_2MB_LINE_DONE);
        } else if (status & H264_INTR_FRAME_DONE) {
            h264_hal_clear_intr_status(&hw_hd->h264_hal, H264_INTR_FRAME_DONE);
            esp_h264_mutex_unlock_from_isr(hw_hd->frame_done, &xHigherPriorityTaskWoken);
#if HAL_CONFIG(CHIP_SUPPORT_MIN_REV) >= 300
        } else if (status & H264_INTR_BS_BIT_OVERFLOW) {
            h264_hal_clear_intr_status(&hw_hd->h264_hal, H264_INTR_BS_BIT_OVERFLOW);
            hw_hd->bs_bit_overflow = true;
            esp_h264_mutex_unlock_from_isr(hw_hd->frame_done, &xHigherPriorityTaskWoken);
#endif
        }
    }
    if (xHigherPriorityTaskWoken) {
        esp_h264_port_yield_from_isr();
    }
}

static inline void h264_start_gop_mode_enc(bool is_iframe, h264_hal_context_t *h264_hal, h264_dma_hal_context_t *dma2d_hal)
{
    h264_dma_hal_clear_intr(dma2d_hal);
    h264_hal_clear_intr_status(h264_hal, ~0);
    h264_dma_hal_reset_counter_dbtmp(dma2d_hal);
    if (is_iframe) {
        h264_dma_hal_reset_counter_db(dma2d_hal);
        h264_dma_hal_reset_counter_ref(dma2d_hal);
        h264_dma_hal_start_yuv_dma(dma2d_hal);
        h264_dma_hal_start_rx_db12_4_dma(dma2d_hal);
        h264_dma_hal_start_rx_bs_dma(dma2d_hal);
        h264_dma_hal_start_tx_dbtmp_dma(dma2d_hal);
        h264_dma_hal_start_rx_dbtmp_dma(dma2d_hal);
        h264_hal_reset(h264_hal);
    } else {
        h264_dma_hal_start_yuv_dma(dma2d_hal);
        h264_dma_hal_start_rx_bs_dma(dma2d_hal);
        h264_dma_hal_start_rx_db12_4_dma(dma2d_hal);
        h264_dma_hal_start_tx_dbtmp_dma(dma2d_hal);
        h264_dma_hal_start_rx_dbtmp_dma(dma2d_hal);
        h264_dma_hal_start_rx_mvm_dma(dma2d_hal);
    }
    h264_hal_set_start(h264_hal);
}

static esp_h264_err_t h264_hw_enc_gop_mode_process(esp_h264_hw_handle_t *hw_hd, uint8_t *in_frame, uint8_t *out_frame, uint32_t out_frame_size, uint32_t *out_len)
{
    esp_h264_rc_hd_t rc_hd = NULL;
    int8_t qp_delta = 0;
    uint8_t qp = 0;
    esp_h264_enc_param_hw_handle_t param_hd = hw_hd->param_hd;
    /** Get rate control(RC) handle */
    esp_h264_enc_hw_get_rc_hd(param_hd, &rc_hd);
    if (rc_hd) {
        /** RC enable. */
        uint32_t rate = 0;
        uint32_t pred_mad = 0;
        uint8_t qp_init = 0;
        /** RC start. Get the rate and predicted MAD, QP. They are from software calculation.*/
        esp_h264_rc_start(rc_hd, !hw_hd->frame_num, &rate, &pred_mad, &qp);
        esp_h264_enc_hw_get_qp_init(param_hd, &qp_init);
        /** Set the rate and predicted MAD, QP to hardware encoding*/
        esp_h264_enc_hw_set_qp(param_hd, qp);
        esp_h264_enc_hw_set_rc_rate_pred(param_hd, rate, pred_mad);
        /** Slice header will record the delta QP */
        qp_delta = qp - qp_init;
    }
    uint32_t *slice_start_code = (uint32_t *)out_frame;
    uint32_t slice_nal_len = 0;
    if (hw_hd->frame_num == 0) {
        /** To ensure that each IDR-frame can be decoded, it is added SPS and PPS before each IDR-frame. */
        uint16_t nal_bit_len;
        esp_h264_err_t nal_ret = esp_h264_enc_hw_get_nal(param_hd, (uint8_t *)slice_start_code, out_frame_size, &nal_bit_len);
        if (nal_ret != ESP_H264_ERR_OK) {
            ESP_H264_LOGE(TAG, "Out buffer too small for SPS/PPS");
            *out_len = 0;
            return nal_ret;
        }
        slice_start_code = (uint32_t *)((uint32_t)out_frame + (nal_bit_len >> 3));
        slice_nal_len += nal_bit_len;
    }
    /** Set the pbyte of DMA2D*/
#if HAL_CONFIG(CHIP_SUPPORT_MIN_REV) >= 300
    esp_h264_enc_hw_set_pbyte(param_hd, &hw_hd->dma2d_hal);
#endif

    /** Configure slice header */
    uint32_t hdr_bytes = slice_nal_len >> 3;
    if (hdr_bytes >= out_frame_size) {
        ESP_H264_LOGE(TAG, "Out buffer too small for slice header");
        *out_len = 0;
        return ESP_H264_ERR_MEM;
    }
    int slice_bits = esp_h264_enc_hw_set_slice((uint8_t *)slice_start_code, out_frame_size - hdr_bytes, !hw_hd->frame_num, hw_hd->frame_num, qp_delta, true);
    if (slice_bits < 0) {
        ESP_H264_LOGE(TAG, "Out buffer too small for slice header");
        *out_len = 0;
        return ESP_H264_ERR_MEM;
    }
    slice_nal_len += slice_bits;
    /** The descriptor's buffer must aligned 8 byte. */
    uint8_t *bs = esp_h264_enc_hw_slice_header_align8(out_frame, slice_nal_len, &hw_hd->h264_hal);
    int out_frame_len = (bs - out_frame);
    /* Header is CPU-written; DMA2D then fills from `bs`, which usually shares a
     * cache line with the header tail. Write back and drop that line so the later
     * start-code store cannot C2M a stale first-MB over the DMA bitstream. */
    esp_h264_cache_check_and_writeback_invalidate(out_frame, ALIGN_UP(slice_nal_len, 8) >> 3);
    /** Configure descriptor to prevent the input frame buffer and output frame buffer, MVM buffer changing */
    esp_h264_enc_hw_cfg_dma_yuv_bs(param_hd, &hw_hd->dma2d_hal, hw_hd->dsc_yuv, in_frame, hw_hd->dsc_bs, bs, out_frame_size - out_frame_len);
    esp_h264_err_t ret = esp_h264_enc_hw_cfg_dma_mvm(param_hd, &hw_hd->dma2d_hal);
    if (ret != ESP_H264_ERR_OK) {
        ESP_H264_LOGE(TAG, "Please configure MV packet.");
        *out_len = 0;
        return ESP_H264_ERR_FAIL;
    }
    /** Start HW encoding */
    h264_start_gop_mode_enc(!hw_hd->frame_num, &hw_hd->h264_hal, &hw_hd->dma2d_hal);
    if (esp_h264_mutex_lock(hw_hd->frame_done, (TickType_t)H264_TIME_OUT) != pdTRUE) {
        *out_len = 0;
        uint32_t bs_intraw = h264_dma_hal_get_bs_intr(&hw_hd->dma2d_hal);
        uint32_t h264_st = h264_hal_get_intr_status(&hw_hd->h264_hal);
        h264_dma_hal_idle();
        h264_hal_reset(&hw_hd->h264_hal);
        h264_dma_hal_reset_counter_dbtmp(&hw_hd->dma2d_hal);
        h264_dma_hal_reset_counter_db(&hw_hd->dma2d_hal);
        h264_dma_hal_reset_counter_ref(&hw_hd->dma2d_hal);
        if ((bs_intraw & 0x3) == 1) {
            ESP_H264_LOGE(TAG, "The out buffer is too small. \n");
            return ESP_H264_ERR_MEM;
        }
        ESP_H264_LOGE(TAG, "Timeout: h264_intr=0x%" PRIx32 " bs_ch4_intr_raw=0x%" PRIx32, h264_st, bs_intraw);
        return ESP_H264_ERR_TIMEOUT;
    }
    *out_len = h264_hal_get_coded_len(&hw_hd->h264_hal);
    esp_h264_cache_check_and_invalidate(out_frame, out_frame_size);
    /** CAVLA mustn't be continue zeros.
     *  And HW encoding will check output buffer.
     *  Maybe start code will be wrote error data after HW encoding.
     *  So re-write the right start code. */
    *slice_start_code = 0x01000000;
    esp_h264_cache_check_and_writeback((uint8_t *)slice_start_code, 4);
#if HAL_CONFIG(CHIP_SUPPORT_MIN_REV) < 300
    bool bs_overflow = h264_hal_get_bs_bit_overflow(&hw_hd->h264_hal);
#else
    bool bs_overflow = hw_hd->bs_bit_overflow;
    hw_hd->bs_bit_overflow = false;
#endif
    /* Safety net: the HW overflow interrupt/flag is not guaranteed to fire in every case
     * where the coded bitstream exceeds the buffer (observed with margins close to the
     * boundary). Enforce the documented contract - "coded length > out_frame.raw_data.len
     * implies ESP_H264_ERR_OVERFLOW" - in software too, so a caller can never be told
     * ESP_H264_ERR_OK with a length larger than the buffer it supplied. */
    if (*out_len + (uint32_t)out_frame_len > out_frame_size) {
        bs_overflow = true;
    }
    /* Skip RC update on overflow: coded statistics are not trustworthy */
    if (!bs_overflow && rc_hd) {
        /** Get the encoder bits and MAD, the sum of QP from HW. */
        uint32_t enc_bits = 0, mad = 0, qp_sum = 0;
        h264_hal_get_rc_bits_mad_qpsum(&hw_hd->h264_hal, &enc_bits, &mad, &qp_sum);
        if (!hw_hd->frame_num) {
            enc_bits = *out_len << 3;
            uint8_t mb_width = 0;
            uint8_t mb_height = 0;
            esp_h264_enc_hw_get_mbres(param_hd, &mb_width, &mb_height);
            qp_sum = qp * mb_width * mb_height;
        }
        /** Software calculation the RC parameter.*/
        esp_h264_rc_end(rc_hd, enc_bits, qp_sum, mad);
    }
    *out_len += out_frame_len;
    if (bs_overflow) {
        return ESP_H264_ERR_OVERFLOW;
    }
    return ESP_H264_ERR_OK;
}

static esp_h264_err_t enc_process(esp_h264_enc_handle_t enc, esp_h264_enc_in_frame_t *in_frame, esp_h264_enc_out_frame_t *out_frame)
{
    esp_h264_hw_handle_t *hw_hd = __containerof(enc, esp_h264_hw_handle_t, base);
    esp_h264_err_t ret = ESP_H264_ERR_OK;
    if (!esp_h264_buf_dma_reachable(in_frame->raw_data.buffer) ||
            !esp_h264_buf_dma_reachable(out_frame->raw_data.buffer)) {
        return ESP_H264_ERR_ARG;
    }
    /* Keep format selection, input cache writeback, DMA configuration and
     * frame state within the same serialized frame boundary. */
    esp_h264_mutex_t mutex;
    esp_h264_enc_hw_get_mutex(hw_hd->param_hd, &mutex);
    esp_h264_mutex_lock(mutex, ESP_H264_MAX_DELAY);
    out_frame->length = 0;
#if HAL_CONFIG(CHIP_SUPPORT_MIN_REV) >= 300
    ret = esp_h264_enc_hw_prepare_input_format(hw_hd->param_hd, in_frame->raw_data.len);
    if (ret != ESP_H264_ERR_OK) {
        esp_h264_mutex_unlock(mutex);
        return ret;
    }
#endif
    out_frame->dts = in_frame->pts;
    out_frame->pts = in_frame->pts;
    out_frame->frame_type = ESP_H264_FRAME_TYPE_P;
    esp_h264_cache_check_and_writeback(in_frame->raw_data.buffer, in_frame->raw_data.len);
    uint8_t gop = 0;
    esp_h264_enc_get_gop(&hw_hd->param_hd->base, &gop);
    bool force_idr = esp_h264_enc_hw_take_force_idr(hw_hd->param_hd)
                     || h264_sleep_retention_hw_lost();
    /** Intra (I-frame) check */
    if (force_idr || gop != hw_hd->gop || hw_hd->frame_num % hw_hd->gop == 0) {
        /** Currently, the I-frame is instantaneous decoding refresh frame(IDR-frame).
         * In IDR-frame, the GOP can be updating.*/
        out_frame->frame_type = ESP_H264_FRAME_TYPE_IDR;
        h264_hal_set_gop(&hw_hd->h264_hal, gop, true);
        hw_hd->gop = gop;
        hw_hd->frame_num = 0;
    }
    bool patch_grey = esp_h264_enc_hw_get_pic_type(hw_hd->param_hd) == ESP_H264_RAW_FMT_GREY;
    ret = h264_hw_enc_gop_mode_process(hw_hd, in_frame->raw_data.buffer,
                                       out_frame->raw_data.buffer,
                                       out_frame->raw_data.len, &out_frame->length);
    if (ret == ESP_H264_ERR_OK && patch_grey) {
        uint32_t patched_len = 0;
        ret = esp_h264_gray_patch_frame(out_frame->raw_data.buffer, out_frame->length,
                                        out_frame->raw_data.len,
                                        &patched_len);
        if (ret == ESP_H264_ERR_OK) {
            out_frame->length = patched_len;
            esp_h264_cache_check_and_writeback(out_frame->raw_data.buffer, patched_len);
        } else {
            ESP_H264_LOGE(TAG, "GREY chroma patch failed (%d)", (int)ret);
            out_frame->length = 0;
        }
    }
    /** Any non-OK result -- including ESP_H264_ERR_OVERFLOW -- means the caller did not receive
     *  a usable, complete bitstream for this frame. Even when the HW's own reconstruction
     *  completed internally on overflow (only the coded output was truncated), any external
     *  decoder never received this frame and cannot track that reference: continuing to encode
     *  P frames against it would silently desync every downstream decoder. So force the next
     *  frame back to IDR here too, matching how other (fatal) errors are already handled. */
    if (ret != ESP_H264_ERR_OK) {
        hw_hd->frame_num = 0;
    } else {
        hw_hd->frame_num++;
    }
    h264_sleep_retention_arm_canary();
    esp_h264_mutex_unlock(mutex);
    return ret;
}

static esp_h264_err_t enc_close(esp_h264_enc_handle_t enc)
{
    esp_h264_hw_handle_t *hw_hd = __containerof(enc, esp_h264_hw_handle_t, base);
    /** Free the interrupt */
    if (hw_hd->intr_hd) {
        esp_h264_intr_free(hw_hd->intr_hd);
        hw_hd->intr_hd = NULL;
        if (hw_hd->frame_done) {
            esp_h264_mutex_delete(hw_hd->frame_done);
            hw_hd->frame_done = NULL;
        }
    }
    /** Clear all interrupts */
    h264_hal_ena_intr(&hw_hd->h264_hal, 0);
    /** Idle DMA, then reset the encoder core */
    h264_dma_hal_idle();
    h264_hal_reset(&hw_hd->h264_hal);
    /** Close DMA */
    h264_dma_hal_deinit(&hw_hd->dma2d_hal);
    return ESP_H264_ERR_OK;
}

static esp_h264_err_t enc_open(esp_h264_enc_handle_t enc)
{
    esp_h264_hw_handle_t *hw_hd = __containerof(enc, esp_h264_hw_handle_t, base);
    hw_hd->frame_num = 0;
    /** Enable H.264 interrupt */
    if (esp_h264_intr_alloc(0, h264_gop_isr, (void *)hw_hd, &hw_hd->intr_hd) == ESP_OK) {
        hw_hd->frame_done = esp_h264_mutex_create();
        if (hw_hd->frame_done == NULL) {
            enc_close(enc);
            return ESP_H264_ERR_MEM;
        }
        h264_hal_ena_intr(&hw_hd->h264_hal, H264_INTR_DB_TMP_READY | H264_INTR_REC_READY | H264_INTR_2MB_LINE_DONE | H264_INTR_FRAME_DONE
#if HAL_CONFIG(CHIP_SUPPORT_MIN_REV) >= 300
                          | H264_INTR_BS_BIT_OVERFLOW
#endif
                         );
        h264_sleep_retention_arm_canary();
        return ESP_H264_ERR_OK;
    }
    /** Close the encoder */
    enc_close(enc);
    return ESP_H264_ERR_FAIL;
}

static esp_h264_err_t enc_del(esp_h264_enc_handle_t enc)
{
    if (enc) {
        esp_h264_hw_handle_t *hw_hd = __containerof(enc, esp_h264_hw_handle_t, base);
        h264_sleep_retention_free();
        if (hw_hd->db_tmp) {
            esp_h264_free(hw_hd->db_tmp);
        }

        /** Close the encoder */
        enc_close(enc);

        /** Delete the parameter handle */
        esp_h264_enc_hw_del_param(hw_hd->param_hd);
        if (hw_hd->dsc_yuv) {
            esp_h264_free(hw_hd->dsc_yuv);
        }

        if (hw_hd->dsc_dbtmp[0]) {
            esp_h264_free(hw_hd->dsc_dbtmp[0]);
        }
        if (hw_hd->dsc_dbtmp[1]) {
            esp_h264_free(hw_hd->dsc_dbtmp[1]);
        }
        if (hw_hd->dsc_bs) {
            esp_h264_free(hw_hd->dsc_bs);
        }
        /** Free the encoder */
        esp_h264_free(hw_hd);
    }
    return ESP_H264_ERR_OK;
}

esp_h264_err_t esp_h264_enc_hw_new(const esp_h264_enc_cfg_hw_t *cfg, esp_h264_enc_handle_t *out_enc)
{
    /* Parameter check */
    ESP_H264_RET_ON_FALSE(cfg && out_enc, ESP_H264_ERR_ARG, TAG, "Invalid h264 configure and handle parameter");
    bool is_supported = ESP_H264_HW_IS_SUPPORTED_PIC_TYPE(cfg->pic_type);
    ESP_H264_RET_ON_FALSE(is_supported, ESP_H264_ERR_ARG, TAG, "Un-supported h264 picture type parameter, pic_type: %x", cfg->pic_type);
    ESP_H264_RET_ON_FALSE((cfg->rc.qp_max >= cfg->rc.qp_min) && (cfg->rc.qp_max <= ESP_H264_QP_MAX), ESP_H264_ERR_ARG, TAG, "Invalid h264 QP parameter");
    ESP_H264_RET_ON_FALSE((esp_h264_enc_hw_res_check(cfg->res.width, cfg->res.height) == ESP_H264_ERR_OK), ESP_H264_ERR_ARG, TAG, "Invalid h264 resolution parameter");
    ESP_H264_RET_ON_FALSE((cfg->fps > 0) && (cfg->gop > 0), ESP_H264_ERR_ARG, TAG, "Invalid h264 FPS and GOP parameter");

    /* Parameter initalization */
    *out_enc = NULL;
    esp_h264_err_t ret = h264_sleep_retention_acquire();
    ESP_H264_RET_ON_FALSE(ret == ESP_H264_ERR_OK, ret, TAG, "Failed to acquire sleep retention");
    h264_hal_context_cfg_t cfg_h264_hal = { 0 };
    cfg_h264_hal.dual_stream_en = false;
    cfg_h264_hal.gop = cfg->gop;
    cfg_h264_hal.gop_mode_en = true;
    cfg_h264_hal.cfg_ch[0].score_luma = H264_SCORE_LUMA;
    cfg_h264_hal.cfg_ch[0].score_chroma = H264_SCORE_CHROMA;
    h264_hal_dma_context_cfg_t cfg_h264_dma_hal = { 0 };
    cfg_h264_dma_hal.burst_size = H264_DMA_BURST_SIZE;
    cfg_h264_dma_hal.exter_addr_end[0] = H264_DMA_END_ADDR;
    cfg_h264_dma_hal.exter_addr_end[1] = H264_DMA_END_ADDR;
    cfg_h264_dma_hal.inter_addr_end[0] = H264_DMA_END_ADDR;
    cfg_h264_dma_hal.inter_addr_end[1] = H264_DMA_END_ADDR;
    cfg_h264_dma_hal.out_ch_conf0[0] = H264_DMA_OUT_CONF0_REORDER_EN | H264_DMA_OUT_CONF0_EOF_EN;
    for (uint8_t i = 1; i < H264_DMA_OUT_MAX_CH_NUM; i++) {
        cfg_h264_dma_hal.out_ch_conf0[i] = H264_DMA_OUT_CONF0_EOF_EN;
    }
#if SOC_PSRAM_DMA_CAPABLE || SOC_DMA_CAN_ACCESS_FLASH
    if (ESP_H264_IS_FLASH_ENCRYPTION_ENABLED()) {
        for (uint8_t i = 0; i < H264_DMA_OUT_MAX_CH_NUM; i++) {
            cfg_h264_dma_hal.out_ch_conf0[i] |= H264_DMA_OUT_CONF0_ECC_AES_EN;
        }
        for (uint8_t i = 0; i < H264_DMA_IN_MAX_CH_NUM; i++) {
            cfg_h264_dma_hal.in_ch_conf0[i] |= H264_DMA_IN_CONF0_ECC_AES_EN;
        }
    }
#endif
    uint8_t mb_width = (cfg->res.width + 15) >> 4;
    uint8_t mb_height = (cfg->res.height + 15) >> 4;
    esp_h264_enc_hw_param_cfg_t param_cfg = {
        .width = cfg->res.width,
        .height = cfg->res.height,
        .qp_min = cfg->rc.qp_min,
        .qp_max = cfg->rc.qp_max,
        .bitrate = cfg->rc.bitrate,
        .fps = cfg->fps,
        .pic_type = cfg->pic_type,
    };

    /** Create encoder handle */
    uint32_t actual_size;
    esp_h264_hw_handle_t *hw_hd = (esp_h264_hw_handle_t *)esp_h264_calloc_prefer(1, sizeof(esp_h264_hw_handle_t), &actual_size, ESP_H264_MEM_SPIRAM, ESP_H264_MEM_INTERNAL);
    if (hw_hd == NULL) {
        h264_sleep_retention_free();
        ESP_H264_LOGE(TAG, "No memory for handle");
        return ESP_H264_ERR_MEM;
    }
    /** H.264 HAL initalization*/
    h264_hal_init(&hw_hd->h264_hal, &cfg_h264_hal);

    /** H.264 DMA HAL initalization*/
    h264_dma_hal_init(&hw_hd->dma2d_hal, &cfg_h264_dma_hal);

    /** Create a new parameter handle */
    param_cfg.device = h264_hal_get_param_dev0(&hw_hd->h264_hal);
    h264_hal_set_mbres(param_cfg.device, mb_width, mb_height);
    ret = esp_h264_enc_hw_new_param(&param_cfg, &hw_hd->param_hd);
    ESP_H264_GOTO_ON_FALSE(ret == ESP_H264_ERR_OK, ret, __exit__, TAG, "No memory for parameter handle");

    /** Configure parameter*/
    esp_h264_enc_set_gop(&hw_hd->param_hd->base, cfg->gop);

    /** Set the pbyte of DMA2D*/
#if HAL_CONFIG(CHIP_SUPPORT_MIN_REV) >= 300
    esp_h264_enc_hw_set_pbyte(hw_hd->param_hd, &hw_hd->dma2d_hal);
#endif

    /** Allocated de-blocking filter temporary parameter memory*/
    hw_hd->db_tmp = (uint8_t *)esp_h264_aligned_calloc(H264_DMA_ALIGN, 1, esp_h264_enc_hw_max_db_tmp_buffer_size(cfg->res.width), &actual_size, ESP_H264_MEM_INTERNAL_DMA);
    ESP_H264_GOTO_ON_FALSE(hw_hd->db_tmp != NULL, ESP_H264_ERR_MEM, __exit__, TAG, "No memory for db_tmp");

    /** Allocated descriptor memory*/
    for (size_t i = 0; i < 2; i++) {
        hw_hd->dsc_dbtmp[i] = esp_h264_aligned_calloc(H264_DMA_ALIGN, 1, sizeof(h264_dma_desc_t), &actual_size, ESP_H264_MEM_INTERNAL_DMA);
        ESP_H264_GOTO_ON_FALSE(hw_hd->dsc_dbtmp[i] != NULL, ESP_H264_ERR_MEM, __exit__, TAG, "No memory for DB descriptor");
    }
    hw_hd->dsc_yuv = esp_h264_aligned_calloc(H264_DMA_ALIGN, 1, sizeof(h264_dma_desc_t), &actual_size, ESP_H264_MEM_INTERNAL_DMA);
    ESP_H264_GOTO_ON_FALSE(hw_hd->dsc_yuv != NULL, ESP_H264_ERR_MEM, __exit__, TAG, "No memory for YUV descriptor");
    hw_hd->dsc_bs = esp_h264_aligned_calloc(H264_DMA_ALIGN, 1, sizeof(h264_dma_desc_t), &actual_size, ESP_H264_MEM_INTERNAL_DMA);
    ESP_H264_GOTO_ON_FALSE(hw_hd->dsc_bs != NULL, ESP_H264_ERR_MEM, __exit__, TAG, "No memory for BS descriptor");

    /** Configure de-blocking filter temporary parameter and de-blocking data, reference picture DMA*/
    esp_h264_enc_hw_cfg_dma_dbtmp(hw_hd->param_hd, &hw_hd->dma2d_hal, hw_hd->dsc_dbtmp, (uint8_t *)(ALIGN_UP((uint32_t)hw_hd->db_tmp, 8)));
    esp_h264_enc_hw_cfg_dma_db_ref(hw_hd->param_hd, &hw_hd->dma2d_hal);

    /** Encoder handle configure */
    hw_hd->gop = cfg_h264_hal.gop;
    hw_hd->base.open = enc_open;
    hw_hd->base.process = enc_process;
    hw_hd->base.close = enc_close;
    hw_hd->base.del = enc_del;
    *out_enc = &hw_hd->base;
    return ret;
__exit__:
    /** Delete the encoder handle */
    enc_del(&hw_hd->base);
    *out_enc = NULL;
    return ret;
}

esp_h264_err_t esp_h264_enc_hw_set_input_format(esp_h264_enc_handle_t enc,
        esp_h264_raw_format_t pic_type)
{
    if (!enc || enc->process != enc_process) {
        return ESP_H264_ERR_ARG;
    }
#if HAL_CONFIG(CHIP_SUPPORT_MIN_REV) >= 300
    esp_h264_hw_handle_t *hw_hd = __containerof(enc, esp_h264_hw_handle_t, base);
    return esp_h264_enc_hw_queue_input_format(hw_hd->param_hd, pic_type);
#else
    (void)pic_type;
    return ESP_H264_ERR_UNSUPPORTED;
#endif
}

esp_h264_err_t esp_h264_enc_hw_get_param_hd(esp_h264_enc_handle_t enc, esp_h264_enc_param_hw_handle_t *out_param)
{
    if (enc && out_param) {
        esp_h264_hw_handle_t *hw_hd = __containerof(enc, esp_h264_hw_handle_t, base);
        *out_param = hw_hd->param_hd;
        return ESP_H264_ERR_OK;
    }
    return ESP_H264_ERR_ARG;
}
