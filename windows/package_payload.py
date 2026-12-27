"""TRL2 installer payload and standard Deflate ZIP release packaging."""
import io
import lzma
from pathlib import Path
import struct
import sys
import tarfile
import zipfile
import zlib

MASK = 0xffffffff
FILTER = dict(id=lzma.FILTER_LZMA1, preset=9 | lzma.PRESET_EXTREME,
              dict_size=16 * 1024 * 1024, lc=3, lp=0, pb=1,
              mf=lzma.MF_BT2, nice_len=80, depth=64)


class RangeEncoder:
    def __init__(self):
        self.low, self.range, self.cache, self.pending = 0, MASK, 0, 1
        self.data = bytearray()
        self.probs = [1024] * 258

    def shift(self):
        lo, carry = self.low & MASK, self.low >> 32
        if lo < 0xff000000 or carry:
            self.data.append((self.cache + carry) & 255)
            self.data.extend(bytes([(255 + carry) & 255]) * (self.pending - 1))
            self.cache, self.pending = lo >> 24, 0
        self.pending += 1
        self.low = (lo << 8) & MASK

    def bit(self, model, bit):
        p = self.probs[model]
        bound = (self.range >> 11) * p
        if bit:
            self.low += bound
            self.range -= bound
            self.probs[model] -= p >> 5
        else:
            self.range = bound
            self.probs[model] += (2048 - p) >> 5
        if self.range < 1 << 24:
            self.range <<= 8
            self.shift()

    def finish(self):
        for _ in range(5):
            self.shift()
        return bytes(self.data)


def bcj2_split(data):
    main, call, jump = bytearray(), bytearray(), bytearray()
    rc = RangeEncoder()
    pos, prev = 0, 0
    while pos < len(data):
        b = data[pos]
        main.append(b)
        pos += 1
        if b in (0xe8, 0xe9) or (prev == 0x0f and b & 0xf0 == 0x80):
            model = prev + 2 if b == 0xe8 else int(b == 0xe9)
            convert = False
            if pos + 4 <= len(data):
                rel = struct.unpack_from('<i', data, pos)[0]
                target = pos + 4 + rel
                convert = 0 <= target < len(data) and -(1 << 27) <= rel < (1 << 27)
            rc.bit(model, int(convert))
            if convert:
                (call if b == 0xe8 else jump).extend(struct.pack('>I', target & MASK))
                prev = data[pos + 3]
                pos += 4
                continue
        prev = b
    return bytes(main), bytes(call), bytes(jump), rc.finish()


def bcj2_join(streams):
    main, call, jump, selector = streams
    pos = [0, 0]
    out = bytearray()
    code, ran, at, prev = int.from_bytes(selector[1:5], 'big'), MASK, 5, 0
    probs = [1024] * 258
    for b in main:
        out.append(b)
        if b in (0xe8, 0xe9) or (prev == 0x0f and b & 0xf0 == 0x80):
            model = prev + 2 if b == 0xe8 else int(b == 0xe9)
            bound = (ran >> 11) * probs[model]
            bit = code >= bound
            if bit:
                ran -= bound
                code -= bound
                probs[model] -= probs[model] >> 5
            else:
                ran = bound
                probs[model] += (2048 - probs[model]) >> 5
            if ran < 1 << 24:
                ran <<= 8
                code = ((code << 8) | selector[at]) & MASK
                at += 1
            if bit:
                st = int(b != 0xe8)
                v = int.from_bytes((call, jump)[st][pos[st]:pos[st] + 4], 'big')
                pos[st] += 4
                v = (v - len(out) - 4) & MASK
                out.extend(struct.pack('<I', v))
                prev = v >> 24
                continue
        prev = b
    assert pos == [len(call), len(jump)] and at == len(selector) and code == 0
    return out


def pdata_region(data):
    """Accept only a complete sorted x64 PE exception table in .pdata."""
    if len(data) < 64 or data[:2] != b'MZ':
        return None
    pe = struct.unpack_from('<I', data, 60)[0]
    if pe > len(data) - 24 or data[pe:pe + 6] != b'PE\0\0\x64\x86':
        return None
    sections, opt = struct.unpack_from('<H', data, pe + 6)[0], pe + 24
    optsize = struct.unpack_from('<H', data, pe + 20)[0]
    table = opt + optsize
    if optsize < 144 or table > len(data) or sections > (len(data) - table) // 40:
        return None
    if data[opt:opt + 2] != b'\x0b\x02' or struct.unpack_from('<I', data, opt + 108)[0] < 4:
        return None
    rva, size = struct.unpack_from('<II', data, opt + 136)
    if not size or size % 12:
        return None
    for i in range(sections):
        sec = table + 40 * i
        if data[sec:sec + 8].rstrip(b'\0') != b'.pdata':
            continue
        va, rawsize, offset = struct.unpack_from('<III', data, sec + 12)
        if rva < va or rva - va > rawsize or size > rawsize - (rva - va):
            return None
        offset += rva - va
        if offset > len(data) or size > len(data) - offset:
            return None
        last = -1
        for at in range(offset, offset + size, 12):
            begin, end, unwind = struct.unpack_from('<III', data, at)
            if begin <= last or end <= begin or not unwind:
                return None
            last = begin
        return offset, size // 12
    return None


