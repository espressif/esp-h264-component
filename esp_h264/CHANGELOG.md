# Changelog

## 1.5.2

### Features

- Added ESP32-P4 hardware encoding for `ESP_H264_RAW_FMT_GREY` on the single and dual encoders. IDR slices, and a P slice whose first macroblock is Intra, are patched so decoders reconstruct neutral chroma (`U=V=128`)
- Added runtime input-format switching for the ESP32-P4 single-stream hardware encoder. Supported RGB, YUV, and GREY formats can be selected without recreating the encoder on P4 rev3+; an accepted format change is applied at the next valid frame boundary and forces IDR. The caller must serialize format selection and frame submission

### Fixes

- Rebuilt the software encoder and decoder libraries from the reviewed openh264 and tinyh264 fixes. Software tests cover a const Annex-B roundtrip, GOP and 16x16 pictures, rejected parameter sets, and a short output buffer
- GREY chroma patch preserves emulation-prevention bytes, following NALs, and `rbsp_stop_one_bit` byte boundaries. It uses standard CAVLC `coeff_token` codes, parses `disable_deblocking_filter_idc` as `ue(v)`, and accounts for luma AC when locating Intra16x16 chroma DC in I and P slices
- NAL writer stores all header bytes, including a partial slice byte, encodes `disable_deblocking_filter_idc` as `ue(v)`, and returns `ESP_H264_NAL_LEN_TOO_SMALL` when the SPS, PPS, or slice header does not fit. A short output buffer no longer wraps the slice DMA length. Constrained Baseline SPS sets `direct_8x8_inference_flag`
- Hardware init leaves ROI disabled and clears MVM enable on both dual-stream channels. Disabling ROI clears all 8 regions, and region QP readback sign-extends the 7-bit field
- Hardware rate control computes `target_frame_bits` in signed 64-bit math and 4-frame bit sums in 64-bit math, preventing unsigned underflow and 32-bit wraparound on large overshoots
- Dual HW `process_one` aborts the pair and resets to stream 0 IDR on fatal or pre-start errors, preventing stream-index desync with the hardware
- Hardware parameter updates lock `fps` and `bitrate` writes under the parameter mutex and zero-initialize the slice header alignment staging buffer
- Light-sleep retention below revision 300 skips `pbyte`. The deblock-temp trigger is at least 3 macroblocks. Init failure returns `ESP_H264_ERR_FAIL`
- Software encoder parameter helpers check OpenH264 `GetOption`/`SetOption` status, `set_bitrate` raises max bitrate before a higher target and rejects invalid values, odd width or height is rejected, RC and decoder allocation failure return `ESP_H264_ERR_MEM`, and `dec_process` resets `out_frame->frame_type` on entry
- Fixed possible hangup caused by read-modify-writes of `HP_SYS_CLKRST` registers without the RCC spinlock
  - ex. A concurrent AES or SHA update can be written back stale and hang those engines

## 1.5.1

### Fixes

- Rebuilt `libtinyh264.a` from tinyh264 `c768ef6`. Emulation-prevention removal no longer writes a const Annex-B buffer, so ESP32-P4 no longer store-faults in `h264bsdExtractNalUnit`. Writable buffers can still opt into in-place removal with `h264bsdSetBitstreamMutable()`
- Resetting the H264 module while a DMA channel still has an AXI burst in flight hangs the bus, and the next write to a DMA register store-faults. Create, close, and encode timeout now stop the encoder and wait until every channel is idle before that reset

## 1.5.0

### Features

- Added ESP32-P4 hardware encoder examples: dual-stream PPA scale-down (`hw_dual_enc_ppa_gen`), two-generator dual encode (`hw_dual_enc_two_gen`), and single-stream ROI (`hw_roi_encode`)
- Added `esp_h264_enc_dual_process_one()` to support one-by-one dual encode (without waiting for both to finish), and example `hw_dual_enc_ppa_one`
- Added HW encoder (P4) light-sleep REGDMA retention (`h264_sleep_retention_*`, gated by `H264_USE_RETENTION_LINK`). After TOP PD a non-REGDMA canary (`debug_dma_sel`) forces the next encode to IDR

