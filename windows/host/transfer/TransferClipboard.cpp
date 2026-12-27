#include "Transfer.h"
#include "TransferInternal.h"
#include "media/DesktopSync.h"
#include "I18n.h"
#include "WinFs.h"
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>

namespace tv {
using namespace transfer_detail;

namespace {
using Microsoft::WRL::ComPtr;

struct ScopedHGlobal {
    HGLOBAL h = nullptr;
    ScopedHGlobal() = default;
    explicit ScopedHGlobal(HGLOBAL handle) : h(handle) {}
    ~ScopedHGlobal() { if (h) GlobalFree(h); }
    ScopedHGlobal(const ScopedHGlobal&) = delete;
    ScopedHGlobal& operator=(const ScopedHGlobal&) = delete;
    ScopedHGlobal(ScopedHGlobal&& o) noexcept : h(o.h) { o.h = nullptr; }
    ScopedHGlobal& operator=(ScopedHGlobal&& o) noexcept {
        if (this != &o) { if (h) GlobalFree(h); h = o.h; o.h = nullptr; }
        return *this;
    }
    explicit operator bool() const { return h != nullptr; }
    HGLOBAL release() { HGLOBAL out = h; h = nullptr; return out; }
};

struct ClipboardOwner {
    HWND hwnd = nullptr;
    ClipboardOwner() {
        hwnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    }
    ~ClipboardOwner() {
        if (hwnd) DestroyWindow(hwnd);
    }
    ClipboardOwner(const ClipboardOwner&) = delete;
    ClipboardOwner& operator=(const ClipboardOwner&) = delete;
};

struct ScopedClipboardLock {
    std::unique_lock<std::mutex> opLock;
    bool open = false;
    ScopedClipboardLock() = default;
    ScopedClipboardLock(std::unique_lock<std::mutex> lock, bool isOpen)
        : opLock(std::move(lock)), open(isOpen) {}
    ~ScopedClipboardLock() {
        if (open) CloseClipboard();
    }
    ScopedClipboardLock(const ScopedClipboardLock&) = delete;
    ScopedClipboardLock& operator=(const ScopedClipboardLock&) = delete;
    ScopedClipboardLock(ScopedClipboardLock&& o) noexcept
        : opLock(std::move(o.opLock)), open(o.open) {
        o.open = false;
    }
    explicit operator bool() const { return open; }
    void reset() {
        if (open) {
            CloseClipboard();
            open = false;
        }
        if (opLock.owns_lock()) opLock.unlock();
    }
};

ScopedClipboardLock acquireClipboard(std::mutex& clipboardMutex, HWND owner = nullptr, int maxAttempts = 6) {
    for (int i = 0; i < maxAttempts; ++i) {
        std::unique_lock<std::mutex> lock(clipboardMutex);
        if (OpenClipboard(owner)) {
            return ScopedClipboardLock(std::move(lock), true);
        }
        lock.unlock();
        if (i + 1 < maxAttempts) Sleep(10);
    }
    return {};
}

bool isConcealedClipboard() {
    static const UINT kFmtExclude = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    if (kFmtExclude != 0 && IsClipboardFormatAvailable(kFmtExclude)) {
        return true;
    }
    static const UINT kFmtCanHistory = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    if (kFmtCanHistory != 0 && IsClipboardFormatAvailable(kFmtCanHistory)) {
        if (HANDLE h = GetClipboardData(kFmtCanHistory)) {
            if (GlobalSize(h) >= sizeof(DWORD)) {
                if (const auto* val = static_cast<const DWORD*>(GlobalLock(h))) {
                    const DWORD allowed = *val;
                    GlobalUnlock(h);
                    if (allowed == 0) return true;
                }
            }
        }
    }
    return false;
}

ClipboardTextStatus readBoundedClipboardText(HANDLE h, std::string& out) {
    out.clear();
    if (!h) return ClipboardTextStatus::Empty;
    const size_t maxWchars = static_cast<size_t>(GlobalSize(h)) / sizeof(wchar_t);
    const auto* wptr = static_cast<const wchar_t*>(GlobalLock(h));
    if (!wptr) return ClipboardTextStatus::Empty;
    struct UnlockGuard { HANDLE h; ~UnlockGuard() { GlobalUnlock(h); } } unlock{h};
    return decodeBoundedUtf16ToUtf8(wptr, maxWchars, Transfer::kMaxClipboardTextBytes, out);
}

bool htmlContainsMedia(std::string_view html) {
    std::string lower;
    lower.reserve(html.size());
    for (unsigned char c : html) {
        lower.push_back(static_cast<char>(std::tolower(c)));
    }
    if (lower.find("data:image/") != std::string::npos) return true;
    static constexpr std::string_view kTags[] = {
        "<img", "<svg", "<picture", "<canvas", "<video", "<object"
    };
    for (auto tag : kTags) {
        size_t pos = 0;
        while ((pos = lower.find(tag, pos)) != std::string::npos) {
            size_t end = pos + tag.size();
            if (end >= lower.size()) return true;
            unsigned char next = static_cast<unsigned char>(lower[end]);
            if (!std::isalnum(next) && next != '_' && next != '-') return true;
            pos = end;
        }
    }
    return false;
}

std::string formatCfHtml(const std::string& html) {
    constexpr std::string_view kPrefix = "<!--StartFragment-->";
    constexpr std::string_view kSuffix = "<!--EndFragment-->";
    char header[160];
    int headerLen = std::snprintf(
        header, sizeof(header),
        "Version:0.9\r\nStartHTML:%010zu\r\nEndHTML:%010zu\r\nStartFragment:%010zu\r\nEndFragment:%010zu\r\n",
        size_t{0}, size_t{0}, size_t{0}, size_t{0});
    if (headerLen <= 0) return {};
    const size_t startHtml = static_cast<size_t>(headerLen);
    const size_t startFragment = startHtml + kPrefix.size();
    const size_t endFragment = startFragment + html.size();
    const size_t endHtml = endFragment + kSuffix.size();
    std::snprintf(
        header, sizeof(header),
        "Version:0.9\r\nStartHTML:%010zu\r\nEndHTML:%010zu\r\nStartFragment:%010zu\r\nEndFragment:%010zu\r\n",
        startHtml, endHtml, startFragment, endFragment);
    std::string out;
    out.reserve(endHtml);
    out.append(header, startHtml);
    out.append(kPrefix);
    out.append(html);
    out.append(kSuffix);
    return out;
}

struct DecodedClipboardImage {
    ScopedHGlobal dibv5;
    ScopedHGlobal png;
    UINT pngFormat = 0;
};

constexpr size_t kMaxEncodedClipboardImageBytes = 32u * 1024u * 1024u;
constexpr uint64_t kMaxDecodedClipboardImageBytes = 64u * 1024u * 1024u;

bool isImageExtension(const std::wstring& path) {
    auto ext = fs::extension(path);
    for (auto& ch : ext) ch = static_cast<wchar_t>(std::towlower(ch));
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".webp" || ext == L".gif" || ext == L".bmp";
}

std::vector<BYTE> readBoundedFileBytes(const std::wstring& path, size_t maxBytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    struct HandleGuard { HANDLE h; ~HandleGuard() { CloseHandle(h); } } guard{h};
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0)
        return {};
    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(h, &fileSize) || fileSize.QuadPart <= 0 || static_cast<uint64_t>(fileSize.QuadPart) > maxBytes)
        return {};
    const size_t size = static_cast<size_t>(fileSize.QuadPart);
    std::vector<BYTE> buf(size);
    size_t offset = 0;
    while (offset < size) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(size - offset, 1u << 20));
        DWORD got = 0;
        if (!ReadFile(h, buf.data() + offset, chunk, &got, nullptr) || got == 0) return {};
        offset += got;
    }
    return buf;
}

