#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdint.h>
#include "LzmaBcj.h"
#include "TarUnpack.h"

#define PAYLOAD_RES_ID 201

/* Minimal CRT-free memory helpers */
#pragma function(memset)
void *memset(void *dst, int val, size_t len) {
    unsigned char *p = (unsigned char *)dst;
    while (len--) *p++ = (unsigned char)val;
    return dst;
}

#pragma function(memcpy)
void *memcpy(void *dst, const void *src, size_t len) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (len--) *d++ = *s++;
    return dst;
}

static size_t wlen(const wchar_t *s) {
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}

static int wcat_checked(wchar_t *dst, size_t cap, const wchar_t *src) {
    size_t d = wlen(dst);
    size_t i = 0;
    while (src[i]) {
        if (d + 1 >= cap) return 0;
        dst[d++] = src[i++];
    }
    dst[d] = 0;
    return 1;
}

static int wcat_quoted(wchar_t *dst, size_t cap, const wchar_t *arg) {
    size_t d = wlen(dst);
    if (d + 1 >= cap) return 0;
    dst[d++] = L'"';
    for (size_t i = 0; arg[i]; ++i) {
        size_t bs = 0;
        while (arg[i] == L'\\') {
            ++bs;
            ++i;
        }
        if (arg[i] == 0) {
            for (size_t k = 0; k < bs * 2; ++k) {
                if (d + 1 >= cap) return 0;
                dst[d++] = L'\\';
            }
            break;
        } else if (arg[i] == L'"') {
            for (size_t k = 0; k < bs * 2 + 1; ++k) {
                if (d + 1 >= cap) return 0;
                dst[d++] = L'\\';
            }
            if (d + 1 >= cap) return 0;
            dst[d++] = L'"';
        } else {
            for (size_t k = 0; k < bs; ++k) {
                if (d + 1 >= cap) return 0;
                dst[d++] = L'\\';
            }
            if (d + 1 >= cap) return 0;
            dst[d++] = arg[i];
        }
    }
    if (d + 2 >= cap) return 0;
    dst[d++] = L'"';
    dst[d] = 0;
    return 1;
}

static void wappend_u64(wchar_t *dst, size_t cap, uint64_t v) {
    wchar_t tmp[24];
    int n = 0;
    if (v == 0) {
        tmp[n++] = L'0';
    } else {
        while (v && n < 23) {
            tmp[n++] = (wchar_t)(L'0' + (v % 10));
            v /= 10;
        }
    }
    size_t d = wlen(dst);
    while (n > 0 && d + 1 < cap) dst[d++] = tmp[--n];
    dst[d] = 0;
}

static int is_silent_cmdline(const wchar_t *cmd) {
    if (!cmd) return 0;
    for (const wchar_t *p = cmd; *p; ++p) {
        if (*p == L'/' || *p == L'-') {
            const wchar_t *q = p + 1;
            if ((q[0] == L'S' || q[0] == L's') && (q[1] == 0 || q[1] == L' ')) return 1;
            if ((q[0] == L'Q' || q[0] == L'q') && (q[1] == 0 || q[1] == L' ')) return 1;
            if ((q[0] == L'V' || q[0] == L'v') && (q[1] == L'E' || q[1] == L'e') &&
                (q[2] == L'R' || q[2] == L'r') && (q[3] == L'Y' || q[3] == L'y')) return 1;
            if ((q[0] == L'-') && (q[1] == L's' || q[1] == L'S') &&
                (q[2] == L'i' || q[2] == L'I') && (q[3] == L'l' || q[3] == L'L')) return 1;
            if ((q[0] == L'S' || q[0] == L's') && (q[1] == L'I' || q[1] == L'i') &&
                (q[2] == L'L' || q[2] == L'l') && (q[3] == L'E' || q[3] == L'e')) return 1;
            if ((q[0] == L'Q' || q[0] == L'q') && (q[1] == L'U' || q[1] == L'u') &&
                (q[2] == L'I' || q[2] == L'i') && (q[3] == L'E' || q[3] == L'e')) return 1;
        }
    }
    return 0;
}

static const wchar_t *skip_argv0(const wchar_t *cmd) {
    if (!cmd) return L"";
    while (*cmd == L' ' || *cmd == L'\t') ++cmd;
    if (*cmd == L'"') {
        ++cmd;
        while (*cmd && *cmd != L'"') ++cmd;
        if (*cmd == L'"') ++cmd;
    } else {
        while (*cmd && *cmd != L' ' && *cmd != L'\t') ++cmd;
    }
    while (*cmd == L' ' || *cmd == L'\t') ++cmd;
    return cmd;
}

