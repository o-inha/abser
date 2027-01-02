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
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>

namespace abser {
namespace {
using Microsoft::WRL::ComPtr;
using Frame = std::shared_ptr<std::remove_pointer_t<HBITMAP>>;
using Frames = std::array<Frame, 5>;
constexpr int maxSide = 256;
// Budget the actual uncompressed bitmaps, plus a cap on handles and
// negative lookups so very small or unsupported clips cannot grow forever.
constexpr size_t memoryLimit = 64ull << 20;
constexpr size_t entryLimit = 128;
size_t bytesUsed(const Frames& frames) {
    size_t bytes = 0;
    for (const auto& frame : frames) {
        BITMAP info{};
        if (frame && GetObjectW(frame.get(), sizeof(info), &info))
            bytes += size_t(info.bmWidthBytes) * info.bmHeight;
    }
    return bytes;
}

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
// One tiny 3 x 2 JPEG per video keeps all five samples together. Its cache
// key and ownership rules are identical to the still thumbnail's.
thumb::Path sheetPath(const thumb::Path& folder, const AnimationRequest& request) {
    auto key = thumb::cacheFile(folder, request.path);
    if (!key.empty()) key.replace_extension(L".frames");
    return key;
}
thumb::Bitmap surface(int width, int height) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    return thumb::Bitmap(CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0));
}
bool copyTile(HBITMAP sheet, HBITMAP tile, int i, int w, int h, bool pack) {
    HDC src = CreateCompatibleDC(nullptr), dst = CreateCompatibleDC(nullptr);
    auto previousSrc = SelectObject(src, pack ? tile : sheet);
    auto previousDst = SelectObject(dst, pack ? sheet : tile);
    const int x = i % 3 * w, y = i / 3 * h;
    const bool ok = previousSrc && previousDst &&
        BitBlt(dst, pack ? x : 0, pack ? y : 0, w, h, src, pack ? 0 : x, pack ? 0 : y, SRCCOPY);
    SelectObject(src, previousSrc);
    SelectObject(dst, previousDst);
    DeleteDC(src);
    DeleteDC(dst);
    return ok;
}
Frames readSheet(const thumb::Path& file, const std::atomic<bool>& cancel) {
    auto sheet = thumb::read(file);
    BITMAP info{};
    if (!sheet || !GetObjectW(sheet.get(), sizeof(info), &info) || info.bmWidth % 3 || info.bmHeight % 2) return {};
    const int w = info.bmWidth / 3, h = info.bmHeight / 2;
    if (w <= 0 || h <= 0 || w > maxSide || h > maxSide) return {};
    Frames frames;
    for (int i = 0; i < int(frames.size()); ++i) {
        if (cancel) return {};
        frames[i] = surface(w, h);
        if (!frames[i] || !copyTile(sheet.get(), frames[i].get(), i, w, h, false)) return {};
    }
    GdiFlush();
    return frames;
}
void saveSheet(const thumb::Path& file, const Frames& frames) {
    BITMAP info{};
    if (!frames[0] || !GetObjectW(frames[0].get(), sizeof(info), &info)) return;
    const int w = info.bmWidth, h = info.bmHeight;
    auto sheet = surface(3 * w, 2 * h);
    if (!sheet) return;
    for (int i = 0; i < int(frames.size()); ++i) {
        if (!frames[i] || !GetObjectW(frames[i].get(), sizeof(info), &info) ||
            info.bmWidth != w || info.bmHeight != h ||
            !copyTile(sheet.get(), frames[i].get(), i, w, h, true)) return;
    }
    GdiFlush();
    thumb::save(file, sheet.get());
}
Frames extract(Decoder& api, const AnimationRequest& job, const std::atomic<bool>& cancel,
               const std::function<void(const Frames&)>& publish) {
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
        // The first two samples can already animate during slower seeks.
        if (i >= 1 && i + 1 < frames.size() && frames[i] && !cancel) publish(frames);
        SwitchToThread();
    }
    return frames;
}
} // namespace