DecodedClipboardImage prepareClipboardImage(const std::wstring& path) {
    DecodedClipboardImage out;
    static std::mutex imageDecodeMutex;
    std::lock_guard decodeLock(imageDecodeMutex);

    // Single bounded file open/read used for both WIC decode and optional PNG clipboard publication.
    auto encoded = readBoundedFileBytes(path, kMaxEncodedClipboardImageBytes);
    if (encoded.empty()) return out;

    HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninit = (coHr == S_OK || coHr == S_FALSE);
    struct CoGuard { bool active; ~CoGuard() { if (active) CoUninitialize(); } } coGuard{uninit};
    if (FAILED(coHr) && coHr != RPC_E_CHANGED_MODE) return out;

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
        return out;
    ComPtr<IWICStream> wicStream;
    if (FAILED(factory->CreateStream(&wicStream))) return out;
    if (FAILED(wicStream->InitializeFromMemory(encoded.data(), static_cast<DWORD>(encoded.size()))))
        return out;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(wicStream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)))
        return out;
    GUID containerFormat{};
    const bool isPngContainer = SUCCEEDED(decoder->GetContainerFormat(&containerFormat)) &&
                                InlineIsEqualGUID(containerFormat, GUID_ContainerFormatPng);

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return out;
    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0 || w > 16384 || h > 16384) return out;
    const uint64_t pixelBytes = static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * 4u;
    if (pixelBytes > kMaxDecodedClipboardImageBytes) return out;

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter))) return out;
    if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return out;

    ComPtr<IWICBitmapFlipRotator> flipper;
    if (FAILED(factory->CreateBitmapFlipRotator(&flipper))) return out;
    if (FAILED(flipper->Initialize(converter.Get(), WICBitmapTransformFlipVertical))) return out;

    const size_t totalBytes = sizeof(BITMAPV5HEADER) + static_cast<size_t>(pixelBytes);
    ScopedHGlobal mem(GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, totalBytes));
    if (!mem) return out;
    auto* hdr = static_cast<BITMAPV5HEADER*>(GlobalLock(mem.h));
    if (!hdr) return out;
    hdr->bV5Size = sizeof(BITMAPV5HEADER);
    hdr->bV5Width = static_cast<LONG>(w);
    hdr->bV5Height = static_cast<LONG>(h); // positive = bottom-up DIBV5
    hdr->bV5Planes = 1;
    hdr->bV5BitCount = 32;
    hdr->bV5Compression = BI_BITFIELDS;
    hdr->bV5SizeImage = static_cast<DWORD>(pixelBytes);
    hdr->bV5RedMask   = 0x00FF0000u;
    hdr->bV5GreenMask = 0x0000FF00u;
    hdr->bV5BlueMask  = 0x000000FFu;
    hdr->bV5AlphaMask = 0xFF000000u;
    hdr->bV5CSType    = LCS_sRGB;
    hdr->bV5Intent    = LCS_GM_IMAGES;
    auto* dst = reinterpret_cast<BYTE*>(hdr + 1);
    const HRESULT copyHr = flipper->CopyPixels(nullptr, w * 4u, static_cast<UINT>(pixelBytes), dst);
    GlobalUnlock(mem.h);
    if (FAILED(copyHr)) return out;

    out.dibv5 = std::move(mem);
    if (isPngContainer) {
        out.pngFormat = RegisterClipboardFormatW(L"PNG");
        if (out.pngFormat != 0) {
            ScopedHGlobal pngMem(GlobalAlloc(GMEM_MOVEABLE, encoded.size()));
            if (pngMem) {
                if (void* ptr = GlobalLock(pngMem.h)) {
                    std::memcpy(ptr, encoded.data(), encoded.size());
                    GlobalUnlock(pngMem.h);
                    out.png = std::move(pngMem);
                }
            }
        }
    }
    return out;
}

