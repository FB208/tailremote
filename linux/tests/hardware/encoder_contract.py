import json
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile


def run(args):
    return subprocess.run(args, check=True, capture_output=True).stdout


if not shutil.which("ffmpeg") or not shutil.which("ffprobe"):
    sys.exit(77)
with tempfile.TemporaryDirectory(prefix="tailremote-color-") as folder:
    folder = pathlib.Path(folder)
    for mode in (1, 2, 0, 3):
        pixels = 512 * 256
        if mode == 0:
            raw = bytes((64, 128, 192, 255)) * pixels
        elif mode in (1, 3):
            raw = struct.pack("<I", 256 | 512 << 10 | 768 << 20 | 3 << 30) * pixels
        else:
            raw = struct.pack("<H", 512 << 6) * pixels
            raw += struct.pack("<HH", 512 << 6, 512 << 6) * (pixels // 4)
        source, stream = folder / "input.raw", folder / "output.hevc"
        source.write_bytes(raw)
        rc = subprocess.run([sys.argv[1], str(mode), str(source), str(stream)]).returncode
        if rc == 77:
            if mode == 3:
                print("DMA-BUF contract skipped: GBM unavailable")
                continue
            sys.exit(77)
        assert rc == 0, rc
        meta = json.loads(run(["ffprobe", "-v", "error", "-show_streams", "-of", "json", str(stream)]))["streams"][0]
        assert meta["profile"] == ("Main 10" if mode else "Main"), meta
        assert meta["color_range"] == "tv", meta
        assert meta["color_space"] == ("bt2020nc" if mode else "bt709"), meta
        assert meta["color_transfer"] == ("smpte2084" if mode else "iec61966-2-1"), meta
        assert meta["color_primaries"] == ("bt2020" if mode else "bt709"), meta
        trace = subprocess.run(["ffmpeg", "-v", "trace", "-i", str(stream), "-c", "copy",
            "-bsf:v", "trace_headers", "-f", "null", "-"], capture_output=True, check=True).stderr.decode()
        for field, value in [("general_profile_idc", 2 if mode else 1), ("colour_primaries", 9 if mode else 1),
                             ("transfer_characteristics", 16 if mode else 13), ("matrix_coefficients", 9 if mode else 1)]:
            matches = re.findall(r"\b" + field + r"\s+[^\n]*= (\d+)", trace)
            assert matches and all(int(v) == value for v in matches), (field, matches)
        assert meta["pix_fmt"] == ("yuv420p10le" if mode else "yuv420p"), meta
        for field in ("bit_depth_luma_minus8", "bit_depth_chroma_minus8", "video_full_range_flag"):
            matches = re.findall(r"\b" + field + r"\s+[^\n]*= (\d+)", trace)
            value = 0 if field == "video_full_range_flag" or not mode else 2
            assert matches and all(int(v) == value for v in matches), (field, matches)
        print(f"mode={mode} profile={meta['profile']} depth={10 if mode else 8} range=tv "
              f"CICP={'9/16/9' if mode else '1/13/1'}")