### Fixes

- Used `esp_flash_encryption_enabled()` below IDF 6.0.1. `esp_efuse_is_flash_encryption_enabled()` is only declared from 6.0.1, so IDF 6.0.0 failed to compile
- Request `MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA` for HW encoder buffers the DMA touches (`db_tmp`, reference, deblock, descriptors). On ESP32-P4, RTC RAM and SPM are internal but not DMA-reachable; allocating them there used to corrupt every P frame until the next IDR without an error
- Free a dual-encoder parameter handle when a later DMA allocation fails, and reject input, output, and MV buffers that are not DMA-reachable
- Aligned encoder buffers to `esp_cache_get_alignment(caps)` (P4 INTERNAL L1 64 B, SPIRAM L2 128 B) and invalidated the CPU-written slice-header line before DMA, so GOP=1 I-frames are not corrupted when a SPIRAM output slot is only 64-byte aligned. M2C expand uses the line of that address, not the PSRAM line on INTERNAL pointers
- Sign-extended 7-bit `none_roi_delta_qp` on get so negative deltas round-trip
- Fixed software decoder recovery after a corrupted slice header could dereference an empty DPB output entry

## 1.4.1

### Fixes

- Fixed SW encoder YUV cache allocating 16 frames instead of one 16-byte-aligned I420 buffer (`calloc_prefer` `n` vs alignment)

## 1.4.0

### Features

- Added ESP32-S31 PIE assembly-optimized library support
- Added ESP32-P4 prebuilt library support for two chip revisions and HWLP acceleration

### Fixes

- Allocated the HW deblocking buffer from non-encrypted PSRAM when supported

## 1.3.8

### Features

- Added `README_CN.md` and component registry tags

### Fixes

- Fixed BS DMA timeout check using bitwise `&` instead of logical `&&` (single and dual HW encoders)
- Fixed `set_fps` to regenerate SPS+PPS and update `nal_bit_len` after VUI SPS size changes; raised `SPS_PPS_BUF_SIZE`
- Enabled `H264_INTR_BS_BIT_OVERFLOW` and extended `H264_INTR_MASK` for P4 rev >= 3.0
- Fixed dual-encode error return (no longer OR negative codes) and `get_param_hd1` NULL check
- Fixed dual encode to skip stream1 only on a fatal stream0 error (not on `ESP_H264_ERR_OVERFLOW`)
- Fixed HW encoders to force the next frame to an IDR and clear the output length after a fatal encode failure
- Fixed SW encoder min resolution to allow 16x16 and check `WelsCreateSVCEncoder` result
- Fixed overlapping `memcpy` in flash-encryption AUD insert (`memmove`)
- Fixed HW rate control first-frame QP, `init_mad` bounds, target-bit clamp, cumulative bit-error saturation, and skip `rc_end` on BS overflow
- Fixed HW SPS `level_idc` selection (MaxMBPS / MaxFS per Annex A)
- Fixed IDR SPS/PPS copy to check output buffer length (`esp_h264_enc_hw_get_nal`)
- Fixed `enc_open` to fail when `frame_done` mutex creation fails
- Fixed HW-generated SPS/PPS/slice headers missing Annex-B `emulation_prevention_three_byte` (0x03) insertion, which produced non-conformant bitstreams that standard decoders rejected
- Fixed HW encoders (single and dual) to also report `ESP_H264_ERR_OVERFLOW` when the coded length exceeds `out_frame.raw_data.len` but the BS DMA overflow interrupt/flag was not raised, so `esp_h264_enc_process` can no longer return `ESP_H264_ERR_OK` with a length larger than the buffer the caller supplied
- Fixed HW-generated PPS `pic_init_qs_minus26` (`qp - 26 - 2`) going out of the spec-required 0-51 range whenever `qp < 2`, producing a non-conformant PPS that standard decoders rejected; it now mirrors `pic_init_qp_minus26` since baseline-profile streams never use SP/SI slices
- Changed HW encoders (single and dual) to also force the next frame back to IDR on `ESP_H264_ERR_OVERFLOW`, not just on fatal errors: even though the HW completes the frame internally on overflow, any external decoder never receives that frame's (truncated) bitstream and would otherwise silently desync starting from the very next P frame
- Fixed dual HW encoder force-IDR request consumption so simultaneous requests on both streams produce one IDR instead of leaving stream1's request pending and producing a second consecutive IDR
- Made HW force-IDR requests non-blocking while preserving thread safety