static void fail_msg(const wchar_t *msg, int silent) {
    if (!silent) MessageBoxW(NULL, msg, L"TailRemote Setup", MB_OK | MB_ICONERROR);
}

static void remove_tree(const wchar_t *dir) {
    DWORD dirAttr = GetFileAttributesW(dir);
    if (dirAttr == INVALID_FILE_ATTRIBUTES) return;
    if (dirAttr & FILE_ATTRIBUTE_REPARSE_POINT) {
        RemoveDirectoryW(dir);
        return;
    }
    HANDLE heap = GetProcessHeap();
    wchar_t *pattern = (wchar_t *)HeapAlloc(heap, 0, 1024 * sizeof(wchar_t));
    wchar_t *child = (wchar_t *)HeapAlloc(heap, 0, 1024 * sizeof(wchar_t));
    if (!pattern || !child) {
        if (pattern) HeapFree(heap, 0, pattern);
        if (child) HeapFree(heap, 0, child);
        return;
    }
    pattern[0] = 0;
    if (wcat_checked(pattern, 1024, dir) && wcat_checked(pattern, 1024, L"\\*")) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pattern, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if ((fd.cFileName[0] == L'.' && fd.cFileName[1] == 0) ||
                    (fd.cFileName[0] == L'.' && fd.cFileName[1] == L'.' && fd.cFileName[2] == 0)) {
                    continue;
                }
                child[0] = 0;
                if (!wcat_checked(child, 1024, dir) || !wcat_checked(child, 1024, L"\\") ||
                    !wcat_checked(child, 1024, fd.cFileName)) {
                    continue;
                }
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
                        RemoveDirectoryW(child);
                    } else {
                        remove_tree(child);
                    }
                } else {
                    SetFileAttributesW(child, FILE_ATTRIBUTE_NORMAL);
                    DeleteFileW(child);
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    HeapFree(heap, 0, child);
    HeapFree(heap, 0, pattern);
    SetFileAttributesW(dir, FILE_ATTRIBUTE_NORMAL);
    RemoveDirectoryW(dir);
}

