#include "animated_thumbnails.h"
#include "cloud.h"
#include "temporary_thumbnails.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>

namespace abser {
namespace {
using Microsoft::WRL::ComPtr;
using Frames = std::array<thumb::Bitmap, 5>;
constexpr int maxSide = 256;
constexpr size_t entryLimit = 32;

// Media Foundation is optional on Windows N. Resolve it only on the decoder
// thread; the browser and ordinary Shell thumbnails work without these DLLs.
struct Decoder {
    HMODULE platform = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE readerModule = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    decltype(&MFStartup) start = platform ? reinterpret_cast<decltype(&MFStartup)>(GetProcAddress(platform, "MFStartup")) : nullptr;
    decltype(&MFShutdown) stop = platform ? reinterpret_cast<decltype(&MFShutdown)>(GetProcAddress(platform, "MFShutdown")) : nullptr;
    decltype(&MFCreateAttributes) attributes = platform ? reinterpret_cast<decltype(&MFCreateAttributes)>(GetProcAddress(platform, "MFCreateAttributes")) : nullptr;
    decltype(&MFCreateMediaType) mediaType = platform ? reinterpret_cast<decltype(&MFCreateMediaType)>(GetProcAddress(platform, "MFCreateMediaType")) : nullptr;
    decltype(&MFCreateSourceReaderFromURL) open = readerModule ? reinterpret_cast<decltype(&MFCreateSourceReaderFromURL)>(GetProcAddress(readerModule, "MFCreateSourceReaderFromURL")) : nullptr;
    bool started = start && stop && attributes && mediaType && open && SUCCEEDED(start(MF_VERSION, MFSTARTUP_FULL));
    ~Decoder() {
        if (started) stop();
        if (readerModule) FreeLibrary(readerModule);
        if (platform) FreeLibrary(platform);
    }
};
bool locallyAvailable(const std::wstring& path) {
    const auto flags = GetFileAttributesW(path.c_str());
    return flags != INVALID_FILE_ATTRIBUTES && !recallRequired(flags) && !(flags & FILE_ATTRIBUTE_DIRECTORY);
}
thumb::Bitmap scaleFrame(const BYTE* top, LONG stride, UINT width, UINT height) {
    if (!top || !width || !height || std::abs(int64_t(stride)) < int64_t(width) * 4) return {};
    const int w = std::max(1, int(uint64_t(width) * std::min<UINT>(maxSide, std::max(width, height)) / std::max(width, height)));
    const int h = std::max(1, int(uint64_t(height) * std::min<UINT>(maxSide, std::max(width, height)) / std::max(width, height)));
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    thumb::Bitmap bitmap(CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0));
    if (!bitmap || !bits) return {};
    auto* out = static_cast<uint32_t*>(bits);
    // Downsample only the tiny final bitmap. No full-size copies or GDI
    // scaling of UHD frames on the UI thread.
    for (int y = 0; y < h; ++y) {
        const BYTE* row = top + ptrdiff_t(uint64_t(2 * y + 1) * height / (2 * h)) * stride;
        for (int x = 0; x < w; ++x) {
            const BYTE* pixel = row + 4 * (uint64_t(2 * x + 1) * width / (2 * w));
            out[y * w + x] = uint32_t(pixel[0]) | (uint32_t(pixel[1]) << 8) | (uint32_t(pixel[2]) << 16);
        }
    }
    return bitmap;
}
// H.264 frames can include padding (for example 160x96 for a 160x90
// picture). Crop to the visible aperture before sampling. The RGB output
// can lose the aperture during conversion, so keep the source geometry.
RECT pictureArea(IMFMediaType* type, UINT width, UINT height, RECT fallback = {}) {
    const auto valid = [width, height](RECT r) {
        return r.left >= 0 && r.top >= 0 && r.right > r.left && r.bottom > r.top &&
               UINT(r.right) <= width && UINT(r.bottom) <= height;
    };
    for (const GUID* key : {&MF_MT_MINIMUM_DISPLAY_APERTURE, &MF_MT_GEOMETRIC_APERTURE}) {
        MFVideoArea area{};
        UINT32 size = 0;
        if (SUCCEEDED(type->GetBlob(*key, reinterpret_cast<UINT8*>(&area), sizeof(area), &size)) &&
            size == sizeof(area) && area.Area.cx > 0 && area.Area.cy > 0 &&
            UINT(area.Area.cx) <= width && UINT(area.Area.cy) <= height) {
            const LONG x = area.OffsetX.value, y = area.OffsetY.value;
            RECT r{x, y, x + area.Area.cx, y + area.Area.cy};
            if (valid(r) && (UINT(area.Area.cx) != width || UINT(area.Area.cy) != height)) return r;
        }
    }
    return valid(fallback) ? fallback : RECT{0, 0, LONG(width), LONG(height)};
}
thumb::Bitmap sampleImage(IMFSourceReader* reader, IMFSample* sample, RECT sourceArea) {
    ComPtr<IMFMediaType> type;
    if (FAILED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &type))) return {};
    GUID subtype{};
    UINT64 size = 0;
    if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) || subtype != MFVideoFormat_RGB32 ||
        FAILED(type->GetUINT64(MF_MT_FRAME_SIZE, &size))) return {};
    const UINT width = UINT(size >> 32), height = UINT(size);
    if (!width || !height || width > 8192 || height > 8192 || uint64_t(width) * height > 16ull * 1024 * 1024)
        return {};
    const RECT area = pictureArea(type.Get(), width, height, sourceArea);
    auto crop = [&](const BYTE* top, LONG stride) -> thumb::Bitmap {
        if (!top || std::abs(int64_t(stride)) < int64_t(width) * 4) return {};
        return scaleFrame(top + ptrdiff_t(area.top) * stride + area.left * 4, stride,
                          UINT(area.right - area.left), UINT(area.bottom - area.top));
    };
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) return {};
    ComPtr<IMF2DBuffer> twoD;
    if (SUCCEEDED(buffer.As(&twoD))) {
        BYTE* top = nullptr;
        LONG stride = 0;
        if (SUCCEEDED(twoD->Lock2D(&top, &stride))) {
            auto result = crop(top, stride);
            twoD->Unlock2D();
            return result;
        }
    }
    BYTE* bytes = nullptr;
    DWORD length = 0;
    if (FAILED(buffer->Lock(&bytes, nullptr, &length))) return {};
    UINT32 rawStride = UINT32(-LONG(width * 4));
    type->GetUINT32(MF_MT_DEFAULT_STRIDE, &rawStride);
    const LONG stride = static_cast<LONG>(rawStride);
    const auto pitch = std::abs(int64_t(stride));
    thumb::Bitmap result;
    if (pitch >= int64_t(width) * 4 && uint64_t(pitch) * height <= length) {
        const BYTE* top = stride < 0 ? bytes + ptrdiff_t(pitch) * (height - 1) : bytes;
        result = crop(top, stride);
    }
    buffer->Unlock();
    return result;
}
Frames extract(Decoder& api, const AnimationRequest& job, const std::atomic<bool>& cancel) {
    Frames frames;
    if (!api.started || cancel || !locallyAvailable(job.path)) return frames;
    ComPtr<IMFAttributes> attrs;
    if (FAILED(api.attributes(&attrs, 2)) ||
        FAILED(attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE))) return frames;
    // Do not request hardware transforms: this is a small, low-priority
    // best-effort preview, independent of the playback engine.
    ComPtr<IMFSourceReader> reader;
    if (FAILED(api.open(job.path.c_str(), attrs.Get(), &reader)) || cancel) return frames;
    if (FAILED(reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE)) ||
        FAILED(reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE))) return frames;
    ComPtr<IMFMediaType> native;
    UINT64 nativeSize = 0;
    RECT sourceArea{};
    if (SUCCEEDED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &native)) &&
        SUCCEEDED(native->GetUINT64(MF_MT_FRAME_SIZE, &nativeSize))) {
        const UINT w = UINT(nativeSize >> 32), h = UINT(nativeSize);
        if (w > 8192 || h > 8192 || uint64_t(w) * h > 16ull * 1024 * 1024) return frames;
        sourceArea = pictureArea(native.Get(), w, h);
    }
    ComPtr<IMFMediaType> format;
    if (FAILED(api.mediaType(&format)) || FAILED(format->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
        FAILED(format->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32)) ||
        FAILED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, format.Get()))) return frames;
    PROPVARIANT duration{};
    const HRESULT durResult = reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &duration);
    const auto ticks = SUCCEEDED(durResult) && duration.vt == VT_UI8 ? duration.uhVal.QuadPart : 0;
    PropVariantClear(&duration);
    if (!ticks || ticks > uint64_t(INT64_MAX)) return frames;
    for (size_t i = 0; i < frames.size() && !cancel && locallyAvailable(job.path); ++i) {
        // For the last slot seek close to EOF, then keep the last decoded
        // sample; other slots select the frame at/just after the timestamp.
        const auto target = static_cast<LONGLONG>(i == 4 ? (ticks > 1'000'000 ? ticks - 1'000'000 : 0)
                                                       : (ticks / 4) * i);
        PROPVARIANT position{};
        position.vt = VT_I8;
        position.hVal.QuadPart = target;
        if (i && FAILED(reader->SetCurrentPosition(GUID_NULL, position))) continue;
        ComPtr<IMFSample> candidate;
        const auto deadline = GetTickCount64() + 1800;
        for (int samples = 0; samples < 120 && !cancel && GetTickCount64() < deadline; ++samples) {
            DWORD flags = 0;
            LONGLONG timestamp = 0;
            ComPtr<IMFSample> sample;
            if (FAILED(reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &timestamp, &sample))) break;
            if (sample) {
                candidate = std::move(sample);
                if (i != 4 && timestamp >= target) break;
            }
            if (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) break;
        }
        if (!cancel && candidate) frames[i] = sampleImage(reader.Get(), candidate.Get(), sourceArea);
        // Yield between seeks as well as running below normal CPU/I/O
        // priority. Control immediately returns to the scheduler on cancel.
        if (!cancel) Sleep(20);
    }
    return frames;
}
} // namespace