// 校验内存块是否为合法 PNG 流，并定位至 IEND 块末尾以剥离多余对齐字节
size_t validPngLength(const uint8_t* p, size_t cap) {
    static constexpr uint8_t kSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (cap < 33 || std::memcmp(p, kSig, 8) != 0) return 0;
    size_t pos = 8;
    while (pos + 12 <= cap) {
        const uint32_t len = (static_cast<uint32_t>(p[pos]) << 24) |
                             (static_cast<uint32_t>(p[pos + 1]) << 16) |
                             (static_cast<uint32_t>(p[pos + 2]) << 8) |
                             static_cast<uint32_t>(p[pos + 3]);
        if (len > cap - pos - 12) return 0;
        const bool isEnd = std::memcmp(p + pos + 4, "IEND", 4) == 0;
        pos += 12 + static_cast<size_t>(len);
        if (isEnd) return pos;
    }
    return 0;
}

// 使用 WIC 将任意图像源编码为内存中的 PNG 字节流，并修正 GDI 全零透明通道位图
std::string encodeWicSourceToPng(IWICImagingFactory* factory, IWICBitmapSource* source) {
    UINT w = 0, h = 0;
    if (FAILED(source->GetSize(&w, &h)) || w == 0 || h == 0 || w > 16384 || h > 16384) return {};
    const uint64_t pixelBytes = static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * 4u;
    if (pixelBytes > kMaxDecodedClipboardImageBytes) return {};

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter))) return {};
    if (FAILED(converter->Initialize(source, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                     nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return {};
    }

    std::vector<BYTE> bgra(static_cast<size_t>(pixelBytes));
    if (FAILED(converter->CopyPixels(nullptr, w * 4u, static_cast<UINT>(bgra.size()), bgra.data()))) return {};

    bool anyAlpha = false;
    for (size_t i = 3; i < bgra.size(); i += 4) {
        if (bgra[i] != 0) {
            anyAlpha = true;
            break;
        }
    }
    if (!anyAlpha) {
        for (size_t i = 3; i < bgra.size(); i += 4) bgra[i] = 0xFF;
    }

    ComPtr<IWICBitmap> memBmp;
    if (FAILED(factory->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppBGRA, w * 4u,
                                               static_cast<UINT>(bgra.size()), bgra.data(), &memBmp))) {
        return {};
    }

    ComPtr<IStream> outStream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &outStream))) return {};
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))) return {};
    if (FAILED(encoder->Initialize(outStream.Get(), WICBitmapEncoderNoCache))) return {};
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(encoder->CreateNewFrame(&frame, nullptr))) return {};
    if (FAILED(frame->Initialize(nullptr))) return {};
    if (FAILED(frame->SetSize(w, h))) return {};
    WICPixelFormatGUID outFmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&outFmt))) return {};
    if (FAILED(frame->WriteSource(memBmp.Get(), nullptr))) return {};
    if (FAILED(frame->Commit()) || FAILED(encoder->Commit())) return {};

    STATSTG stat{};
    if (FAILED(outStream->Stat(&stat, STATFLAG_NONAME)) ||
        stat.cbSize.QuadPart == 0 ||
        stat.cbSize.QuadPart > kMaxEncodedClipboardImageBytes) {
        return {};
    }
    HGLOBAL hMem = nullptr;
    if (FAILED(GetHGlobalFromStream(outStream.Get(), &hMem)) || !hMem) return {};
    const auto* outPtr = static_cast<const char*>(GlobalLock(hMem));
    if (!outPtr) return {};
    std::string png(outPtr, static_cast<size_t>(stat.cbSize.QuadPart));
    GlobalUnlock(hMem);
    return png;
}