struct AnimatedThumbnails::Impl {
    struct Job {
        AnimationRequest request;
        bool lookup;
        std::shared_ptr<std::atomic<bool>> cancelled;
    };
    struct Done {
        AnimationRequest request;
        Frames frames;
        bool complete;
    };
    struct Cached {
        AnimationRequest request;
        Frames frames;
        ULONGLONG start = 0, lastUse = 0;
        size_t bytes = 0;
        unsigned phase = 0;
        bool any = false, complete = false;
    };
    std::unordered_map<std::wstring, Cached> cache;
    std::optional<ULONGLONG> pausedAt;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Job> queued;
    std::optional<Job> active;
    std::vector<Done> ready;
    thumb::Path folder;
    bool stopping = false, scrolling = false;
    std::thread worker;
    ~Impl() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
            queued.clear();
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
            std::optional<Decoder> decoder;
            for (;;) {
                Job job;
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    wake.wait(lock, [&] { return stopping || !queued.empty(); });
                    if (stopping) break;
                    job = std::move(queued.front());
                    queued.pop_front();
                    active = job;
                }
                const auto key = folder.empty() ? thumb::Path{} : sheetPath(folder, job.request);
                Frames frames;
                if (job.lookup) {
                    if (!key.empty() && !*job.cancelled) frames = readSheet(key, *job.cancelled);
                } else if (!*job.cancelled) {
                    if (!decoder) decoder.emplace();
                    frames = extract(*decoder, job.request, *job.cancelled, [&](const Frames& partial) {
                        std::lock_guard<std::mutex> lock(mutex);
                        if (!*job.cancelled) ready.push_back({job.request, partial, false});
                    });
                    if (!*job.cancelled && !key.empty() && key == sheetPath(folder, job.request))
                        saveSheet(key, frames);
                }
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    const bool complete = !job.lookup || frames[0];
                    if (!*job.cancelled) ready.push_back({job.request, std::move(frames), complete});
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
void AnimatedThumbnails::setCacheFolder(std::filesystem::path folder) {
    // Configured during application startup before the lazy worker starts.
    if (!impl_->worker.joinable()) impl_->folder = std::move(folder);
}
bool AnimatedThumbnails::hasResults() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return !impl_->ready.empty();
}
bool AnimatedThumbnails::setScrolling(bool moving) {
    auto& p = *impl_;
    if (p.scrolling == moving) return false;
    p.scrolling = moving;
    if (moving) {
        // Drop queued reads on the first wheel event or scrollbar press.
        // Leave completed frames intact. The UI never waits for disk I/O.
        std::lock_guard<std::mutex> lock(p.mutex);
        p.queued.clear();
        if (p.active && p.active->lookup) *p.active->cancelled = true;
    }
    return true;
}
void AnimatedThumbnails::cancel() {
    auto& p = *impl_;
    std::lock_guard<std::mutex> lock(p.mutex);
    p.queued.clear();
    if (p.active) *p.active->cancelled = true;
    p.ready.clear();
}
void AnimatedThumbnails::clear(const std::filesystem::path& scope) {
    cancel();
    auto& cache = impl_->cache;
    for (auto it = cache.begin(); it != cache.end();) {
        if (scope.empty() || std::filesystem::path(it->first).parent_path() == scope)
            it = cache.erase(it);
        else ++it;
    }
}
std::vector<std::wstring> AnimatedThumbnails::update(const std::vector<AnimationRequest>& visible, bool allowExtraction,
                                                     ULONGLONG now, bool startNew) {
    if (paused()) return {};
    auto& p = *impl_;
    std::vector<std::wstring> repaint;
    std::lock_guard<std::mutex> lock(p.mutex);
    // Keep an in-progress job when a neighbouring tile appears or disappears.
    if (p.active && ((!p.active->lookup && !allowExtraction) ||
        std::find(visible.begin(), visible.end(), p.active->request) == visible.end()))
        *p.active->cancelled = true;
    for (auto& item : p.ready) {
        auto& cached = p.cache[item.request.path];
        if (!(cached.request == item.request)) {
            cached = {};
            cached.request = item.request;
        }
        if (!cached.any) cached.start = now;
        cached.frames = std::move(item.frames);
        cached.bytes = bytesUsed(cached.frames);
        cached.complete = item.complete;
        cached.lastUse = now;
        cached.any = std::any_of(cached.frames.begin(), cached.frames.end(), [](const auto& frame) { return bool(frame); });
        if (cached.any) repaint.push_back(item.request.path);
    }
    p.ready.clear();
    // Check *all* disk hits before opening the first uncached video. A warm
    // cache can load as soon as scrolling stops, even during playback.
    p.queued.clear();
    std::vector<Impl::Job> decode;
    for (const auto& job : visible) {
        auto it = p.cache.find(job.path);
        if (it != p.cache.end() && !(it->second.request == job)) {
            p.cache.erase(it);
            repaint.push_back(job.path);
            it = p.cache.end();
        }
        if (it != p.cache.end()) {
            auto& item = it->second;
            item.lastUse = now;
            const unsigned phase = unsigned((now - item.start) / 500 % 5);
            if (item.any && item.phase != phase) {
                if (item.frames[item.phase] != item.frames[phase]) repaint.push_back(job.path);
                item.phase = phase;
            }
            if (item.complete) continue;
        }
        if (p.scrolling || (p.active && p.active->request == job)) continue;
        if (it == p.cache.end() && !p.folder.empty())
            p.queued.push_back({job, true, std::make_shared<std::atomic<bool>>(false)});
        else if (allowExtraction && startNew)
            decode.push_back({job, false, std::make_shared<std::atomic<bool>>(false)});
    }
    for (auto& job : decode) p.queued.push_back(std::move(job));
    if (!p.queued.empty()) {
        if (!p.worker.joinable()) p.worker = std::thread([&p] { p.run(); });
        p.wake.notify_one();
    }
    size_t bytes = 0;
    for (const auto& entry : p.cache) bytes += entry.second.bytes;
    while (p.cache.size() > entryLimit || bytes > memoryLimit) {
        auto oldest = std::min_element(p.cache.begin(), p.cache.end(),
            [](const auto& l, const auto& r) { return l.second.lastUse < r.second.lastUse; });
        bytes -= oldest->second.bytes;
        p.cache.erase(oldest);
    }
    return repaint;
}
HBITMAP AnimatedThumbnails::image(const AnimationRequest& request) const {
    const auto it = impl_->cache.find(request.path);
    if (it == impl_->cache.end() || !(it->second.request == request)) return nullptr;
    const auto& item = it->second;
    if (!item.any) return nullptr;
    if (item.complete) return item.frames[item.phase].get();
    // Cycle the available prefix until the remaining seeks finish.
    const auto count = std::find(item.frames.begin(), item.frames.end(), nullptr) - item.frames.begin();
    return item.frames[count ? item.phase % count : item.phase].get();
}
} // namespace abser
