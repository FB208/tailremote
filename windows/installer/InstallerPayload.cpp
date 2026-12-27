#include "InstallerInternal.h"
#include "LzmaBcj.h"
#include "TarUnpack.h"
#include "ProtectedFs.h"
#include "WinFs.h"
#include <windows.h>
#include <cstdint>
#include <utility>
#include <vector>

namespace installer {
namespace fs = tv::fs;
constexpr int kPayloadResId = 201;

bool extractProtectedPayloadFromSetupExe(const std::wstring &setupExePath,
                                         std::wstring &stageDirOut,
                                         std::wstring &errOut,
                                         DWORD *winErrOut) {
    if (winErrOut) *winErrOut = 0;
    HMODULE mod = LoadLibraryExW(setupExePath.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE);
    if (!mod) {
        DWORD err = GetLastError();
        if (winErrOut) *winErrOut = err;
        errOut = L"Could not open the installer package.";
        return false;
    }
    struct ModuleGuard {
        HMODULE h = nullptr;
        ~ModuleGuard() { if (h) FreeLibrary(h); }
    } modGuard{mod};
    HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(kPayloadResId), RT_RCDATA);
    HGLOBAL loaded = res ? LoadResource(mod, res) : nullptr;
    DWORD resSize = res ? SizeofResource(mod, res) : 0;
    const void *resData = loaded ? LockResource(loaded) : nullptr;
    if (!resData || resSize == 0) {
        errOut = L"Could not unpack the installer files.";
        return false;
    }

    TrLzmaHeader hdr{};
    if (!TrLzmaParseHeader(static_cast<const uint8_t *>(resData), resSize, &hdr)) {
        errOut = L"Could not unpack the installer files.";
        return false;
    }
    std::vector<uint8_t> tarData(static_cast<size_t>(hdr.uncompressedSize));
    std::vector<uint16_t> workspace((hdr.probsBytes + 1u) / sizeof(uint16_t));
    int okDecomp = TrLzmaBcjDecode(static_cast<const uint8_t *>(resData), resSize,
                                   tarData.data(), tarData.size(),
                                   workspace.data(), workspace.size() * sizeof(uint16_t));
    FreeLibrary(modGuard.h);
    modGuard.h = nullptr;
    if (!okDecomp) {
        errOut = L"Could not unpack the installer files.";
        return false;
    }
    SIZE_T actualSize = tarData.size();

    DWORD createErr = 0;
    std::wstring stageDir = fs::createProtectedStagingDir(L"TailRemote-elev", true, &createErr);
    if (stageDir.empty()) {
        if (winErrOut) *winErrOut = createErr;
        errOut = L"Could not prepare the install folder.";
        return false;
    }
    if (!TrTarExtractStrict(tarData.data(), actualSize, stageDir.c_str(), winErrOut) ||
        fs::hasReparsePointInTree(stageDir)) {
        errOut = L"Could not unpack the installer files.";
        fs::removeAll(stageDir);
        return false;
    }
    stageDirOut = std::move(stageDir);
    return true;
}

} // namespace installer
