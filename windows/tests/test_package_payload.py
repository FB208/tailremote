"""Run codec contracts against generated release payloads and malformed inputs."""
from pathlib import Path
import lzma
import random
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from package_payload import FILTER, encode, pdata_region, portable_zip


def main():
    harness = sys.argv[1]
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        pe = bytearray(1024)
        pe[:2] = b'MZ'
        struct.pack_into('<I', pe, 60, 64)
        pe[64:70] = b'PE\0\0\x64\x86'
        struct.pack_into('<H', pe, 70, 1)
        struct.pack_into('<H', pe, 84, 240)
        struct.pack_into('<H', pe, 88, 0x20b)
        struct.pack_into('<I', pe, 196, 16)
        struct.pack_into('<II', pe, 224, 0x1000, 36)
        pe[328:336] = b'.pdata\0\0'
        struct.pack_into('<III', pe, 340, 0x1000, 512, 512)
        for at, entry in enumerate(((100, 150, 0xfffffff0), (150, 270, 32), (300, 310, 16))):
            struct.pack_into('<III', pe, 512 + at * 12, *entry)
        assert pdata_region(pe) == (512, 3)
        for cut in range(len(pe)):
            region = pdata_region(pe[:cut])
            assert region is None or region == (512, 3)
        invalid = bytearray(pe)
        struct.pack_into('<I', invalid, 524, 99)
        assert pdata_region(invalid) is None
        rng = random.Random(912)
        cases = [(b'x', ()), (b'\x0f\x80\xe8\xe9' * 45, ()),
                 (bytes(pe), ((512, 3),)), (rng.randbytes(900), ())]
        code = b''.join(b'\x90\xe8' + struct.pack('<i', -6 - i * 12) +
                        b'\x0f\x85' + struct.pack('<i', -12 - i * 12) for i in range(150))
        cases.append((code, ()))
        for index, (raw, records) in enumerate(cases):
            rawpath, payload = root / 'raw', root / 'payload'
            rawpath.write_bytes(raw)
            payload.write_bytes(encode(raw, records))
            subprocess.run([harness, '--verify-trl2', str(payload), str(rawpath)], check=True)
            filters = [dict(id=lzma.FILTER_X86), FILTER]
            payload.write_bytes(struct.pack('<4sBIQ', b'TRL1', 48, FILTER['dict_size'], len(raw)) +
                                lzma.compress(raw, format=lzma.FORMAT_RAW, filters=filters))
            subprocess.run([harness, '--verify-trl1', str(payload), str(rawpath)], check=True)
        bundle = root / 'TailRemote'
        bundle.mkdir()
        (bundle / 'TailRemote.exe').write_bytes(pe)
        (bundle / '测试.txt').write_bytes(code)
        portable_zip(bundle, root / 'portable.zip')
        print('PASS: TRL2, TRL1, pdata, fuzz and Zopfli ZIP contracts')


if __name__ == '__main__':
    main()