// 为剪贴板 DIB/DIBV5 内存块补齐 14 字节 BMP 文件头以便交由 WIC 解码
bool wrapDibAsBmpBuffer(const BYTE* dib, size_t dibSize, std::vector<BYTE>& outBmp) {
    if (dibSize < sizeof(BITMAPCOREHEADER) || dibSize > kMaxDecodedClipboardImageBytes + 4096) return false;
    const DWORD hdrSize = *reinterpret_cast<const DWORD*>(dib);
    if (hdrSize < sizeof(BITMAPCOREHEADER) || hdrSize > dibSize) return false;

    DWORD extraBytes = 0;
    if (hdrSize == sizeof(BITMAPCOREHEADER)) {
        const auto* core = reinterpret_cast<const BITMAPCOREHEADER*>(dib);
        if (core->bcBitCount <= 8 && core->bcBitCount > 0) extraBytes = (1u << core->bcBitCount) * 3u;
    } else if (hdrSize >= sizeof(BITMAPINFOHEADER)) {
        const auto* bih = reinterpret_cast<const BITMAPINFOHEADER*>(dib);
        if (hdrSize == sizeof(BITMAPINFOHEADER)) {
            if (bih->biCompression == BI_BITFIELDS) extraBytes += 12u;
            else if (bih->biCompression == 6u) extraBytes += 16u;
        }
        if (bih->biClrUsed > 0 && bih->biClrUsed <= 256) {
            extraBytes += bih->biClrUsed * 4u;
        } else if (bih->biBitCount > 0 && bih->biBitCount <= 8) {
            extraBytes += (1u << bih->biBitCount) * 4u;
        }
    }
    const size_t offBits = sizeof(BITMAPFILEHEADER) + static_cast<size_t>(hdrSize) + extraBytes;
    const size_t totalSize = sizeof(BITMAPFILEHEADER) + dibSize;
    if (offBits > totalSize || totalSize > 0xFFFFFFFFull) return false;

    BITMAPFILEHEADER bfh{};
    bfh.bfType = 0x4D42; // 'BM'
    bfh.bfSize = static_cast<DWORD>(totalSize);
    bfh.bfOffBits = static_cast<DWORD>(offBits);
    outBmp.resize(totalSize);
    std::memcpy(outBmp.data(), &bfh, sizeof(bfh));
    std::memcpy(outBmp.data() + sizeof(bfh), dib, dibSize);
    return true;
}

void appendLE16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void appendLE32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void appendLE64(std::vector<uint8_t>& out, uint64_t v) {
    appendLE32(out, static_cast<uint32_t>(v & 0xFFFFFFFFu));
    appendLE32(out, static_cast<uint32_t>(v >> 32));
}

std::vector<uint8_t> makeClipboardRichFrame() {
    return {0x15u};
}

// 构造被控端剪贴板图片就绪的单字节二进制通知帧（0x7F，避让上游 0x17 文本焦点帧）
std::vector<uint8_t> makeClipboardImageFrame() {
    return {0x7Fu};
}

} // namespace

namespace transfer_detail {

// 从已打开的 Windows 剪贴板中提取图片并统一转换为 PNG 字节流
std::string extractOpenClipboardPng() {
    static const UINT kFmtPng = RegisterClipboardFormatW(L"PNG");
    static const UINT kFmtImagePng = RegisterClipboardFormatW(L"image/png");
    const UINT pngFmts[] = {kFmtPng, kFmtImagePng};
    for (UINT fmt : pngFmts) {
        if (fmt == 0 || !IsClipboardFormatAvailable(fmt)) continue;
        HANDLE h = GetClipboardData(fmt);
        if (!h) continue;
        const SIZE_T sz = GlobalSize(h);
        if (sz < 33 || sz > kMaxEncodedClipboardImageBytes) continue;
        if (const auto* ptr = static_cast<const uint8_t*>(GlobalLock(h))) {
            const size_t pngLen = validPngLength(ptr, sz);
            std::string out;
            if (pngLen > 0) out.assign(reinterpret_cast<const char*>(ptr), pngLen);
            GlobalUnlock(h);
            if (!out.empty()) return out;
        }
    }

    static std::mutex wicEncodeMutex;
    std::lock_guard encodeLock(wicEncodeMutex);
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninit = (coHr == S_OK || coHr == S_FALSE);
    struct CoGuard { bool active; ~CoGuard() { if (active) CoUninitialize(); } } coGuard{uninit};
    if (FAILED(coHr) && coHr != RPC_E_CHANGED_MODE) return {};

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
        return {};
    }

