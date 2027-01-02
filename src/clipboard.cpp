#include "clipboard.h"
#include "audio.h"
#include "catalog.h"
#include "cloud.h"
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace abser {
namespace {
using Microsoft::WRL::ComPtr;

// Prepare moveable blocks before opening the clipboard. Windows takes ownership
// only after a successful SetClipboardData, including when another format fails.
class Block {
    HGLOBAL handle = nullptr;
public:
    Block() = default;
    Block(const Block&) = delete;
    Block& operator=(const Block&) = delete;
    ~Block() { if (handle) GlobalFree(handle); }

    template<class Write> bool prepare(size_t size, Write write) {
        handle = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size);
        if (!handle) return false;
        auto* p = static_cast<BYTE*>(GlobalLock(handle));
        const bool ok = p && write(p);
        if (p) GlobalUnlock(handle);
        if (!ok) handle = GlobalFree(handle);
        return ok;
    }
    bool copy(const void* p, size_t size) {
        return prepare(size, [&](BYTE* dest) { std::memcpy(dest, p, size); return true; });
    }
    bool publish(UINT format) {
        if (!format || !handle || !SetClipboardData(format, handle)) return false;
        handle = nullptr;
        return true;
    }
};

bool beginCopy(HWND owner) {
    // Clipboard listeners may briefly have it open after another copy.
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (OpenClipboard(owner)) {
            if (EmptyClipboard()) return true;
            CloseClipboard();
            return false;
        }
        Sleep(5);
    }
    return false;
}

WICBitmapTransformOptions orientation(IWICBitmapFrameDecode* frame) {
    ComPtr<IWICMetadataQueryReader> reader;
    if (FAILED(frame->GetMetadataQueryReader(&reader))) return WICBitmapTransformRotate0;
    for (auto key : {L"/app1/ifd/{ushort=274}", L"/ifd/{ushort=274}"}) {
        PROPVARIANT tag{};
        reader->GetMetadataByName(key, &tag);
        const int n = tag.vt == VT_UI2 ? tag.uiVal : 0;
        PropVariantClear(&tag);
        switch (n) {
        case 2: return WICBitmapTransformFlipHorizontal;
        case 3: return WICBitmapTransformRotate180;
        case 4: return WICBitmapTransformFlipVertical;
        case 5: return WICBitmapTransformOptions(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
        case 6: return WICBitmapTransformRotate90;
        case 7: return WICBitmapTransformOptions(WICBitmapTransformRotate90 | WICBitmapTransformFlipVertical);
        case 8: return WICBitmapTransformRotate270;
        }
    }
    return WICBitmapTransformRotate0;
}

bool bitmapBlock(IWICBitmapSource* source, Block& dib) {
    UINT width = 0, height = 0;
    if (!source || FAILED(source->GetSize(&width, &height)) || !width || !height ||
        uint64_t(width) * height > 64ull * 1024 * 1024) return false;
    ComPtr<IWICBitmapSource> bgra;
    if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, source, &bgra))) return false;
    const UINT stride = width * 4, size = stride * height;
    return dib.prepare(sizeof(BITMAPV5HEADER) + size, [&](BYTE* dest) {
        auto* info = reinterpret_cast<BITMAPV5HEADER*>(dest);
        info->bV5Size = sizeof(*info);
        info->bV5Width = LONG(width);
        info->bV5Height = LONG(height);
        info->bV5Planes = 1;
        info->bV5BitCount = 32;
        info->bV5Compression = BI_BITFIELDS;
        info->bV5SizeImage = size;
        info->bV5RedMask = 0x00ff0000;
        info->bV5GreenMask = 0x0000ff00;
        info->bV5BlueMask = 0x000000ff;
        info->bV5AlphaMask = 0xff000000;
        info->bV5CSType = LCS_sRGB;
        info->bV5Intent = LCS_GM_IMAGES;
        auto* pixels = dest + sizeof(*info);
        if (FAILED(bgra->CopyPixels(nullptr, stride, size, pixels))) return false;
        // A positive-height DIB starts with the bottom scanline.
        for (UINT y = 0; y < height / 2; ++y)
            std::swap_ranges(pixels + y * stride, pixels + (y + 1) * stride, pixels + (height - 1 - y) * stride);
        return true;
    });
}