struct AnimatedThumbnails::Impl {
    struct Job {
        AnimationRequest request;
        std::shared_ptr<std::atomic<bool>> cancelled;
    };
    struct Done {
        Job job;
        Frames frames;
    };
    struct Cached {
        AnimationRequest request;
        Frames frames;
        ULONGLONG start = 0, lastUse = 0;
        unsigned phase = 0;
        bool any = false;
    };
    std::unordered_map<std::wstring, Cached> cache;
    std::vector<AnimationRequest> wanted;
    std::optional<ULONGLONG> pausedAt;
    ULONGLONG stableSince = 0;
    std::mutex mutex;
    std::condition_variable wake;
    std::optional<Job> queued, active;
    std::optional<Done> ready;
    bool stopping = false;
    std::thread worker;
    ~Impl() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
            if (queued) *queued->cancelled = true;
            if (active) *active->cancelled = true;
        }
        wake.notify_all();
        if (worker.joinable()) worker.join();
    }
    void run() {
        const bool background = SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN) != FALSE;
        if (!background) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
        const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        {
            Decoder decoder;
            for (;;) {
                Job job;
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    wake.wait(lock, [&] { return stopping || queued.has_value(); });
                    if (stopping) break;
                    job = std::move(*queued);
                    queued.reset();
                    active = job;
                }
                auto frames = extract(decoder, job.request, *job.cancelled);
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (!*job.cancelled) ready = Done{job, std::move(frames)};
                    active.reset();
                }
            }
        }
        if (SUCCEEDED(com)) CoUninitialize();
        if (background) SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
    }
};
AnimatedThumbnails::AnimatedThumbnails() : impl_(std::make_unique<Impl>()) {}
AnimatedThumbnails::~AnimatedThumbnails() = default;
bool AnimatedThumbnails::paused() const { return impl_->pausedAt.has_value(); }
void AnimatedThumbnails::setPaused(bool pause, ULONGLONG now) {
    if (pause == paused()) return;
    auto& p = *impl_;
    if (pause) {
        p.pausedAt = now;
        cancel();
    } else {
        // Exclude the inactive interval from each cached animation's clock.
        for (auto& pair : p.cache) pair.second.start += now - *p.pausedAt;
        p.pausedAt.reset();
    }
}
bool AnimatedThumbnails::extracting() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->active.has_value();
}
void AnimatedThumbnails::cancel() {
    auto& p = *impl_;
    std::lock_guard<std::mutex> lock(p.mutex);
    if (p.queued) *p.queued->cancelled = true;
    p.queued.reset();
    if (p.active) *p.active->cancelled = true;
    p.ready.reset();
}
void AnimatedThumbnails::clear() {
    cancel();
    impl_->cache.clear();
    impl_->wanted.clear();
}
std::vector<std::wstring> AnimatedThumbnails::update(const std::vector<AnimationRequest>& visible, bool allowExtraction, ULONGLONG now) {
    if (paused()) return {};
    auto& p = *impl_;
    if (p.wanted != visible) {
        p.wanted = visible;
        p.stableSince = now;
        cancel();
    }
    std::vector<std::wstring> repaint;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        if (p.ready) {
            auto item = std::move(*p.ready);
            p.ready.reset();
            const auto any = std::any_of(item.frames.begin(), item.frames.end(), [](const auto& frame) { return bool(frame); });
            const auto key = item.job.request.path;
            p.cache[key] = {std::move(item.job.request), std::move(item.frames), now, now, 0, any};
            if (any) repaint.push_back(key);
        }
    }
    for (const auto& job : visible) {
        auto it = p.cache.find(job.path);
        if (it == p.cache.end()) continue;
        auto& item = it->second;
        if (!(item.request == job)) {
            p.cache.erase(it);
            repaint.push_back(job.path);
            continue;
        }
        item.lastUse = now;
        const unsigned phase = unsigned((now - item.start) / 500 % 5);
        if (item.any && item.phase != phase) {
            const bool changed = item.frames[item.phase].get() != item.frames[phase].get();
            item.phase = phase;
            if (changed) repaint.push_back(job.path);
        }
    }
    // Twenty-four visible candidates, with a bounded 32-entry LRU including
    // negative results. Never repeatedly decode an unsupported video.
    while (p.cache.size() > entryLimit) {
        auto oldest = std::min_element(p.cache.begin(), p.cache.end(),
            [](const auto& l, const auto& r) { return l.second.lastUse < r.second.lastUse; });
        p.cache.erase(oldest);
    }
    if (!allowExtraction) {
        cancel();
        p.stableSince = now;
        return repaint;
    }
    if (now - p.stableSince < 700) return repaint;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        if (p.active || p.queued || p.ready) return repaint;
        for (const auto& job : visible) {
            if (p.cache.count(job.path)) continue;
            p.queued = Impl::Job{job, std::make_shared<std::atomic<bool>>(false)};
            if (!p.worker.joinable()) p.worker = std::thread([&p] { p.run(); });
            p.wake.notify_one();
            break;
        }
    }
    return repaint;
}
HBITMAP AnimatedThumbnails::image(const AnimationRequest& request) const {
    const auto it = impl_->cache.find(request.path);
    return it == impl_->cache.end() || !(it->second.request == request) ? nullptr :
        it->second.frames[it->second.phase].get();
}
} // namespace abser