    auto decodeMemoryToPng = [&](const BYTE* bytes, size_t len) -> std::string {
        if (!bytes || len == 0 || len > 0x7FFFFFFFu) return {};
        ComPtr<IWICStream> stream;
        if (FAILED(factory->CreateStream(&stream))) return {};
        if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes), static_cast<DWORD>(len)))) return {};
        ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder))) {
            return {};
        }
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, &frame))) return {};
        return encodeWicSourceToPng(factory.Get(), frame.Get());
    };

    static const UINT kFmtJfif = RegisterClipboardFormatW(L"JFIF");
    static const UINT kFmtImageJpeg = RegisterClipboardFormatW(L"image/jpeg");
    static const UINT kFmtGif = RegisterClipboardFormatW(L"GIF");
    const UINT streamFmts[] = {kFmtJfif, kFmtImageJpeg, kFmtGif};
    for (UINT fmt : streamFmts) {
        if (fmt == 0 || !IsClipboardFormatAvailable(fmt)) continue;
        HANDLE h = GetClipboardData(fmt);
        if (!h) continue;
        const SIZE_T sz = GlobalSize(h);
        if (sz == 0 || sz > kMaxEncodedClipboardImageBytes) continue;
        if (const auto* ptr = static_cast<const BYTE*>(GlobalLock(h))) {
            std::string png = decodeMemoryToPng(ptr, sz);
            GlobalUnlock(h);
            if (!png.empty()) return png;
        }
    }

    const UINT dibFmts[] = {CF_DIBV5, CF_DIB};
    for (UINT fmt : dibFmts) {
        if (!IsClipboardFormatAvailable(fmt)) continue;
        HANDLE h = GetClipboardData(fmt);
        if (!h) continue;
        const SIZE_T sz = GlobalSize(h);
        if (sz == 0 || sz > kMaxDecodedClipboardImageBytes + 4096) continue;
        std::vector<BYTE> bmpBuf;
        if (const auto* ptr = static_cast<const BYTE*>(GlobalLock(h))) {
            wrapDibAsBmpBuffer(ptr, sz, bmpBuf);
            GlobalUnlock(h);
        }
        if (!bmpBuf.empty()) {
            std::string png = decodeMemoryToPng(bmpBuf.data(), bmpBuf.size());
            if (!png.empty()) return png;
        }
    }

    if (IsClipboardFormatAvailable(CF_BITMAP)) {
        if (auto hbm = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP))) {
            ComPtr<IWICBitmap> wicBmp;
            if (SUCCEEDED(factory->CreateBitmapFromHBITMAP(hbm, nullptr, WICBitmapUseAlpha, &wicBmp))) {
                std::string png = encodeWicSourceToPng(factory.Get(), wicBmp.Get());
                if (!png.empty()) return png;
            }
        }
    }
    return {};
}

ClipboardTextStatus decodeBoundedUtf16ToUtf8(const wchar_t* wptr, size_t maxWchars,
                                             size_t maxUtf8Bytes, std::string& out) {
    out.clear();
    if (!wptr || maxWchars == 0) return ClipboardTextStatus::Empty;
    const size_t scanLimit = std::min<size_t>(maxWchars, maxUtf8Bytes + 1);
    const size_t wlen = wcsnlen(wptr, scanLimit);
    if (wlen == 0) return ClipboardTextStatus::Empty;
    if (wlen > maxUtf8Bytes) return ClipboardTextStatus::TooLarge;
    const int utf8Len = WideCharToMultiByte(CP_UTF8, 0, wptr, static_cast<int>(wlen), nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 0) return ClipboardTextStatus::Empty;
    if (static_cast<size_t>(utf8Len) > maxUtf8Bytes) return ClipboardTextStatus::TooLarge;
    out.resize(static_cast<size_t>(utf8Len));
    const int written = WideCharToMultiByte(CP_UTF8, 0, wptr, static_cast<int>(wlen), out.data(), utf8Len, nullptr, nullptr);
    if (written <= 0) {
        out.clear();
        return ClipboardTextStatus::Empty;
    }
    out.resize(static_cast<size_t>(written));
    return ClipboardTextStatus::Ok;
}

} // namespace transfer_detail

void Transfer::syncSequence() {
    std::lock_guard lock(mutex_);
    lastSeq_ = GetClipboardSequenceNumber();
}

std::string Transfer::clipboardText() const {
    auto clip = acquireClipboard(clipboardMutex_);
    if (!clip) return {};
    if (isConcealedClipboard()) return {};
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return {};
    std::string text;
    if (readBoundedClipboardText(GetClipboardData(CF_UNICODETEXT), text) != ClipboardTextStatus::Ok) {
        return {};
    }
    return text;
}

// 读取最近一次轮询缓存的剪贴板 PNG 图片数据
std::string Transfer::clipboardImage() const {
    std::lock_guard lock(mutex_);
    return lastClipboardPng_;
}

bool Transfer::setClipboardText(const std::string& text, std::string* err) {
    auto fail = [&](const char* msg) { if (err) *err = msg; return false; };
    if (text.size() > kMaxClipboardTextBytes)
        return fail("Clipboard text exceeds 2 MB limit.");
    auto wide = i18n::toWide(text);
    const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    ScopedHGlobal mem(GlobalAlloc(GMEM_MOVEABLE, bytes));
    if (!mem) return fail("Clipboard memory allocation failed.");
    if (void* ptr = GlobalLock(mem.h)) {
        std::memcpy(ptr, wide.c_str(), bytes);
        GlobalUnlock(mem.h);
    } else {
        return fail("Clipboard memory lock failed.");
    }
    ClipboardOwner owner;
    if (!owner.hwnd) return fail("Windows clipboard is busy.");
    auto clip = acquireClipboard(clipboardMutex_, owner.hwnd);
    if (!clip) return fail("Windows clipboard is busy.");
    if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, mem.h)) {
        return fail("Failed to write clipboard text.");
    }
    mem.release();
    {
        std::lock_guard lock(mutex_);
        lastSeq_ = GetClipboardSequenceNumber();
    }
    return true;
}

