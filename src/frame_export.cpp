#include "frame_export.h"
#include "localization.h"
#include <shobjidl.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <cmath>
#include <filesystem>

namespace abser {
namespace {
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

bool encode(IStream* stream, IWICBitmapSource* source, bool png) {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    UINT width = 0, height = 0;
    if (FAILED(source->GetSize(&width, &height)) ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateEncoder(png ? GUID_ContainerFormatPng : GUID_ContainerFormatJpeg, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&frame, &options))) return false;
    if (!png) {
        wchar_t key[] = L"ImageQuality";
        PROPBAG2 property{};
        property.pstrName = key;
        VARIANT quality{};
        quality.vt = VT_R4;
        quality.fltVal = .95f;
        if (!options || FAILED(options->Write(1, &property, &quality))) return false;
    }
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    ComPtr<IWICBitmapSource> pixels;
    return SUCCEEDED(frame->Initialize(options.Get())) && SUCCEEDED(frame->SetSize(width, height)) &&
           SUCCEEDED(frame->SetPixelFormat(&format)) && SUCCEEDED(WICConvertBitmapSource(format, source, &pixels)) &&
           SUCCEEDED(frame->WriteSource(pixels.Get(), nullptr)) && SUCCEEDED(frame->Commit()) &&
           SUCCEEDED(encoder->Commit());
}

bool writeImage(const fs::path& path, IWICBitmapSource* source, bool png) {
    // Replace an existing picture only after the new image is fully encoded.
    GUID id{};
    wchar_t unique[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, unique, 40)) return false;
    const auto temp = path.parent_path() / (std::wstring(unique) + L".tmp");
    ComPtr<IStream> stream;
    if (FAILED(SHCreateStreamOnFileEx(temp.c_str(), STGM_WRITE | STGM_SHARE_EXCLUSIVE | STGM_FAILIFTHERE,
                                      FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &stream))) return false;
    const bool ok = encode(stream.Get(), source, png) && SUCCEEDED(stream->Commit(STGC_DEFAULT));
    stream.Reset();
    if (ok && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(temp.c_str());
    return false;
}
} // namespace

bool saveFrameAs(HWND owner, const std::wstring& video, double seconds, IWICBitmapSource* source) {
    ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return false;
    const COMDLG_FILTERSPEC types[] = {{tr::jpgImage(), L"*.jpg;*.jpeg"}, {tr::pngImage(), L"*.png"}};
    const fs::path path(video);
    const auto ms = std::llround(seconds * 1000);
    wchar_t stamp[48]{};
    swprintf(stamp, 48, L" - %02lld-%02lld-%02lld-%03lld", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms % 1000);
    auto name = path.stem().wstring() + stamp;
    DWORD options = 0;
    if (FAILED(dialog->GetOptions(&options)) ||
        FAILED(dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR |
                                   FOS_OVERWRITEPROMPT | FOS_STRICTFILETYPES)) ||
        FAILED(dialog->SetFileTypes(2, types)) || FAILED(dialog->SetFileTypeIndex(1)) ||
        FAILED(dialog->SetDefaultExtension(L"jpg")) || FAILED(dialog->SetFileName(name.c_str()))) return false;
    dialog->SetTitle(tr::saveFrameTitle());
    ComPtr<IShellItem> folder;
    if (SUCCEEDED(SHCreateItemFromParsingName(path.parent_path().c_str(), nullptr, IID_PPV_ARGS(&folder))))
        dialog->SetFolder(folder.Get());
    const HRESULT hr = dialog->Show(owner);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return true;
    ComPtr<IShellItem> item;
    PWSTR result = nullptr;
    UINT type = 0;
    if (FAILED(hr) || FAILED(dialog->GetFileTypeIndex(&type)) || FAILED(dialog->GetResult(&item)) ||
        FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &result))) return false;
    fs::path destination(result);
    CoTaskMemFree(result);
    // Keep the exact path approved by the dialog's overwrite prompt.
    const auto ext = destination.extension().wstring();
    const bool png = type == 2;
    if (png ? _wcsicmp(ext.c_str(), L".png") != 0
            : (_wcsicmp(ext.c_str(), L".jpg") != 0 && _wcsicmp(ext.c_str(), L".jpeg") != 0)) return false;
    return writeImage(destination, source, png);
}
} // namespace abser
