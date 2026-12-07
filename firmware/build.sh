#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"

zig=${ZIG:-zig}
python=${PYTHON:-python3}
source=https://raw.githubusercontent.com/bad-apple-lab/Bad-Apple/main/badapple.mp4
source_sha=d8339642fd3303a0c4971e1564515e82f69ef61b700ce17b681debb19404c23a
hex=bad-apple-microbit-v2-retro-arcade.hex

mkdir -p build
if [[ ! -e build/badapple.mp4 ]]; then
    curl -fL --retry 2 "$source" -o build/badapple.mp4.part
    printf '%s  %s\n' "$source_sha" build/badapple.mp4.part | sha256sum -c
    mv build/badapple.mp4.part build/badapple.mp4
fi
printf '%s  %s\n' "$source_sha" build/badapple.mp4 | sha256sum -c
for output in media.h audio.bin video.bin media.json reference.gray; do
    if [[ ! -s build/$output || encode.py -nt build/$output || build/badapple.mp4 -nt build/$output ]]; then
        "$python" encode.py build/badapple.mp4 build
        break
    fi
done

# Zig's assembler cache doesn't track .incbin contents; key the source on both assets.
media_key=$(sha256sum build/audio.bin build/video.bin | sha256sum)
{ printf '.ident "%s"\n' "${media_key%% *}"; cat media.S; } > build/media.S

"$zig" cc -target thumb-freestanding-eabi -mcpu=cortex_m4 -Oz -ffreestanding \
    -fno-builtin -fno-unwind-tables -fno-asynchronous-unwind-tables -Wall -Wextra -Werror \
    -Ibuild -nostdlib -Wl,-T,flash.ld -Wl,-e,reset_handler -Wl,--gc-sections \
    player.c codec.c build/media.S -o build/player.elf
"$python" elf2hex.py build/player.elf "$hex"
if [[ ${1:-} == verify ]]; then
    "$zig" cc -O2 -Wall -Wextra -Werror -fPIC -shared -Ibuild codec.c -o build/codec.so
    "$python" verify.py "$hex"
fi