bool Transfer::setClipboardHtml(const std::string& html, const std::string& text, std::string* err) {
    auto fail = [&](const char* msg) { if (err) *err = msg; return false; };
    if (html.size() > kMaxClipboardTextBytes || text.size() > kMaxClipboardTextBytes ||
        html.size() + text.size() > kMaxClipboardTextBytes) {
        return fail("Clipboard content exceeds 2 MB limit.");
    }
    if (html.empty()) {
        return setClipboardText(text, err);
    }
    const UINT htmlFmt = RegisterClipboardFormatW(L"HTML Format");
    if (htmlFmt == 0) return fail("Failed to register HTML clipboard format.");

    const std::string cfHtml = formatCfHtml(html);
    ScopedHGlobal htmlMem(GlobalAlloc(GMEM_MOVEABLE, cfHtml.size() + 1));
    if (!htmlMem) return fail("Clipboard memory allocation failed.");
    if (void* ptr = GlobalLock(htmlMem.h)) {
        std::memcpy(ptr, cfHtml.c_str(), cfHtml.size() + 1);
        GlobalUnlock(htmlMem.h);
    } else {
        return fail("Clipboard memory lock failed.");
    }

    ScopedHGlobal textMem;
    if (!text.empty()) {
        auto wide = i18n::toWide(text);
        const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
        textMem = ScopedHGlobal(GlobalAlloc(GMEM_MOVEABLE, bytes));
        if (!textMem) return fail("Clipboard memory allocation failed.");
        if (void* ptr = GlobalLock(textMem.h)) {
            std::memcpy(ptr, wide.c_str(), bytes);
            GlobalUnlock(textMem.h);
        } else {
            return fail("Clipboard memory lock failed.");
        }
    }

    ClipboardOwner owner;
    if (!owner.hwnd) return fail("Windows clipboard is busy.");
    auto clip = acquireClipboard(clipboardMutex_, owner.hwnd);
    if (!clip) {
        return fail("Windows clipboard is busy.");
    }
    if (!EmptyClipboard()) {
        return fail("Failed to empty clipboard.");
    }
    if (!SetClipboardData(htmlFmt, htmlMem.h)) {
        std::lock_guard lock(mutex_);
        lastSeq_ = GetClipboardSequenceNumber();
        return fail("Failed to write clipboard HTML.");
    }
    htmlMem.release();
    if (textMem) {
        if (SetClipboardData(CF_UNICODETEXT, textMem.h)) {
            textMem.release();
        }
    }
    {
        std::lock_guard lock(mutex_);
        lastSeq_ = GetClipboardSequenceNumber();
    }
    return true;
}

bool Transfer::setClipboardFiles(const std::vector<std::string>& filenames, std::string* err) {
    auto fail = [&](const char* msg) { if (err) *err = msg; return false; };
    std::wstring dir;
    if (fixtureDirectory_.empty()) {
        if (!clipboardTempDir(dir, err)) return false;
    } else {
        dir = fixtureDirectory_;
    }
    std::vector<std::wstring> paths;
    paths.reserve(filenames.size());
    size_t totalChars = 1; // trailing double-null terminator
    DecodedClipboardImage decodedImg;
    {
        SessionUserImpersonation impersonate(/*requireInService=*/fixtureDirectory_.empty());
        if (!impersonate.ok) {
            if (err) *err = impersonate.error.empty() ? "Active user session unavailable for clipboard file access." : impersonate.error;
            return false;
        }
        if (isReparsePoint(dir)) return fail("Invalid clipboard directory.");
        for (const auto& raw : filenames) {
            auto segs = transfer_path::parseSafeRelativePath(raw, /*percentDecode=*/false);
            if (!segs) continue;
            std::wstring cur = dir;
            bool valid = true;
            for (size_t i = 0; i < segs->size(); ++i) {
                cur = fs::join(cur, i18n::toWide((*segs)[i]));
                DWORD attrs = GetFileAttributesW(cur.c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                    valid = false;
                    break;
                }
                if (i + 1 < segs->size()) {
                    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                        valid = false;
                        break;
                    }
                } else {
                    const bool isDir = (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
                    const bool isReg = (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) == 0;
                    if (!isDir && !isReg) {
                        valid = false;
                        break;
                    }
                }
            }
            if (!valid) continue;
            totalChars += cur.size() + 1;
            paths.push_back(std::move(cur));
        }
        if (paths.empty()) return fail("No valid clipboard files.");

        // For a single image, also prepare PNG and CF_DIBV5 clipboard formats under user impersonation.
        if (paths.size() == 1 && fs::isRegularFile(paths[0]) && isImageExtension(paths[0])) {
            decodedImg = prepareClipboardImage(paths[0]);
        }
    }

    const size_t bytes = sizeof(DROPFILES) + totalChars * sizeof(wchar_t);
    ScopedHGlobal dropMem(GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes));
    if (!dropMem) return fail("Clipboard memory allocation failed.");
    if (auto* df = static_cast<DROPFILES*>(GlobalLock(dropMem.h))) {
        df->pFiles = sizeof(DROPFILES);
        df->fWide = TRUE;
        auto* dst = reinterpret_cast<wchar_t*>(reinterpret_cast<char*>(df) + sizeof(DROPFILES));
        for (const auto& p : paths) {
            std::memcpy(dst, p.c_str(), (p.size() + 1) * sizeof(wchar_t));
            dst += p.size() + 1;
        }
        *dst = L'\0';
        GlobalUnlock(dropMem.h);
    } else {
        return fail("Clipboard memory lock failed.");
    }

    const UINT dropEffectFmt = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    ScopedHGlobal dropEffectMem;
    if (dropEffectFmt != 0) {
        dropEffectMem = ScopedHGlobal(GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD)));
        if (dropEffectMem) {
            if (auto* effect = static_cast<DWORD*>(GlobalLock(dropEffectMem.h))) {
                *effect = DROPEFFECT_COPY;
                GlobalUnlock(dropEffectMem.h);
            } else {
                dropEffectMem = ScopedHGlobal{};
            }
        }
    }

    if (fixtureDirectory_.empty()) syncThreadInputDesktop();
    ClipboardOwner owner;
    if (!owner.hwnd) return fail("Windows clipboard is busy.");
    auto clip = acquireClipboard(clipboardMutex_, owner.hwnd);
    if (!clip) {
        return fail("Windows clipboard is busy.");
    }
    if (!EmptyClipboard()) {
        return fail("Failed to empty clipboard.");
    }
    // Publish PNG and CF_DIBV5 before CF_HDROP and CFSTR_PREFERREDDROPEFFECT.
    if (decodedImg.png && decodedImg.pngFormat != 0) {
        if (SetClipboardData(decodedImg.pngFormat, decodedImg.png.h)) decodedImg.png.release();
    }
    if (decodedImg.dibv5) {
        if (SetClipboardData(CF_DIBV5, decodedImg.dibv5.h)) decodedImg.dibv5.release();
    }
    if (!SetClipboardData(CF_HDROP, dropMem.h)) {
        std::lock_guard lock(mutex_);
        lastSeq_ = GetClipboardSequenceNumber();
        return fail("Failed to write clipboard files.");
    }
    dropMem.release();
    if (dropEffectFmt != 0 && dropEffectMem) {
        if (SetClipboardData(dropEffectFmt, dropEffectMem.h)) dropEffectMem.release();
    }
    {
        std::lock_guard lock(mutex_);
        lastSeq_ = GetClipboardSequenceNumber();
    }
    return true;
}

