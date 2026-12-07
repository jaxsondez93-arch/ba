#!/usr/bin/env python3
import ctypes
import ctypes.util
import hashlib
import json
import struct
import subprocess
import sys
from pathlib import Path

BUDGET = 0x3f000
PWM_TOP = 272
PWM_PERIODS = 20
BLOCK_FRAMES = 16
CANDIDATES = [(80, 12), (80, 10), (72, 12), (64, 15), (64, 12), (56, 15), (48, 15), (40, 12)]


def ffmpeg(source, *args):
    return subprocess.check_output([
        'ffmpeg', '-nostdin', '-hide_banner', '-loglevel', 'error', '-i', str(source),
        *args, '-y', 'pipe:1',
    ])

def audio_samples(source, n):
    pcm = ffmpeg(source, '-map', '0:a:0', '-ac', '1', '-af',
                 'highpass=f=160,lowpass=f=1300,lowpass=f=1300,'
                 'acompressor=threshold=0.18:ratio=2.5:makeup=2.2,'
                 'alimiter=limit=0.98:level=0:latency=1,aresample=8000',
                 '-f', 's16le')
    samples = memoryview(pcm).cast('h')
    # 8,000 Hz / (16 MHz / (272 * 20)) is exactly 68/25.
    for i in range(n):
        pos, fraction = divmod(i * 68, 25)
        if pos < len(samples):
            a = samples[pos]
            b = samples[min(pos + 1, len(samples) - 1)]
            yield (a * (25 - fraction) + b * fraction) // 25
        else:
            yield 0


def audio(source, duration_us):
    ticks = PWM_TOP * PWM_PERIODS
    n = (duration_us * 16 + ticks - 1) // ticks
    # Pad one byte so each code can be read as a two-byte window.
    out = bytearray((3 * n + 7) // 8 + 1)
    if len(out) > BUDGET:
        raise ValueError('audio does not fit its flash partition')
    level, step = 0, 128
    for i, target in enumerate(audio_samples(source, n)):
        level -= (abs(level) // 256) * (-1 if level < 0 else 1)
        diff = target - level
        mag = min(3, 2 * abs(diff) // step)
        code = (4 if diff < 0 else 0) | mag
        delta = step * (2 * mag + 1) // 4
        level = max(-32768, min(32767, level + (-delta if code & 4 else delta)))
        step = max(32, min(16384, step * (224, 248, 296, 384)[mag] // 256))
        byte, shift = divmod(i * 3, 8)
        out[byte] |= (code << shift) & 255
        out[byte + 1] |= code >> (8 - shift)
    return out, n


def pack_mono(frame):
    out = bytearray(len(frame) // 8)
    for i in range(0, len(frame), 8):
        bits = 0
        for value in frame[i:i + 8]:
            bits = bits * 2 + (value >= 128)
        out[i // 8] = bits
    return bytes(out)


def encode_video(raw, width, height, compress):
    frame_size = width * height
    frame_count = len(raw) // frame_size
    out = bytearray()
    for first in range(0, frame_count, BLOCK_FRAMES):
        previous = bytes(frame_size // 8)
        block = bytearray()
        for i in range(first, min(frame_count, first + BLOCK_FRAMES)):
            frame = pack_mono(raw[i * frame_size:(i + 1) * frame_size])
            block.extend(a ^ b for a, b in zip(previous, frame))
            previous = frame
        dest = ctypes.create_string_buffer(len(block) + len(block) // 255 + 16)
        size = compress(bytes(block), dest, len(block), len(dest), 12)
        if not size:
            raise ValueError('LZ4 compression failed')
        out.extend(struct.pack('<H', size))
        out.extend(dest.raw[:size])
        if len(out) > BUDGET:
            return None, frame_count
    return out, frame_count


def main(source, dest):
    duration = json.loads(subprocess.check_output([
        'ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of', 'json', str(source),
    ]))
    duration_us = round(float(duration['format']['duration']) * 1_000_000)
    lz4 = ctypes.CDLL(ctypes.util.find_library('lz4'))
    compress = lz4.LZ4_compress_HC
    compress.argtypes = (ctypes.c_char_p, ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int)
    compress.restype = ctypes.c_int
    # Decode the full source once; pick the highest-priority mode fitting the fixed partition.
    master = ffmpeg(source, '-map', '0:v:0', '-an', '-vf',
                    'fps=60,scale=80:60:flags=area,format=gray', '-f', 'rawvideo')
    for width, fps in CANDIDATES:
        height = width * 3 // 4
        scale = f'fps={fps},scale={width}:{height}:flags=area'
        raw = subprocess.check_output([
            'ffmpeg', '-nostdin', '-v', 'error', '-f', 'rawvideo', '-pixel_format', 'gray',
            '-video_size', '80x60', '-framerate', '60', '-i', 'pipe:0', '-vf', scale,
            '-pix_fmt', 'gray', '-f', 'rawvideo', 'pipe:1',
        ], input=master)
        video, count = encode_video(raw, width, height, compress)
        if video is not None:
            break
        print(f'{width}×{height} @ {fps} fps exceeds {BUDGET} bytes', flush=True)
    else:
        raise ValueError('video does not fit its flash partition')

    sound, sample_count = audio(source, duration_us)
    meta = dict(video_width=width, video_height=height, fps=fps, frame_count=count,
                block_frames=BLOCK_FRAMES, pwm_top=PWM_TOP, pwm_periods=PWM_PERIODS,
                sample_count=sample_count, duration_us=duration_us,
                audio_size=len(sound), video_size=len(video), budget=BUDGET,
                source_sha256=hashlib.sha256(source.read_bytes()).hexdigest(),
                video_gray_sha256=hashlib.sha256(raw).hexdigest())
    dest.mkdir(parents=True, exist_ok=True)
    (dest / 'audio.bin').write_bytes(sound)
    (dest / 'video.bin').write_bytes(video)
    (dest / 'reference.gray').write_bytes(raw)
    (dest / 'media.json').write_text(json.dumps(meta, indent=2) + '\n')
    (dest / 'media.h').write_text(''.join(
        f'#define {key.upper()} {value}u\n' for key, value in meta.items() if isinstance(value, int)
    ))
    print(json.dumps(meta, indent=2))


if __name__ == '__main__':
    main(Path(sys.argv[1]), Path(sys.argv[2]))