void imageBlocks(const std::wstring& path, ULONGLONG bytes, Block& dib, Block& png) {
    // Decode the original frame, never the thumbnail or the scaled preview.
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame))) return;
    UINT width = 0, height = 0;
    if (FAILED(frame->GetSize(&width, &height)) || !width || !height ||
        uint64_t(width) * height > 64ull * 1024 * 1024) return;

    GUID format{};
    if (SUCCEEDED(decoder->GetContainerFormat(&format)) && format == GUID_ContainerFormatPng &&
        bytes && bytes <= 64u * 1024 * 1024) {
        // Preserve the exact PNG (including alpha) for editors that accept it.
        png.prepare(size_t(bytes), [&](BYTE* dest) {
            std::ifstream input(std::filesystem::path(path), std::ios::binary);
            return bool(input.read(reinterpret_cast<char*>(dest), std::streamsize(bytes)));
        });
    }
    IWICBitmapSource* source = frame.Get();
    ComPtr<IWICBitmapFlipRotator> rotated;
    const auto transform = orientation(frame.Get());
    if (transform != WICBitmapTransformRotate0 && SUCCEEDED(factory->CreateBitmapFlipRotator(&rotated)) &&
        SUCCEEDED(rotated->Initialize(source, transform))) {
        source = rotated.Get();
        if (FAILED(source->GetSize(&width, &height))) return;
    }
    bitmapBlock(source, dib);
}
} // namespace

bool copyText(HWND owner, const std::wstring& text) {
    Block unicode;
    if (!unicode.copy(text.c_str(), (text.size() + 1) * sizeof(wchar_t)) || !beginCopy(owner)) return false;
    const bool ok = unicode.publish(CF_UNICODETEXT);
    CloseClipboard();
    return ok;
}

bool copyFrame(HWND owner, IWICBitmapSource* source) {
    Block dib;
    if (!bitmapBlock(source, dib) || !beginCopy(owner)) return false;
    const bool ok = dib.publish(CF_DIBV5);
    CloseClipboard();
    return ok;
}

bool copyMedia(HWND owner, const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA attrs{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attrs) ||
        (attrs.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;

    Block files, effect, dib, png, wave;
    const size_t pathBytes = (path.size() + 1) * sizeof(wchar_t);
    if (!files.prepare(sizeof(DROPFILES) + pathBytes + sizeof(wchar_t), [&](BYTE* dest) {
            auto* drop = reinterpret_cast<DROPFILES*>(dest);
            drop->pFiles = sizeof(*drop);
            drop->fWide = TRUE;
            std::memcpy(dest + sizeof(*drop), path.c_str(), pathBytes);
            return true;
        })) return false;
    const DWORD copy = DROPEFFECT_COPY;
    effect.copy(&copy, sizeof(copy));

    // A clipboard file reference costs only the path, even for large videos.
    // Avoid causing an online-only file to download on the UI thread.
    if (!recallRequired(attrs.dwFileAttributes)) {
        const auto size = (uint64_t(attrs.nFileSizeHigh) << 32) | attrs.nFileSizeLow;
        if (isImageFile(path)) imageBlocks(path, size, dib, png);
        else if (isAudioFile(path) && size <= kMaxClipboardWave) {
            auto data = clipboardWave(path);
            if (!data.empty()) wave.copy(data.data(), data.size());
        }
    }

    if (!beginCopy(owner)) return false;
    // Offer native content first, then the original file for file-aware apps.
    const bool hasPng = png.publish(RegisterClipboardFormatW(L"PNG"));
    const bool hasImage = dib.publish(CF_DIBV5);
    const bool hasSound = wave.publish(CF_WAVE);
    const bool hasFile = files.publish(CF_HDROP);
    if (hasFile) effect.publish(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT));
    CloseClipboard();
    return hasFile || hasImage || hasPng || hasSound;
}
} // namespace abser