std::optional<std::vector<uint8_t>> Transfer::registerClipboardFiles(const std::vector<std::wstring>& paths) {
    constexpr size_t kMaxClipboardExportFiles = 16;
    constexpr size_t kMaxDownloadEntries = 64;
    struct ExportedFile {
        std::wstring path;
        std::string name;
        std::string token;
        uint64_t size = 0;
    };
    std::vector<ExportedFile> exported;
    exported.reserve(std::min<size_t>(paths.size(), kMaxClipboardExportFiles));
    {
        SessionUserImpersonation impersonate(/*requireInService=*/fixtureDirectory_.empty());
        if (!impersonate.ok) return std::nullopt;
        for (const auto& path : paths) {
            if (exported.size() >= kMaxClipboardExportFiles) break;
            uint64_t sz = 0;
            if (fs::isRegularFile(path) && fs::fileSize(path, sz) && sz > 0) {
                exported.push_back(ExportedFile{
                    path,
                    i18n::toUtf8(fs::filename(path)),
                    randomToken(),
                    sz,
                });
            }
        }
    }
    if (exported.empty()) return std::nullopt;
    {
        std::lock_guard lock(mutex_);
        for (const auto& item : exported) {
            while (downloads_.size() >= kMaxDownloadEntries) {
                downloads_.erase(downloads_.begin());
            }
            downloads_.emplace_back(item.token, DownloadEntry{item.path, item.name});
        }
    }
    const size_t count = std::min<size_t>(exported.size(), 32u);
    std::vector<uint8_t> frame;
    frame.reserve(3u + count * 64u);
    frame.push_back(0x13u);
    appendLE16(frame, static_cast<uint16_t>(count));
    for (size_t i = 0; i < count; ++i) {
        const auto& item = exported[i];
        const size_t tokenLen = std::min<size_t>(item.token.size(), 0xFFFFu);
        const size_t nameLen = std::min<size_t>(item.name.size(), 0xFFFFu);
        appendLE64(frame, item.size);
        appendLE16(frame, static_cast<uint16_t>(tokenLen));
        frame.insert(frame.end(), item.token.data(), item.token.data() + tokenLen);
        appendLE16(frame, static_cast<uint16_t>(nameLen));
        frame.insert(frame.end(), item.name.data(), item.name.data() + nameLen);
    }
    return frame;
}

