"""Real macOS package round trips using the Release app."""

import hashlib
from pathlib import Path
import shutil
import plistlib
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
APP = ROOT / 'macos/.build/TailRemote.app'


def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True)


def digest(path):
    return hashlib.sha256(path.read_bytes()).digest()


def app_files(app):
    return {str(p.relative_to(app)): (p.readlink() if p.is_symlink() else digest(p))
            for p in app.rglob('*') if p.is_file() or p.is_symlink()}


@unittest.skipUnless(sys.platform == 'darwin' and APP.exists(), 'Requires a macOS Release app')
class PackageCompressionTest(unittest.TestCase):
    def test_dmg_disk_and_signed_app_round_trip(self):
        with tempfile.TemporaryDirectory(prefix='tailremote-package-test-') as directory:
            temporary = Path(directory)
            stage = temporary / 'stage'
            stage.mkdir()
            shutil.copytree(APP, stage / APP.name, symlinks=True)
            (stage / 'Applications').symlink_to('/Applications')
            original = temporary / 'original.dmg'
            packed = temporary / 'packed.dmg'
            run('hdiutil', 'create', '-volname', 'TailRemote', '-srcfolder', str(stage),
                '-fs', 'HFS+', '-fsargs', '-c c=64,a=16,e=16', '-layout', 'NONE',
                '-format', 'ULMO', str(original))
            shutil.copyfile(original, packed)
            run(sys.executable, str(ROOT / 'macos/repack-dmg.py'), str(packed),
                str(APP / 'Contents/MacOS/TailRemote'))
            def udif(image):
                data = image.read_bytes()
                offset, length = struct.unpack_from('>QQ', data[-512:], 216)
                table = plistlib.loads(data[offset:offset + length])['resource-fork']['blkx'][0]['Data']
                runs = struct.unpack_from('>I', table, 200)[0]
                return length, runs, table[:200], data[-160:-24]
            orig_len, orig_runs, orig_head, orig_tail = udif(original)
            pack_len, pack_runs, pack_head, pack_tail = udif(packed)
            self.assertLessEqual(pack_len, orig_len)
            self.assertLessEqual(pack_runs, orig_runs)
            self.assertEqual((orig_head, orig_tail), (pack_head, pack_tail))
            for image in (original, packed):
                run('hdiutil', 'convert', str(image), '-format', 'UDTO',
                    '-o', str(image.with_suffix('.cdr')))
            self.assertEqual(digest(original.with_suffix('.cdr')), digest(packed.with_suffix('.cdr')))
            run('codesign', '--force', '--sign', '-', '--timestamp=none', str(packed))
            run('codesign', '--verify', '--strict', str(packed))
            run('hdiutil', 'verify', str(packed))
            mount = temporary / 'mount'
            run('hdiutil', 'attach', '-readonly', '-nobrowse', '-mountpoint', str(mount), str(packed))
            try:
                self.assertEqual(app_files(APP), app_files(mount / APP.name))
                self.assertEqual((mount / 'Applications').readlink(), Path('/Applications'))
                run('codesign', '--verify', '--deep', '--strict', str(mount / APP.name))
            finally:
                run('hdiutil', 'detach', str(mount))
            print(f'DMG bytes: original={original.stat().st_size}, signed repack={packed.stat().st_size}')

    def test_zip_ditto_and_tar_round_trip(self):
        with tempfile.TemporaryDirectory(prefix='tailremote-package-test-') as directory:
            temporary = Path(directory)
            archive = temporary / 'app.zip'
            run('ditto', '-c', '-k', '--norsrc', '--noextattr', '--keepParent', str(APP), str(archive))
            run(sys.executable, str(ROOT / 'macos/repack-zip.py'), str(archive))
            run('unzip', '-t', str(archive))
            extracted = temporary / 'zip'
            run('ditto', '-x', '-k', str(archive), str(extracted))
            self.assertEqual(app_files(APP), app_files(extracted / APP.name))
            run('codesign', '--verify', '--deep', '--strict', str(extracted / APP.name))
            tar = temporary / 'app.tar'
            run('tar', '--no-xattrs', '-C', str(APP.parent), '-cf', str(tar), APP.name)
            compressed = subprocess.run(['xz', '--arm64', '--lzma2=preset=9e,lc=2,lp=2', '-c', str(tar)],
                                        check=True, capture_output=True).stdout
            archive_xz = temporary / 'app.tar.xz'
            archive_xz.write_bytes(compressed)
            self.assertEqual(subprocess.run(['xz', '-dc', str(archive_xz)],
                                           check=True, capture_output=True).stdout, tar.read_bytes())
            print(f'ZIP bytes: {archive.stat().st_size}; tar.xz bytes: {len(compressed)}')


if __name__ == '__main__':
    unittest.main()
