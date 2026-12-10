# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

"""Independently decode GREY encoder output and verify every U/V sample."""

import argparse
import json
import re
import subprocess
import tempfile
from pathlib import Path


def extract_stream(log_path):
    begin = re.compile(r'^GRAY_STREAM_BEGIN (\d+) (\d+) (\d+)$')
    chunk = re.compile(r'^GRAY_STREAM_HEX ([0-9a-fA-F]+)$')
    metadata = None
    ended = False
    data = bytearray()
    for line in log_path.read_text(errors='replace').splitlines():
        line = line.strip()
        match = begin.fullmatch(line)
        if match:
            if metadata is not None:
                raise ValueError('Expected exactly one GRAY_STREAM_BEGIN block')
            metadata = tuple(map(int, match.groups()))
        elif line.startswith('GRAY_STREAM_HEX'):
            match = chunk.fullmatch(line)
            if metadata is None or ended or not match:
                raise ValueError('Unexpected or invalid GRAY_STREAM_HEX record')
            data.extend(bytes.fromhex(match.group(1)))
        elif line == 'GRAY_STREAM_END':
            if metadata is None or ended:
                raise ValueError('Unexpected GRAY_STREAM_END record')
            ended = True
    if metadata is None or not ended or not data:
        raise ValueError('Missing or incomplete GREY export block')
    return metadata, data


def verify_stream(path, width, height, frames):
    if width <= 0 or height <= 0 or width % 2 or height % 2 or frames <= 0:
        raise ValueError('Expected positive even dimensions and a positive frame count')
    probe = subprocess.run(
        ['ffprobe', '-v', 'error', '-f', 'h264', '-select_streams', 'v:0',
         '-show_entries', 'stream=width,height,pix_fmt', '-of', 'json', str(path)],
        check=True, capture_output=True, text=True,
    )
    streams = json.loads(probe.stdout)['streams']
    if len(streams) != 1:
        raise ValueError('Expected one H.264 video stream')
    stream = streams[0]
    if (stream['width'], stream['height']) != (width, height):
        raise ValueError(f'Wrong resolution: {stream["width"]}x{stream["height"]}, expected {width}x{height}')
    if stream['pix_fmt'] not in ('yuv420p', 'yuvj420p'):
        raise ValueError(f'Expected an 8-bit YUV420 stream, got {stream["pix_fmt"]}')
    y_size = width * height
    chroma_size = y_size // 4
    frame_size = y_size + 2 * chroma_size
    with tempfile.TemporaryFile() as decoded:
        subprocess.run(
            ['ffmpeg', '-hide_banner', '-v', 'error', '-xerror', '-f', 'h264',
             '-i', str(path), '-map', '0:v:0', '-vsync', '0', '-pix_fmt', stream['pix_fmt'],
             '-f', 'rawvideo', '-'], stdout=decoded, check=True,
        )
        decoded.seek(0)
        count = 0
        while frame := decoded.read(frame_size):
            if len(frame) != frame_size:
                raise ValueError(f'Incomplete decoded frame {count}')
            for plane, name in ((frame[y_size:y_size + chroma_size], 'U'), (frame[y_size + chroma_size:], 'V')):
                if plane.count(128) != chroma_size:
                    offset = next(i for i, sample in enumerate(plane) if sample != 128)
                    raise ValueError(f'Frame {count} {name}[{offset}]={plane[offset]}, expected 128')
            count += 1
        if count != frames:
            raise ValueError(f'Decoded {count} frames, expected {frames}')
    print(f'PASS: {count} frames, {width}x{height}, every U/V sample is 128')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sources = parser.add_mutually_exclusive_group(required=True)
    sources.add_argument('--log', type=Path, help='USB/UART capture of hw_gray_ffmpeg_export_test')
    sources.add_argument('--h264', type=Path, help='Raw Annex-B H.264 stream')
    parser.add_argument('--width', type=int)
    parser.add_argument('--height', type=int)
    parser.add_argument('--frames', type=int)
    args = parser.parse_args()
    try:
        if args.log:
            if any(value is not None for value in (args.width, args.height, args.frames)):
                parser.error('Dimensions and frame count come from the export log')
            (width, height, frames), stream = extract_stream(args.log)
            with tempfile.TemporaryDirectory() as tmp:
                path = Path(tmp) / 'gray.h264'
                path.write_bytes(stream)
                verify_stream(path, width, height, frames)
        else:
            if any(value is None for value in (args.width, args.height, args.frames)):
                parser.error('--h264 requires --width, --height and --frames')
            verify_stream(args.h264, args.width, args.height, args.frames)
    except (ValueError, OSError, subprocess.CalledProcessError) as err:
        parser.exit(1, f'FAIL: {err}\n')


if __name__ == '__main__':
    main()