def pdata_apply(data, records, restore=False):
    for offset, count in records:
        prev, unwind = 0, 0
        for at in range(offset, offset + count * 12, 12):
            a, b, c = struct.unpack_from('<III', data, at)
            if restore:
                prev, unwind = (prev + a) & MASK, (unwind + c) & MASK
                values = prev, (prev + b) & MASK, unwind
            else:
                values = (a - prev) & MASK, (b - a) & MASK, (c - unwind) & MASK
                prev, unwind = a, c
            struct.pack_into('<III', data, at, *values)


def encode(raw, records=()):
    if not 0 < len(raw) <= 128 * 1024 * 1024:
        raise ValueError('Payload size exceeds format limit')
    filtered = bytearray(raw)
    pdata_apply(filtered, records)
    streams = bcj2_split(filtered)
    packed = [lzma.compress(s, format=lzma.FORMAT_RAW, filters=[FILTER]) for s in streams[:3]]
    packed.append(streams[3])
    check = bcj2_join(tuple(lzma.decompress(s, format=lzma.FORMAT_RAW, filters=[FILTER])
                            for s in packed[:3]) + (packed[3],))
    pdata_apply(check, records, restore=True)
    if check != raw:
        raise ValueError('TRL2 round trip failed')
    header = struct.pack('<4sBIQ9I', b'TRL2', 48, FILTER['dict_size'], len(raw),
                         *(len(s) for s in streams[:3]), *(len(s) for s in packed),
                         zlib.crc32(raw), len(records))
    return header + b''.join(struct.pack('<II', *r) for r in records) + b''.join(packed)


def files_in(bundle):
    return sorted((p for p in bundle.rglob('*') if p.is_file()),
                  key=lambda p: (p.suffix.lower() not in ('.exe', '.com', '.dll'),
                                 p.suffix.lower(), p.as_posix()))


def payload(bundle, dst):
    tar = io.BytesIO()
    records = []
    with tarfile.open(fileobj=tar, mode='w', format=tarfile.USTAR_FORMAT) as tf:
        for path in files_in(bundle):
            arc = path.relative_to(bundle.parent).as_posix()
            if len(arc.encode('utf-8')) >= 100:
                raise ValueError(f'Tar path exceeds 99 bytes: {arc}')
            data = path.read_bytes()
            region = pdata_region(data)
            if region:
                records.append((tf.offset + 512 + region[0], region[1]))
            ti = tarfile.TarInfo(arc)
            ti.size, ti.mode = len(data), 0o644
            tf.addfile(ti, io.BytesIO(data))
    dst.write_bytes(encode(tar.getvalue(), records))


def portable_zip(bundle, dst):
    import zopfli.zlib
    entries = []
    with dst.open('wb') as out:
        for path in files_in(bundle):
            data = path.read_bytes()
            arc = path.relative_to(bundle.parent).as_posix()
            zi = zipfile.ZipInfo.from_file(path, arc)
            zi.compress_type, zi.CRC, zi.file_size = 8, zlib.crc32(data), len(data)
            comp = zopfli.zlib.compress(data, numiterations=15, blocksplittingmax=0)[2:-4]
            zi.compress_size, zi.header_offset = len(comp), out.tell()
            out.write(zi.FileHeader(zip64=False))
            out.write(comp)
            entries.append(zi)
        offset = out.tell()
        for zi in entries:
            dt = zi.date_time
            date = (dt[0] - 1980) << 9 | dt[1] << 5 | dt[2]
            time = dt[3] << 11 | dt[4] << 5 | dt[5] // 2
            # FileHeader chooses UTF-8 for names outside CP437.
            name, flags = zi._encodeFilenameFlags()
            out.write(struct.pack('<4s6H3I5H2I', b'PK\x01\x02',
                                  zi.create_system << 8 | zi.create_version, zi.extract_version,
                                  flags, 8, time, date, zi.CRC, zi.compress_size, zi.file_size,
                                  len(name), 0, 0, 0, zi.internal_attr, zi.external_attr, zi.header_offset))
            out.write(name)
        size = out.tell() - offset
        out.write(struct.pack('<4s4H2IH', b'PK\x05\x06', 0, 0, len(entries), len(entries), size, offset, 0))
    with zipfile.ZipFile(dst) as archive:
        for path in files_in(bundle):
            if archive.read(path.relative_to(bundle.parent).as_posix()) != path.read_bytes():
                raise ValueError(f'ZIP round trip failed: {path.name}')


if __name__ == '__main__':
    {'payload': payload, 'zip': portable_zip}[sys.argv[1]](Path(sys.argv[2]), Path(sys.argv[3]))