void WINAPI wWinMainCRTStartup(void) {
    const wchar_t *fullCmd = GetCommandLineW();
    const wchar_t *extraArgs = skip_argv0(fullCmd);
    int silent = is_silent_cmdline(extraArgs);

    static wchar_t selfSetupExe[MAX_PATH];
    DWORD selfLen = GetModuleFileNameW(NULL, selfSetupExe, MAX_PATH);
    if (selfLen == 0 || selfLen >= MAX_PATH) {
        fail_msg(L"Could not resolve installer executable path.", silent);
        ExitProcess(1);
    }

    HRSRC res = FindResourceW(NULL, MAKEINTRESOURCEW(PAYLOAD_RES_ID), RT_RCDATA);
    if (!res) {
        fail_msg(L"Installer payload missing (build via windows/release.ps1).", silent);
        ExitProcess(1);
    }
    HGLOBAL loaded = LoadResource(NULL, res);
    DWORD resSize = SizeofResource(NULL, res);
    const void *resData = loaded ? LockResource(loaded) : NULL;
    if (!resData || resSize == 0) {
        fail_msg(L"Could not load embedded installer payload.", silent);
        ExitProcess(1);
    }

    TrLzmaHeader hdr;
    if (!TrLzmaParseHeader((const uint8_t *)resData, resSize, &hdr)) {
        fail_msg(L"Corrupted installer payload.", silent);
        ExitProcess(1);
    }
    SIZE_T tarSize = (SIZE_T)hdr.uncompressedSize;
    uint8_t *tarBuf = (uint8_t *)VirtualAlloc(NULL, tarSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    void *workspace = VirtualAlloc(NULL, hdr.probsBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!tarBuf || !workspace) {
        if (tarBuf) VirtualFree(tarBuf, 0, MEM_RELEASE);
        if (workspace) VirtualFree(workspace, 0, MEM_RELEASE);
        fail_msg(L"Out of memory while extracting installer.", silent);
        ExitProcess(1);
    }
    int dOk = TrLzmaBcjDecode((const uint8_t *)resData, resSize, tarBuf, tarSize, workspace, hdr.probsBytes);
    VirtualFree(workspace, 0, MEM_RELEASE);
    if (!dOk) {
        VirtualFree(tarBuf, 0, MEM_RELEASE);
        fail_msg(L"Failed to decompress installer payload.", silent);
        ExitProcess(1);
    }
    SIZE_T actualSize = tarSize;

    static wchar_t tmpBase[MAX_PATH];
    DWORD tmpLen = GetTempPathW(MAX_PATH, tmpBase);
    if (tmpLen == 0 || tmpLen >= MAX_PATH - 64) {
        VirtualFree(tarBuf, 0, MEM_RELEASE);
        fail_msg(L"Could not locate temporary directory.", silent);
        ExitProcess(1);
    }

    static wchar_t stageDir[512];
    int createdDir = 0;
    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    uint64_t nonce = ((uint64_t)GetCurrentProcessId() << 32) ^ (uint64_t)qpc.QuadPart ^ (uint64_t)GetTickCount64();
    for (uint64_t attempt = 0; attempt < 32; ++attempt) {
        stageDir[0] = 0;
        if (!wcat_checked(stageDir, 512, tmpBase) ||
            !wcat_checked(stageDir, 512, L"TailRemote-setup-")) {
            break;
        }
        wappend_u64(stageDir, 512, nonce + attempt * 0x9E3779B97F4A7C15ULL);
        if (CreateDirectoryW(stageDir, NULL)) {
            createdDir = 1;
            break;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS) break;
    }
    if (!createdDir) {
        VirtualFree(tarBuf, 0, MEM_RELEASE);
        fail_msg(L"Could not create temporary staging directory.", silent);
        ExitProcess(1);
    }

    int ok = TrTarExtractStrict(tarBuf, actualSize, stageDir, NULL);
    VirtualFree(tarBuf, 0, MEM_RELEASE);
    if (!ok) {
        remove_tree(stageDir);
        fail_msg(L"Failed to extract installer files.", silent);
        ExitProcess(1);
    }

    static wchar_t payloadDir[640];
    payloadDir[0] = 0;
    wcat_checked(payloadDir, 640, stageDir);
    wcat_checked(payloadDir, 640, L"\\TailRemote");

    static wchar_t exePath[700];
    exePath[0] = 0;
    wcat_checked(exePath, 700, payloadDir);
    wcat_checked(exePath, 700, L"\\TailRemote.exe");

    if (GetFileAttributesW(exePath) == INVALID_FILE_ATTRIBUTES) {
        payloadDir[0] = 0;
        wcat_checked(payloadDir, 640, stageDir);
        exePath[0] = 0;
        wcat_checked(exePath, 700, payloadDir);
        wcat_checked(exePath, 700, L"\\TailRemote.exe");
    }

    size_t extraLen = extraArgs ? wlen(extraArgs) : 0;
    /* Worst-case quoting doubles every char plus overhead */
    size_t cmdCap = wlen(exePath) * 2 + wlen(selfSetupExe) * 2 + wlen(payloadDir) * 2 + extraLen + 128;
    HANDLE heap = GetProcessHeap();
    wchar_t *childCmd = (wchar_t *)HeapAlloc(heap, HEAP_ZERO_MEMORY, cmdCap * sizeof(wchar_t));
    if (!childCmd) {
        remove_tree(stageDir);
        fail_msg(L"Out of memory launching installer.", silent);
        ExitProcess(1);
    }

    int cmdOk = wcat_quoted(childCmd, cmdCap, exePath) &&
                wcat_checked(childCmd, cmdCap, L" --setup --from-bootstrap --setup-exe ") &&
                wcat_quoted(childCmd, cmdCap, selfSetupExe) &&
                wcat_checked(childCmd, cmdCap, L" --payload-dir ") &&
                wcat_quoted(childCmd, cmdCap, payloadDir);
    if (cmdOk && extraLen > 0) {
        cmdOk = wcat_checked(childCmd, cmdCap, L" ") && wcat_checked(childCmd, cmdCap, extraArgs);
    }

    DWORD exitCode = 1;
    if (!cmdOk) {
        fail_msg(L"Installer command line is too long.", silent);
    } else {
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof(si));
        memset(&pi, 0, sizeof(pi));
        si.cb = sizeof(si);
        if (CreateProcessW(exePath, childCmd, NULL, NULL, FALSE, 0, NULL, payloadDir, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, INFINITE);
            GetExitCodeProcess(pi.hProcess, &exitCode);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        } else {
            fail_msg(L"Could not launch TailRemote installer.", silent);
        }
    }

    HeapFree(heap, 0, childCmd);
    remove_tree(stageDir);
    ExitProcess(exitCode);
}
