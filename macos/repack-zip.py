#!/usr/bin/env python3
"""Recompress a ditto ZIP with Zopfli Deflate and preserve entry metadata."""

from pathlib import Path
import struct
import sys
import zipfile


def repack(path):
    try:
        import zopfli.zlib
    except ImportError:
        print('Zopfli absent; retained ditto ZIP')
        return
    original = path.read_bytes()
    local = bytearray()
    central = bytearray()
    with zipfile.ZipFile(path) as archive:
        central_offset = archive.start_dir
        for info in archive.infolist():
            header = bytearray(original[info.header_offset:info.header_offset + 30])
            name_length, extra_length = struct.unpack_from('<HH', header, 26)
            start = info.header_offset + 30
            metadata = original[start:start + name_length + extra_length]
            raw = archive.read(info)
            packed = zopfli.zlib.compress(raw, numiterations=15)[2:-4]
            flags = info.flag_bits & ~8
            offset = len(local)
            struct.pack_into('<H', header, 4, max(20, info.extract_version))
            struct.pack_into('<HH', header, 6, flags, 8)
            struct.pack_into('<III', header, 14, info.CRC, len(packed), len(raw))
            local.extend(header + metadata + packed)
            entry = bytearray(original[central_offset:central_offset + 46])
            name_length, extra_length, comment_length = struct.unpack_from('<HHH', entry, 28)
            end = central_offset + 46 + name_length + extra_length + comment_length
            entry.extend(original[central_offset + 46:end])
            struct.pack_into('<H', entry, 6, max(20, info.extract_version))
            struct.pack_into('<HH', entry, 8, flags, 8)
            struct.pack_into('<I', entry, 20, len(packed))
            struct.pack_into('<I', entry, 42, offset)
            central.extend(entry)
            central_offset = end
    footer = bytearray(original[central_offset:])
    if footer[:4] != b'PK\x05\x06':
        raise ValueError('Expected a ZIP32 end record')
    struct.pack_into('<II', footer, 12, len(central), len(local))
    temporary = path.with_suffix('.repack.zip')
    temporary.write_bytes(local + central + footer)
    try:
        with zipfile.ZipFile(path) as before, zipfile.ZipFile(temporary) as after:
            if after.testzip() is not None:
                raise ValueError('ZIP CRC mismatch')
            for entry in before.infolist():
                other = after.getinfo(entry.filename)
                if before.read(entry) != after.read(other):
                    raise ValueError(f'ZIP content differs: {entry.filename}')
                if (entry.external_attr, entry.extra, entry.date_time, entry.comment) != (
                        other.external_attr, other.extra, other.date_time, other.comment):
                    raise ValueError(f'ZIP metadata differs: {entry.filename}')
        temporary.replace(path)
    finally:
        temporary.unlink(missing_ok=True)
    print(f'Zopfli ZIP: {len(original)} -> {path.stat().st_size} bytes')


if __name__ == '__main__':
    repack(Path(sys.argv[1]))
