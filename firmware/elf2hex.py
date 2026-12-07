#!/usr/bin/env python3
import struct
import sys
from pathlib import Path


def record(kind, offset, data=b''):
    packet = struct.pack('>BHB', len(data), offset, kind) + data
    return ':' + (packet + bytes([-sum(packet) & 255])).hex().upper() + '\n'


def convert(elf, out):
    if elf[:7] != b'\x7fELF\x01\x01\x01' or struct.unpack_from('<H', elf, 18)[0] != 40:
        raise ValueError('expected little-endian ARM ELF32')
    table = struct.unpack_from('<I', elf, 28)[0]
    entry_size, count = struct.unpack_from('<HH', elf, 42)
    upper = None
    for i in range(count):
        kind, file_offset, _, address, size = struct.unpack_from('<IIIII', elf, table + i * entry_size)
        if kind != 1 or size == 0:  # PT_LOAD with bytes to flash; skip RAM-only segments
            continue
        if address + size > 0x80000 or file_offset + size > len(elf):
            raise ValueError('load segment is outside flash or ELF file')
        while size:
            segment, offset = divmod(address, 0x10000)
            if segment != upper:
                out.write(record(4, 0, struct.pack('>H', segment)))
                upper = segment
            width = min(size, 16, 0x10000 - offset)
            out.write(record(0, offset, elf[file_offset:file_offset + width]))
            size -= width
            address += width
            file_offset += width
    out.write(record(1, 0))


if __name__ == '__main__':
    with Path(sys.argv[2]).open('w', encoding='ascii', newline='\n') as hex_file:
        convert(Path(sys.argv[1]).read_bytes(), hex_file)
