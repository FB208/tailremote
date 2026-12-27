import os
import re
import shutil
import subprocess
import tempfile
import textwrap
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
BUILD_DEB_SH = REPO_ROOT / "linux" / "packaging" / "deb" / "build-deb.sh"
SW_ENCODER_C = REPO_ROOT / "linux" / "src" / "encoder" / "tr_encoder_sw.c"


def _write_exe(path: Path, content: str) -> None:
    path.write_text(textwrap.dedent(content).lstrip("\n"), encoding="utf-8")
    path.chmod(0o755)


def _loader_codec_packages() -> tuple[list[str], list[str]]:
    src = SW_ENCODER_C.read_text(encoding="utf-8")
    x264_pkgs = [f"libx264-{v}" for v in re.findall(r'"libx264\.so\.(\d+)"', src)]
    openh264_pkgs = [
        f"libopenh264-{v}" for v in re.findall(r'"libopenh264\.so\.(\d+)"', src)
    ]
    if not x264_pkgs or not openh264_pkgs:
        raise AssertionError("Failed to extract versioned codec SONAMEs from tr_encoder_sw.c")
    return x264_pkgs, openh264_pkgs


def _parse_control(control_text: str) -> dict[str, str]:
    fields: dict[str, str] = {}
    current_key = ""
    for line in control_text.splitlines():
        if not line:
            continue
        if line[0].isspace() and current_key:
            fields[current_key] += "\n" + line
        elif ":" in line:
            key, val = line.split(":", 1)
            current_key = key.strip()
            fields[current_key] = val.strip()
    return fields


class DebPackagingContractTest(unittest.TestCase):
    def _build_control_fields(self, arch: str) -> dict[str, str]:
        with tempfile.TemporaryDirectory(prefix=f"tailremote-deb-{arch}-") as tmp:
            root = Path(tmp)
            stub_bin = root / "stub-bin"
            out_dir = root / "out"
            stub_bin.mkdir()
            out_dir.mkdir()

            dummy_bin = root / "tailremote"
            dummy_bin.write_bytes(b"\x7fELFdummy")
            dummy_bin.chmod(0o755)

            # Dummy binary is not a real ELF; stub strip so build-deb.sh runs cleanly everywhere.
            _write_exe(stub_bin / "strip", "#!/bin/sh\nexit 0\n")

            env = os.environ.copy()
            env["PATH"] = f"{stub_bin}:{env.get('PATH', '')}"

            control_capture = root / "control"
            has_dpkg_deb = shutil.which("dpkg-deb") is not None
            if not has_dpkg_deb:
                _write_exe(
                    stub_bin / "install",
                    """
                    #!/usr/bin/env python3
                    import getopt, os, shutil, sys
                    opts, pos = getopt.getopt(sys.argv[1:], "dDm:")
                    opt_map = dict(opts)
                    mode = int(opt_map["-m"], 8) if "-m" in opt_map else None
                    if "-d" in opt_map:
                        for d in pos:
                            os.makedirs(d, exist_ok=True)
                            if mode is not None:
                                os.chmod(d, mode)
                    else:
                        if "-D" in opt_map:
                            os.makedirs(os.path.dirname(pos[1]), exist_ok=True)
                        shutil.copy2(pos[0], pos[1])
                        if mode is not None:
                            os.chmod(pos[1], mode)
                    """,
                )
                _write_exe(
                    stub_bin / "dpkg-deb",
                    f"""
                    #!/bin/sh
                    if [ "$1" = "--build" ]; then
                        shift
                        while [ $# -gt 2 ]; do shift; done
                        cp "$1/DEBIAN/control" "{control_capture}"
                        printf 'deb' > "$2"
                        exit 0
                    fi
                    if [ "$1" = "--fsys-tarfile" ]; then
                        printf 'tar'
                        exit 0
                    fi
                    exit 0
                    """,
                )
                _write_exe(stub_bin / "xz", "#!/bin/sh\ncat >/dev/null\nprintf 'xz'\n")
                _write_exe(stub_bin / "ar", "#!/bin/sh\nexit 0\n")

            proc = subprocess.run(
                [
                    "bash",
                    str(BUILD_DEB_SH),
                    "--binary",
                    str(dummy_bin),
                    "--version",
                    "2.5.0",
                    "--arch",
                    arch,
                    "--out-dir",
                    str(out_dir),
                    "--source-dir",
                    str(REPO_ROOT),
                ],
                env=env,
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(
                proc.returncode,
                0,
                f"build-deb.sh failed for {arch}:\nSTDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}",
            )

            deb_path = out_dir / f"tailremote_2.5.0_{arch}.deb"
            self.assertTrue(deb_path.is_file(), f"Expected .deb at {deb_path}")

            if has_dpkg_deb:
                ctrl = subprocess.run(
                    ["dpkg-deb", "--field", str(deb_path)],
                    capture_output=True,
                    text=True,
                    check=True,
                ).stdout
                return _parse_control(ctrl)
            return _parse_control(control_capture.read_text(encoding="utf-8"))

    def test_recommends_cover_all_loader_sw_codec_sonames(self) -> None:
        x264_pkgs, openh264_pkgs = _loader_codec_packages()
        expected_chain = " | ".join(x264_pkgs + openh264_pkgs)

        for arch in ("amd64", "arm64"):
            with self.subTest(arch=arch):
                fields = self._build_control_fields(arch)
                self.assertEqual(fields.get("Architecture"), arch)

                depends = fields.get("Depends", "")
                self.assertNotIn("libx264-", depends)
                self.assertNotIn("libopenh264-", depends)

                recommends_items = [
                    item.strip() for item in fields.get("Recommends", "").split(",")
                ]
                self.assertIn(expected_chain, recommends_items)
                if arch == "amd64":
                    self.assertIn("intel-media-va-driver", recommends_items)
                else:
                    self.assertNotIn("intel-media-va-driver", recommends_items)


if __name__ == "__main__":
    unittest.main()
