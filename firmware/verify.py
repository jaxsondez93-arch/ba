#!/usr/bin/env python3
import ctypes as C
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys


def read_hex(file):
    image = bytearray(b'\xff') * 0x80000
    used = bytearray(len(image))
    upper = 0
    eof = False
    for line in file.read_text().splitlines():
        assert line.startswith(':') and not eof
        packet = bytes.fromhex(line[1:])
        count, offset, kind = struct.unpack('>BHB', packet[:4])
        assert len(packet) == count + 5 and sum(packet) % 256 == 0
        data = packet[4:-1]
        if kind == 0:
            start = upper + offset
            end = start + count
            assert end <= 0x7f000 and not any(used[start:end])
            image[start:end] = data
            used[start:end] = b'\1' * count
        elif kind == 4:
            assert count == 2 and offset == 0
            upper = int.from_bytes(data, 'big') << 16
        else:
            assert kind == 1 and count == 0 and offset == 0
            eof = True
    assert eof
    return image, used


def lcd_pixel(transfer, x, y):
    pixel = x * 128 + y
    i = 1 + pixel // 2 * 3
    wire = int.from_bytes(bytes(transfer[i:i + 3]), 'big')
    return (wire & 0xfff) if pixel % 2 else wire >> 12


def verify_video(data, meta, codec):
    width, height = meta['video_width'], meta['video_height']
    total, block_frames = meta['frame_count'], meta['block_frames']
    frame_size = width * height // 8
    raw = Path('build/reference.gray').read_bytes()
    assert len(raw) == 8 * frame_size * total
    assert hashlib.sha256(raw).hexdigest() == meta['video_gray_sha256']
    expected = bytearray()
    # Compare all pixels after thresholding, using a different path from the encoder.
    for x in range(0, len(raw), 8):
        expected.append(sum((raw[x + j] >> 7) << (7 - j) for j in range(8)))
    codec.unpack_block.argtypes = [C.c_char_p, C.c_size_t, C.c_void_p, C.c_size_t]
    codec.unpack_block.restype = C.c_int
    codec.draw_frame.argtypes = [C.c_char_p, C.c_void_p, C.c_uint]
    codec.draw_frame.restype = None
    buf = C.create_string_buffer(frame_size * block_frames)
    assert codec.unpack_block(b'\0\0\0', 3, buf, len(buf)) == -1
    stride = 0
    chosen = {35 * meta['fps'], 64 * meta['fps'], 106 * meta['fps'], 145 * meta['fps']}
    previews = []
    pixels = (C.c_uint8 * (1 + 160 * 128 * 3 // 2))()
    for first in range(0, total, block_frames):
        size = struct.unpack_from('<H', data, stride)[0]
        packed = data[stride + 2:stride + 2 + size]
        stride += 2 + size
        n = codec.unpack_block(packed, len(packed), buf, len(buf))
        assert n == min(block_frames, total - first) * frame_size
        previous = bytes(frame_size)
        delta = buf.raw[:n]
        for i in range(n // frame_size):
            previous = bytes(a ^ b for a, b in zip(previous, delta[i * frame_size:(i + 1) * frame_size]))
            index = first + i
            assert previous == expected[index * frame_size:(index + 1) * frame_size], index
            if index not in chosen:
                continue
            codec.draw_frame(previous, pixels, 0)
            assert pixels[0] == 0x2c
            preview = bytearray(160 * 128)
            for y in range(128):
                for x in range(160):
                    if 4 <= y < 124:
                        bit = (y - 4) * height // 120 * width + x * width // 160
                        color = (previous[bit // 8] >> (7 - bit % 8)) & 1
                    else:
                        color = 0
                    assert lcd_pixel(pixels, x, y) == (0xfff if color else 0)
                    preview[y * 160 + x] = color * 255
            codec.draw_frame(previous, pixels, 1)
            assert all(lcd_pixel(pixels, x, y) == (0 if preview[y * 160 + x] else 0xfff)
                       for y in range(128) for x in range(160))
            previews.append(preview)
    assert stride == len(data)
    assert len(previews) == len(chosen)
    # This preview is rendered by the same C code that drives the shield.
    subprocess.run(['ffmpeg', '-v', 'error', '-y', '-f', 'rawvideo', '-pixel_format',
                    'gray', '-video_size', '160x128', '-i', 'pipe:0', '-vf', 'tile=2x2',
                    '-frames:v', '1', 'build/preview.png'], input=b''.join(previews), check=True)
    print(f'Video: all {total} decoded frames match the source; normal and inverted LCD rendering passed')


def verify_max_volume(codec, top):
    pwm = codec.audio_pwm_pair
    pwm.argtypes = [C.c_int, C.POINTER(C.c_uint), C.POINTER(C.c_uint16)]
    pwm.restype = None
    previous = C.c_uint(top // 2)
    pair = (C.c_uint16 * 2)()
    for sample, expected in [(-32768, (top // 4, 0)),
                             (32767, (top // 2, top)),
                             (0, (3 * top // 4, top // 2))]:
        pwm(sample, C.byref(previous), pair)
        assert tuple(pair) == expected
    print(f'Volume: full 0–{top} PWM duty range and midpoint interpolation passed')


def verify_audio(data, meta, codec):
    class State(C.Structure):
        _fields_ = [('level', C.c_int), ('step', C.c_int)]

    sample = codec.audio_sample
    sample.argtypes = [C.POINTER(State), C.c_uint]
    sample.restype = C.c_int
    state = State(0, 128)
    samples = meta['sample_count']
    from encode import audio_samples
    assert len(data) == (samples * 3 + 7) // 8 + 1
    for i, ref in enumerate(audio_samples(Path('build/badapple.mp4'), samples)):
        byte, bit = divmod(i * 3, 8)
        decoded = sample(C.byref(state), ((data[byte] | data[byte + 1] << 8) >> bit) & 7)
        if i % 293 == 0:
            yield ref, decoded


def main(path):
    meta = json.loads(Path('build/media.json').read_text())
    flash, used = read_hex(path)
    player_start, audio_start, video_start, end = 0, 0x1000, 0x40000, 0x7f000
    assert video_start - audio_start == end - video_start == meta['budget']
    stack, reset = struct.unpack_from('<II', flash, player_start)
    assert stack == 0x20020000 and 0 < reset < audio_start and reset & 1
    # DAPLink rejects V2 images with all three Cortex-M4 fault vectors unset.
    for vector in (4, 5, 6, 16 + 10, 16 + 28, 16 + 47):
        entry = struct.unpack_from('<I', flash, 4 * vector)[0]
        assert 0 < entry < audio_start and entry & 1
    assets = []
    for name, begin, limit in (('audio', audio_start, video_start), ('video', video_start, end)):
        size = meta[name + '_size']
        assert 0 < size <= limit - begin
        assert all(used[begin:begin + size])
        assert not any(used[begin + size:limit])
        data = bytes(flash[begin:begin + size])
        assert data == Path(f'build/{name}.bin').read_bytes()
        assets.append(data)
    assert not any(used[end:])
    print(f'Intel HEX: checksums, Thumb vectors, payloads and equal {meta["budget"]:,}-byte partitions passed')

    codec = C.CDLL(str(Path('build/codec.so').resolve()))
    verify_video(assets[1], meta, codec)
    verify_max_volume(codec, meta['pwm_top'])
    pairs = list(verify_audio(assets[0], meta, codec))
    signal = sum(ref * ref for ref, _ in pairs)
    error = sum((ref - actual) ** 2 for ref, actual in pairs)
    assert signal > 0 and error * 10 < signal, (signal, error)
    seconds = meta['sample_count'] * meta['pwm_periods'] * meta['pwm_top'] / 16000000
    assert abs(seconds - meta['frame_count'] / meta['fps']) <= 1 / meta['fps']
    print(f'Audio: codec checked against source over {seconds:.2f}s; stream lengths agree within one frame')


if __name__ == '__main__':
    main(Path(sys.argv[1]))
