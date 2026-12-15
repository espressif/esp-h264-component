| Supported Targets | ESP32-P4 | ESP32-S3 |
| ----------------- | -------- | -------- |

### GREY hardware encoding regression (ESP32-P4 rev 3+)

Run the Unity `[gray]` group on an ESP32-P4 rev 3+ board. The group includes
128x128 fixed/adaptive-QP roundtrips, a QP/GOP and internal DMA/PSRAM matrix,
1920x1088 encode/decode roundtrip, dual GREY and GREY/color stream tests,
NAL tail/capacity tests and a separate 1080p encode-only performance test.
All grey roundtrip cases require each decoded U and V byte to be exactly 128.
The mixed-format tests also verify that non-neutral chroma is preserved on the
color stream. On older revisions the GREY rejection tests run instead. Also run
`hw_dual_mvm_roi_concurrent_config_test` on both revisions to exercise
concurrent register updates.

The regular CI jobs run the board-side roundtrip tests without FFmpeg.
For independent decoder verification, build the test app locally (without
`IDF_CI_BUILD`), explicitly select `hw_gray_ffmpeg_export_test` in the Unity
menu, save the complete serial log and run on a host with FFmpeg and FFprobe
installed. The export test is excluded from CI builds and marked `[ignore]`
so it is intended for manual selection:

```sh
python3 tools/verify_gray_ffmpeg.py --log gray_serial.log
```

The script reconstructs the Annex-B stream from the log, decodes it using
FFmpeg and checks the advertised resolution, exact frame count and every U/V
sample. It also accepts raw H.264 captures:

```sh
python3 tools/verify_gray_ffmpeg.py --h264 gray.h264 --width 1920 --height 1088 --frames 5
```
