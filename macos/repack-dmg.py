#!/usr/bin/env python3
"""Repack HFS+ ULMO payloads and compact the UDIF container."""

import lzma
from pathlib import Path
import plistlib
import re
import struct
import subprocess
import sys
import zlib

ENTRY = struct.Struct('>IIQQQQ')
ULMO = 0x80000008
PRESETS = {
    'code': ['--arm64', '--lzma2=preset=6e,dict=2MiB,lc=2,lp=2,pb=2,mf=bt2,nice=273,depth=64'],
    'data': ['--lzma2=preset=6e,dict=1MiB,lc=2,lp=0,pb=2,mf=bt2,nice=48,depth=1024'],
    'meta': ['--lzma2=preset=6e,dict=1MiB,lc=0,lp=0,pb=1'],
}


def disk_bytes(image, table):
    sector, count, base = struct.unpack_from('>QQQ', table, 8)
    disk = bytearray(count * 512)
    for offset in range(204, len(table), ENTRY.size):
        kind, _, start, sectors, data_offset, length = ENTRY.unpack_from(table, offset)
        if kind == ULMO:
            payload = lzma.decompress(image[base + data_offset:base + data_offset + length])
        elif kind == 1:
            payload = image[base + data_offset:base + data_offset + length]
        elif kind in (0, 2, 0xffffffff):
            continue
        else:
            raise ValueError(f'Unsupported UDIF block: {kind:#x}')
        if len(payload) != sectors * 512:
            raise ValueError('UDIF payload sector length mismatch')
        disk[start * 512:(start + sectors) * 512] = payload
    return bytes(disk)


def instruction_end(binary):
    magic, cpu, _, _, commands = struct.unpack_from('<IIIII', binary)
    if magic != 0xfeedfacf or cpu != 0x100000c:
        raise ValueError('Expected an ARM64 Mach-O executable')
    offset = 32
    for _ in range(commands):
        kind, size = struct.unpack_from('<II', binary, offset)
        if kind == 0x19:
            count = struct.unpack_from('<I', binary, offset + 64)[0]
            for section in range(offset + 72, offset + 72 + count * 80, 80):
                name, segment, _, length, file_offset = struct.unpack_from('<16s16sQQI', binary, section)
                if name.rstrip(b'\0') == b'__objc_stubs' and segment.rstrip(b'\0') == b'__TEXT':
                    return file_offset + length
        offset += size
    raise ValueError('__TEXT,__objc_stubs section not found')


def compress(payload, preset):
    result = subprocess.run(['xz', '--check=none', '--threads=+1', '--block-size=4MiB',
                             *PRESETS[preset], '-c'], input=payload, capture_output=True, check=True).stdout
    if lzma.decompress(result) != payload:
        raise ValueError('Recompressed payload differs')
    return result


def compact_xml(plist):
    xml = plistlib.dumps(plist)
    xml = re.sub(rb'>\s+<', b'><', xml)
    xml = re.sub(rb'<data>(.*?)</data>', lambda m: re.sub(rb'\s+', b'', m.group(0)), xml, flags=re.S)
    return xml.strip()


def repack(path, executable):
    image = path.read_bytes()
    trailer = bytearray(image[-512:])
    if trailer[:4] != b'koly' or struct.unpack_from('>Q', trailer, 24)[0] != 0:
        raise ValueError('Expected a UDIF image with data fork at offset zero')
    xml_offset, xml_length = struct.unpack_from('>QQ', trailer, 216)
    plist = plistlib.loads(image[xml_offset:xml_offset + xml_length])
    tables = plist['resource-fork']['blkx']
    if len(tables) != 1:
        raise ValueError('Expected one whole-disk HFS+ blkx table')
    old_table = tables[0]['Data']
    if struct.unpack_from('>Q', old_table, 24)[0] != 0:
        raise ValueError('Expected blkx data fork base at offset zero')
    disk = disk_bytes(image, old_table)
    binary = executable.read_bytes()
    binary_offset = disk.find(binary)
    if binary_offset < 0 or disk.find(binary, binary_offset + 1) >= 0:
        raise ValueError('Expected one contiguous TailRemote executable in HFS+')
    boundary = (binary_offset + instruction_end(binary) + 511) // 512
    entries = [list(ENTRY.unpack_from(old_table, offset))
               for offset in range(204, len(old_table), ENTRY.size)]
    main = sorted((i for i, e in enumerate(entries) if e[0] == ULMO),
                  key=lambda i: entries[i][5], reverse=True)[:2]
    first, second = sorted(main, key=lambda i: entries[i][2])
    a, b = entries[first], entries[second]
    end = b[2] + b[3]
    if a[2] + a[3] != b[2] or not a[2] < boundary < end:
        raise ValueError('Expected two adjacent main payloads containing the instruction boundary')
    a[3] = boundary - a[2]
    b[2], b[3] = boundary, end - boundary
    replacements = {
        first: compress(disk[a[2] * 512:boundary * 512], 'code'),
        second: compress(disk[boundary * 512:end * 512], 'data'),
    }
    for i, entry in enumerate(entries):
        if entry[0] == ULMO and entry[5] and i not in replacements:
            candidate = compress(disk[entry[2] * 512:(entry[2] + entry[3]) * 512], 'meta')
            if len(candidate) < entry[5]:
                replacements[i] = candidate
    fork = bytearray()
    runs = []
    for i, entry in enumerate(entries):
        kind, comment, start, sectors, data_offset, length = entry
        if length:
            payload = replacements.get(i, image[data_offset:data_offset + length])
            data_offset = len(fork)
            length = len(payload)
            fork.extend(payload)
        elif data_offset:
            data_offset = len(fork)
        if (kind == 0 and length == 0 and runs
                and runs[-1][0] == 0 and runs[-1][5] == 0
                and runs[-1][2] + runs[-1][3] == start):
            runs[-1][3] += sectors
            continue
        runs.append([kind, comment, start, sectors, data_offset, length])
    table = bytearray(old_table[:204])
    struct.pack_into('>I', table, 200, len(runs))
    for run in runs:
        table.extend(ENTRY.pack(*run))
    if disk_bytes(fork, table) != disk:
        raise ValueError('Repacked HFS+ disk differs from the original')
    tables[0]['Data'] = bytes(table)
    patched_xml = compact_xml(plist)
    if plistlib.loads(patched_xml) != plist:
        raise ValueError('Compacted UDIF plist differs from the original')
    struct.pack_into('>III', trailer, 80, 2, 32, zlib.crc32(fork))
    struct.pack_into('>Q', trailer, 32, len(fork))
    struct.pack_into('>QQ', trailer, 216, len(fork), len(patched_xml))
    output = bytes(fork) + patched_xml + image[xml_offset + xml_length:-512] + trailer
    temporary = path.with_suffix('.repack.dmg')
    temporary.write_bytes(output)
    try:
        subprocess.run(['hdiutil', 'verify', str(temporary)], check=True)
        temporary.replace(path)
    finally:
        temporary.unlink(missing_ok=True)
    print(f'Repacked DMG: {len(image)} -> {len(output)} bytes; HFS+ bytes identical')


if __name__ == '__main__':
    repack(Path(sys.argv[1]), Path(sys.argv[2]))
