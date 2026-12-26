#!/usr/bin/env python3
"""Validate the F4HWN Fusion v8 flat overlay package for Morse Light."""
import argparse
import struct
import subprocess
import zlib
from pathlib import Path


def inspect(app_path, elf_path, bin_path, cross='arm-none-eabi-'):
    data = app_path.read_bytes()
    fields = struct.unpack_from('<4sHBBIIHH16s16sIIHH', data)
    magic, hdr, abi, api, size, crc, entry, flags, name, ver, vma, caps, assets, acrc = fields
    assert (magic, hdr, abi, api) == (b'FAP1', 2, 1, 3), (magic, hdr, abi, api)
    assert (entry, flags, vma, caps, assets, acrc) == (0, 0x0001, 0x20000280, 0, 0, 0), (
        entry, hex(flags), hex(vma), hex(caps), assets, acrc
    )
    assert name.rstrip(b'\0') == b'Morse Light', name
    assert ver.rstrip(b'\0') == b'0.1.0', ver
    body = data[64:]
    assert body == bin_path.read_bytes(), 'app body does not match objcopy binary'
    assert len(body) == size and len(data) <= 4096, (len(data), len(body), size)
    assert zlib.crc32(body) == crc, 'CRC32 mismatch'

    undef = subprocess.check_output([cross + 'nm', '-u', str(elf_path)]).strip()
    assert not undef, f'unresolved symbols: {undef!r}'

    symbols = {}
    for line in subprocess.check_output([cross + 'nm', '-P', str(elf_path)], text=True).splitlines():
        parts = line.split()
        if len(parts) >= 3:
            symbols[parts[0]] = int(parts[2], 16)
    assert symbols['app_main'] == vma, hex(symbols['app_main'])
    assert symbols['__app_end'] <= vma + 4096, hex(symbols['__app_end'])
    total = symbols['__app_end'] - vma
    pool_pages = 1 + (size + 4095) // 4096
    print(f'MorseLight.app verified: name={name.rstrip(b"\x00").decode()} ver={ver.rstrip(b"\x00").decode()} '
          f'abi={abi} api>={api} caps={caps:#x} file={len(data)} B code={size} B total_overlay={total} B '
          f'free={4096 - len(data)} B pool_pages={pool_pages}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('elf', type=Path)
    parser.add_argument('bin', type=Path)
    parser.add_argument('--cross', default='arm-none-eabi-')
    args = parser.parse_args()
    inspect(args.app, args.elf, args.bin, args.cross)
