#pragma once
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfmediaengine.h>
#include <d3d11.h>
#include <d3d10.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <cstring>

namespace abser {
// The player is the only decoder. Display and export both read its current
// sample. Keep frames in GPU memory except for a requested still image.
class VideoOutput {
    template<typename T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11Device> device;
    Ptr<IDXGISwapChain> swap;
    Ptr<IWICImagingFactory> factory;
    Ptr<IWICBitmap> software;
    bool useBgr = false;
    UINT width = 0, height = 0;
    static constexpr DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM;

    HRESULT hardware(HWND surface, HMODULE platform, IMFAttributes* attributes) {
        auto create = reinterpret_cast<decltype(&MFCreateDXGIDeviceManager)>(
            GetProcAddress(platform, "MFCreateDXGIDeviceManager"));
        if (!create) return E_NOINTERFACE;
        Ptr<IMFDXGIDeviceManager> manager;
        UINT token = 0;
        HRESULT hr = create(&token, &manager);
        if (FAILED(hr)) return hr;
        DXGI_SWAP_CHAIN_DESC spec{};
        spec.BufferDesc.Format = format;
        spec.BufferDesc.Width = spec.BufferDesc.Height = 1;
        spec.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        spec.BufferCount = 2;
        spec.OutputWindow = surface;
        spec.Windowed = TRUE;
        spec.SampleDesc.Count = 1;
        spec.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                    D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                    D3D11_SDK_VERSION, &spec, &swap, &device, nullptr, nullptr);
        if (FAILED(hr)) return hr;
        Ptr<ID3D10Multithread> lock;
        if (FAILED(device.As(&lock))) return E_NOINTERFACE;
        lock->SetMultithreadProtected(TRUE);
        hr = manager->ResetDevice(device.Get(), token);
        if (FAILED(hr)) return hr;
        return attributes->SetUnknown(MF_MEDIA_ENGINE_DXGI_MANAGER, manager.Get());
    }
    static HRESULT transfer(IMFMediaEngine* engine, IUnknown* target, UINT w, UINT h) {
        MFVideoNormalizedRect source{0, 0, 1, 1};
        RECT rect{0, 0, LONG(w), LONG(h)};
        MFARGB black{0, 0, 0, 255};
        return engine->TransferVideoFrame(target, &source, &rect, &black);
    }
    HRESULT bitmap(UINT w, UINT h, IWICBitmap** out) {
        return factory->CreateBitmap(w, h, device || useBgr ? GUID_WICPixelFormat32bppBGR : GUID_WICPixelFormat32bppBGRA,
                                     WICBitmapCacheOnLoad, out);
    }
    HRESULT readback(IMFMediaEngine* engine, UINT w, UINT h, IWICBitmap* image) {
        if (!device) return transfer(engine, image, w, h);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w;
        desc.Height = h;
        desc.Format = format;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        Ptr<ID3D11Texture2D> target, staging;
        HRESULT hr = device->CreateTexture2D(&desc, nullptr, &target);
        if (FAILED(hr)) return hr;
        hr = transfer(engine, target.Get(), w, h);
        if (hr != S_OK) return hr;

        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        hr = device->CreateTexture2D(&desc, nullptr, &staging);
        if (FAILED(hr)) return hr;
        Ptr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        context->CopyResource(staging.Get(), target.Get());
        Ptr<IWICBitmapLock> lock;
        UINT size = 0, stride = 0;
        BYTE* pixels = nullptr;
        if (FAILED(image->Lock(nullptr, WICBitmapLockWrite, &lock)) || FAILED(lock->GetStride(&stride)) ||
            FAILED(lock->GetDataPointer(&size, &pixels)) || stride < w * 4 || size < (h - 1) * stride + w * 4) return E_FAIL;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        hr = context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr)) return hr;
        for (UINT y = 0; y < h; ++y)
            std::memcpy(pixels + y * stride, static_cast<const BYTE*>(mapped.pData) + y * mapped.RowPitch, w * 4);
        context->Unmap(staging.Get(), 0);
        return S_OK;
    }

  public:
    HRESULT initialize(HWND surface, HMODULE platform, IMFAttributes* attributes) {
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        if (FAILED(hr)) return hr;
        // Remote desktops and machines without a D3D video device can use the
        // engine's software WIC output. Keep the same decoder for stills.
        if (FAILED(hardware(surface, platform, attributes))) {
            swap.Reset();
            device.Reset();
        }
        return attributes->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, format);
    }

    HRESULT capture(IMFMediaEngine* engine, IWICBitmap** image) {
        DWORD w = 0, h = 0;
        HRESULT hr = engine->GetNativeVideoSize(&w, &h);
        if (FAILED(hr)) return hr;
        if (!w || !h || UINT64(w) * h > 64ull * 1024 * 1024) return E_INVALIDARG;
        Ptr<IWICBitmap> result;
        hr = bitmap(w, h, &result);
        if (FAILED(hr)) return hr;
        hr = readback(engine, w, h, result.Get());
        if (hr != S_OK) return hr;
        if (!device && !useBgr) {
            // Software decoder output can leave the fourth byte undefined.
            // These are opaque video pixels, including in the clipboard DIB.
            Ptr<IWICBitmapLock> lock;
            UINT size = 0, stride = 0;
            BYTE* pixels = nullptr;
            if (FAILED(result->Lock(nullptr, WICBitmapLockWrite, &lock)) || FAILED(lock->GetStride(&stride)) ||
                FAILED(lock->GetDataPointer(&size, &pixels)) || stride < w * 4 || size < (h - 1) * stride + w * 4)
                return E_FAIL;
            for (UINT y = 0; y < h; ++y)
                for (UINT x = 0; x < w; ++x) pixels[y * stride + x * 4 + 3] = 255;
        }
        *image = result.Detach();
        return S_OK;
    }

    // Only scale to the small player size during normal playback.
    bool present(HWND surface, IMFMediaEngine* engine, bool force) {
        RECT area{};
        if (!GetClientRect(surface, &area) || IsRectEmpty(&area)) return false;
        const UINT w = area.right, h = area.bottom;
        LONGLONG pts{};
        if (engine->OnVideoStreamTick(&pts) != S_OK && !force) return false;
        if (w != width || h != height || (!swap && !software)) {
            if (swap) {
                if (FAILED(swap->ResizeBuffers(0, w, h, format, 0))) return false;
            } else {
                if (FAILED(bitmap(w, h, software.ReleaseAndGetAddressOf()))) return false;
            }
            width = w;
            height = h;
        }
        if (swap) {
            Ptr<ID3D11Texture2D> target;
            return SUCCEEDED(swap->GetBuffer(0, IID_PPV_ARGS(&target))) &&
                   transfer(engine, target.Get(), w, h) == S_OK && SUCCEEDED(swap->Present(0, 0));
        }
        // Some software transforms expose BGRX rather than BGRA.
        auto hr = transfer(engine, software.Get(), w, h);
        if (!useBgr && (hr == MF_E_INVALIDMEDIATYPE || hr == E_INVALIDARG || hr == WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT)) {
            useBgr = true;
            if (FAILED(bitmap(w, h, software.ReleaseAndGetAddressOf()))) return false;
            hr = transfer(engine, software.Get(), w, h);
        }
        if (hr != S_OK) return false;
        Ptr<IWICBitmapLock> lock;
        UINT size = 0, stride = 0;
        BYTE* pixels = nullptr;
        if (FAILED(software->Lock(nullptr, WICBitmapLockRead, &lock)) || FAILED(lock->GetStride(&stride)) ||
            stride != w * 4 || FAILED(lock->GetDataPointer(&size, &pixels))) return false;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = LONG(w);
        info.bmiHeader.biHeight = -LONG(h);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        HDC dc = GetDC(surface);
        SetDIBitsToDevice(dc, 0, 0, w, h, 0, 0, 0, h, pixels, &info, DIB_RGB_COLORS);
        ReleaseDC(surface, dc);
        return true;
    }
};
} // namespace abser