## 1.3.7

### Features

- Signaled frame rate in HW encoder SPS via VUI `timing_info` (`num_units_in_tick`, `time_scale`, `fixed_frame_rate_flag`), so fps can be recovered as `time_scale / (2 * num_units_in_tick)`
- Added `esp_h264_aligned_malloc` and `esp_h264_malloc_prefer` for non-zeroing allocation
- Used malloc for large HW encoder reference and deblocking buffers to reduce `new` latency
- Added `esp_h264_enc_force_idr()` to force the next encoded frame to be an IDR (HW), without changing the configured GOP

### Fixes

- Fixed `CLIP3` argument order in HW rate control so `eqp` is clamped to [-5, 5] correctly (avoids RC oscillation)
- Fixed spelling and grammar in public headers and README

## 1.3.6

### Features

- Supported IDF6.0
- Supported ESP32-S31

### Fixes

- Fixed excessive internal buffer allocation in the decoder

## 1.3.5~1
- Fixed missing headers inclusion in h264_nal.c

## 1.3.5

### Fixes
- Fixed hardware encoder (P4) encoding failure when flash encryption is enabled and accessing PSRAM

## 1.3.0

### Fixes
- Corrected pixel format name from BGR565_BE to RGB565_LE in documentation comments and in the public enum/type definition (naming aligned with actual byte order)

## 1.2.0~1

### Fixes
- Fixed spelling and grammar errors in documentation and code comments
- Corrected hardware encoder resolution ranges (width: 80-1920, height: 80-2048)
- Fixed PPS row description and P-frame description in feature table

## 1.2.0

### Features
- Added hardware encoder support for multiple pixel formats on ESP32-P4(>=3.0.0):
  - BGR888 (24-bit RGB format)
  - BGR565_BE (16-bit RGB Big-Endian format)
  - VUY (YUV 4:4:4 format)
  - UYVY (YUV 4:2:2 format)
- Added hardware version detection macro `ESP_H264_HW_IS_SUPPORTED_PIC_TYPE`
- Added `ESP_H264_GET_BPP_BY_PIC_TYPE` macro to determine the number of bits per pixel for a given picture type
- Added support for ESP32P4 V3 hardware versions

### Fixes
- Fixed a bug where the hardware encoder failed to set GOP via `esp_h264_enc_set_gop`

## 1.1.4

- Fixed wrong frame type output for the H264 software encoder
- Added test cases (GOP, FPS, picture type) for H264 software encoder

## 1.1.3

- Fixed a bug where CmakeLists.txt excessive dependence on freertos pthread and newlib components

## 1.1.2

- Fixed compatibility issue by adding POSIX compatibility layer and resolving FreeRTOS symbol linking problems in static libraries
- Enhanced CMakeLists.txt with proper dependency management for FreeRTOS pthread and newlib components

## 1.1.1

- Fixed compatibility issue by temporarily disabling HWLP for ESP32-P4 in the decoder

## 1.1.0

- Improved decoder performance
- Added support for dual-task decoding
- Updated decoder profile support from baseline profile to constrained baseline profile

## 1.0.4

- Fixed memory wrapper allocating incorrect memory capabilities in the decoder

## 1.0.3

- Fixed slice header error when cache missing
- Fixed bitrate size wrong for hw encoder
- Test case use SPI-RAM

## 1.0.2

- Fixed the CI build error on ESP32S3
- Fixed the component dependencies error
- Fixed the length of out frame incorrect for software encoder

## 1.0.1

- Changed the IDF dependencies from >= 5.3 to >= 4.4
- Fixed the decoder without updating PTS and DTS

## 1.0.0

- Initial version for esp_h264 component