std::optional<std::vector<uint8_t>> Transfer::pollClipboard() {
    {
        std::lock_guard lock(mutex_);
        if (GetClipboardSequenceNumber() == lastSeq_) return std::nullopt;
    }

    auto clip = acquireClipboard(clipboardMutex_);
    if (!clip) return std::nullopt;
    {
        std::lock_guard lock(mutex_);
        const DWORD seq = GetClipboardSequenceNumber();
        if (seq == lastSeq_) return std::nullopt;
        lastSeq_ = seq;
    }

    if (isConcealedClipboard()) {
        return std::nullopt;
    }

    if (IsClipboardFormatAvailable(CF_HDROP)) {
        std::vector<std::wstring> dropPaths;
        if (HANDLE h = GetClipboardData(CF_HDROP)) {
            extractDropPaths(static_cast<HDROP>(h), dropPaths, 64);
        }
        if (!dropPaths.empty()) {
            clip.reset();
            if (auto evt = registerClipboardFiles(dropPaths)) return evt;
            return makeClipboardRichFrame();
        }
    }

    static const UINT kFmtPng = RegisterClipboardFormatW(L"PNG");
    static const UINT kFmtJfif = RegisterClipboardFormatW(L"JFIF");
    static const UINT kFmtGif = RegisterClipboardFormatW(L"GIF");
    static const UINT kFmtImagePng = RegisterClipboardFormatW(L"image/png");
    static const UINT kFmtImageJpeg = RegisterClipboardFormatW(L"image/jpeg");
    static const UINT kFmtHtml = RegisterClipboardFormatW(L"HTML Format");

    const bool hasImage =
        IsClipboardFormatAvailable(CF_DIB) ||
        IsClipboardFormatAvailable(CF_DIBV5) ||
        IsClipboardFormatAvailable(CF_BITMAP) ||
        IsClipboardFormatAvailable(CF_ENHMETAFILE) ||
        (kFmtPng != 0 && IsClipboardFormatAvailable(kFmtPng)) ||
        (kFmtJfif != 0 && IsClipboardFormatAvailable(kFmtJfif)) ||
        (kFmtGif != 0 && IsClipboardFormatAvailable(kFmtGif)) ||
        (kFmtImagePng != 0 && IsClipboardFormatAvailable(kFmtImagePng)) ||
        (kFmtImageJpeg != 0 && IsClipboardFormatAvailable(kFmtImageJpeg));

    std::string extractedPng;
    if (hasImage) {
        extractedPng = extractOpenClipboardPng();
    }

    bool htmlHasMedia = false;
    if (!hasImage && kFmtHtml != 0 && IsClipboardFormatAvailable(kFmtHtml)) {
        if (HANDLE h = GetClipboardData(kFmtHtml)) {
            const SIZE_T maxBytes = GlobalSize(h);
            if (maxBytes > 0) {
                if (const auto* ptr = static_cast<const char*>(GlobalLock(h))) {
                    const size_t len = strnlen(ptr, std::min<size_t>(maxBytes, kMaxClipboardTextBytes));
                    htmlHasMedia = (len == kMaxClipboardTextBytes) || htmlContainsMedia(std::string_view(ptr, len));
                    GlobalUnlock(h);
                }
            }
        }
    }

    std::string text;
    bool hasText = false;
    bool textTooLarge = false;
    if (!hasImage && !htmlHasMedia && IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        const auto status = readBoundedClipboardText(GetClipboardData(CF_UNICODETEXT), text);
        if (status == ClipboardTextStatus::TooLarge) {
            textTooLarge = true;
        } else if (status == ClipboardTextStatus::Ok) {
            hasText = !text.empty();
        }
    }

    const int formatCount = CountClipboardFormats();
    const bool hasOwner = GetClipboardOwner() != nullptr;
    const bool hasOpaqueFormat = EnumClipboardFormats(0) != 0;
    clip.reset();

    if (!extractedPng.empty()) {
        {
            std::lock_guard lock(mutex_);
            lastClipboardPng_ = std::move(extractedPng);
        }
        return makeClipboardImageFrame();
    }

    bool isSys = false;
    if (fixtureDirectory_.empty() && isLocalSystemProcess(isSys) && isSys &&
        !htmlHasMedia && !hasText && !textTooLarge &&
        (hasImage || hasOwner || hasOpaqueFormat || formatCount > 0)) {
        const auto desktop = checkThreadInputDesktop();
        if (desktop.lastError == ERROR_SUCCESS && (desktop.attachedToInput || desktop.mismatch) && !desktop.isSecure) {
            auto probe = readUserSessionClipboardFiles();
            if (!probe.paths.empty()) {
                if (auto evt = registerClipboardFiles(probe.paths)) return evt;
                return makeClipboardRichFrame();
            }
            if (!probe.pngData.empty()) {
                {
                    std::lock_guard lock(mutex_);
                    lastClipboardPng_ = std::move(probe.pngData);
                }
                return makeClipboardImageFrame();
            }
            if (probe.hasRichFormats) {
                return makeClipboardRichFrame();
            }
        }
    }

    if (hasImage || htmlHasMedia || textTooLarge || (formatCount > 0 && !hasText)) {
        return makeClipboardRichFrame();
    }

    if (hasText && text.size() <= kMaxClipboardTextBytes) {
        std::vector<uint8_t> frame;
        if (text.size() <= kMaxInlineClipboardBytes) {
            frame.reserve(6u + text.size());
            frame.push_back(0x12u);
            frame.push_back(0u);
            appendLE32(frame, static_cast<uint32_t>(text.size()));
            frame.insert(frame.end(), text.data(), text.data() + text.size());
        } else {
            frame.reserve(6u);
            frame.push_back(0x12u);
            frame.push_back(1u);
            appendLE32(frame, 0u);
        }
        return frame;
    }

    return std::nullopt;
}

} // namespace tv
