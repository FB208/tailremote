"""Verify ZIP and native setup extraction against the same staged release bytes."""
import ctypes
from ctypes import wintypes
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import zipfile


def child_pid(parent):
    class ProcessEntry(ctypes.Structure):
        _fields_ = [('size', wintypes.DWORD), ('usage', wintypes.DWORD),
                    ('pid', wintypes.DWORD), ('heap', ctypes.c_size_t),
                    ('module', wintypes.DWORD), ('threads', wintypes.DWORD),
                    ('parent', wintypes.DWORD), ('priority', wintypes.LONG),
                    ('flags', wintypes.DWORD), ('exe', wintypes.WCHAR * 260)]
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    kernel.Process32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(ProcessEntry)]
    kernel.Process32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(ProcessEntry)]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    snap = kernel.CreateToolhelp32Snapshot(2, 0)
    entry = ProcessEntry()
    entry.size = ctypes.sizeof(entry)
    found = None
    try:
        more = kernel.Process32FirstW(snap, ctypes.byref(entry))
        while more:
            if entry.parent == parent:
                found = entry.pid
                break
            more = kernel.Process32NextW(snap, ctypes.byref(entry))
    finally:
        kernel.CloseHandle(snap)
    return found


def verify(setup, portable):
    with zipfile.ZipFile(portable) as archive:
        expected = {zi.filename: hashlib.sha256(archive.read(zi)).hexdigest()
                    for zi in archive.infolist() if not zi.is_dir()}
        assert all(zi.compress_type == 8 for zi in archive.infolist())
    with tempfile.TemporaryDirectory(prefix='trl2-verify-') as folder:
        root = Path(folder)
        zipout = root / 'zip'
        zipout.mkdir()
        subprocess.run(['tar.exe', '-xf', str(portable), '-C', str(zipout)], check=True)
        for name, digest in expected.items():
            assert hashlib.sha256((zipout / name).read_bytes()).hexdigest() == digest, name
        stagebase = root / 'temp'
        stagebase.mkdir()
        env = dict(os.environ, TEMP=str(stagebase), TMP=str(stagebase))
        process = subprocess.Popen([str(setup)], env=env)
        child = None
        try:
            deadline = time.monotonic() + 40
            while time.monotonic() < deadline:
                child = child_pid(process.pid)
                if child:
                    break
                if process.poll() is not None:
                    raise RuntimeError(f'Setup exited before launching its payload: {process.returncode}')
                time.sleep(0.1)
            assert child, 'Bootstrap did not launch extracted TailRemote.exe'
            stages = list(stagebase.glob('TailRemote-setup-*'))
            assert len(stages) == 1, stages
            stage = stages[0]
            actual = {p.relative_to(stage).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                      for p in stage.rglob('*') if p.is_file()}
            assert actual == expected, 'Setup extracted file hashes differ from ZIP'
            print(f'PASS: native setup extraction and tar.exe ZIP extraction: {len(actual)} SHA-256 matches')
            print(f'setup.exe: {setup.stat().st_size} bytes; zip: {portable.stat().st_size} bytes')
        finally:
            if child:
                subprocess.run(['taskkill', '/PID', str(child), '/T', '/F'], check=False,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()


if __name__ == '__main__':
    verify(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
