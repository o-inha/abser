#include "localization.h"
#include "media_jobs.h"
#include "thumbnail_queue.h"
#include "cloud.h"
#include "temporary_thumbnails.h"
#include <unordered_set>
#include <shobjidl.h>
#include <thumbcache.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <algorithm>

namespace abser {
using Microsoft::WRL::ComPtr;
namespace {
using thumb::Bitmap;

Bitmap fetchImage(IThumbnailCache* cache, const MediaRequest& job) {
    if (!cache)
        return {};
    const DWORD attributes = GetFileAttributesW(job.path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return {};
    const bool remote = job.onlineOnly || recallRequired(attributes);
    ComPtr<IShellItem> item;
    if (FAILED(SHCreateItemFromParsingName(job.path.c_str(), nullptr, IID_PPV_ARGS(&item))))
        return {};
    // The raw thumbnail cache supplies the image without Explorer's overlays.
    // Never ask for extraction, properties or a decoder on an online-only item.
    ComPtr<ISharedBitmap> shared;
    WTS_CACHEFLAGS flags{};
    WTS_THUMBNAILID id{};
    const auto mode = static_cast<WTS_FLAGS>(WTS_SCALETOREQUESTEDSIZE | (remote ? WTS_INCACHEONLY : WTS_EXTRACT));
    for (UINT pixels : {job.pixels, 256u, 96u, 48u, 32u}) {
        if (SUCCEEDED(cache->GetThumbnail(item.Get(), pixels, mode, shared.ReleaseAndGetAddressOf(), &flags, &id)) && shared)
            break;
        if (!remote) break;
    }
    if (!shared) return {};
    HBITMAP bitmap = nullptr;
    if (FAILED(shared->Detach(&bitmap)))
        return {};
    return Bitmap(bitmap);
}

// Query original media properties on the thumbnail worker. The bitmap from
// IThumbnailCache is scaled and may even have letterboxing or a filmstrip.
PixelSize sourcePixels(const std::wstring& path, bool video) {
    const auto flags = GetFileAttributesW(path.c_str());
    if (flags == INVALID_FILE_ATTRIBUTES || recallRequired(flags)) return {};
    static constexpr GUID videoFormat{0x64440491, 0x4c8b, 0x11d1, {0x8b,0x70,0x08,0x00,0x36,0xb1,0x1a,0x03}};
    static constexpr GUID imageFormat{0x6444048f, 0x4c8b, 0x11d1, {0x8b,0x70,0x08,0x00,0x36,0xb1,0x1a,0x03}};
    static constexpr PROPERTYKEY orientation{{0x14b81da1,0x0135,0x4d31,{0x96,0xd9,0x6c,0xbf,0xc9,0x67,0x1a,0x99}},274};
    const auto& format = video ? videoFormat : imageFormat;
    ComPtr<IShellItem2> item;
    PixelSize result;
    bool rotated = false;
    if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
        ULONG width = 0, height = 0;
        if (SUCCEEDED(item->GetUInt32(PROPERTYKEY{format, 3}, &width)) &&
            SUCCEEDED(item->GetUInt32(PROPERTYKEY{format, 4}, &height)))
            result = {uint32_t(width), uint32_t(height)};
        if (video) {
            ULONG degrees = 0;
            rotated = SUCCEEDED(item->GetUInt32(PROPERTYKEY{format, 99}, &degrees)) && degrees % 180 == 90;
        } else {
            PROPVARIANT value{};
            if (SUCCEEDED(item->GetProperty(orientation, &value))) {
                rotated = value.vt == VT_UI2 && value.uiVal >= 5 && value.uiVal <= 8;
                PropVariantClear(&value);
            }
        }
    }
    if (!result && !video) {
        // Some image codecs expose the header only through WIC. GetSize
        // does not require decoding the full-resolution image.
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)))
            frame->GetSize(&result.width, &result.height);
    }
    if (rotated) std::swap(result.width, result.height);
    return result;
}

// Hydrate the file without permanently pinning it. A sequential read also
// supports providers that implement recall-on-access without Cloud Files API.
bool hydrate(const std::wstring& path, const std::atomic<bool>& quit) {
    using Hydrate = HRESULT(WINAPI*)(HANDLE, LARGE_INTEGER, LARGE_INTEGER, DWORD, OVERLAPPED*);
    static auto fn =
        cloudApi() ? reinterpret_cast<Hydrate>(GetProcAddress(cloudApi(), "CfHydratePlaceholder")) : nullptr;
    const auto flags = GetFileAttributesW(path.c_str());
    if (flags == INVALID_FILE_ATTRIBUTES)
        return false;
    if (!recallRequired(flags))
        return true;
    constexpr DWORD sharing = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE file = CreateFileW(path.c_str(),
                              GENERIC_READ,
                              sharing,
                              nullptr,
                              OPEN_EXISTING,
                              FILE_FLAG_OVERLAPPED | FILE_FLAG_SEQUENTIAL_SCAN,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    OVERLAPPED op{};
    op.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!op.hEvent) {
        CloseHandle(file);
        return false;
    }
    auto finish = [&](DWORD& bytes) {
        while (!quit && WaitForSingleObject(op.hEvent, 100) == WAIT_TIMEOUT) {
        }
        if (quit)
            CancelIoEx(file, &op);
        return GetOverlappedResult(file, &op, &bytes, TRUE) != FALSE;
    };
    bool ok = false;
    if (fn && !quit) {
        LARGE_INTEGER start{}, size{};
        size.QuadPart = -1;
        const HRESULT hr = fn(file, start, size, 0, &op);
        DWORD bytes = 0;
        ok = hr == HRESULT_FROM_WIN32(ERROR_IO_PENDING) ? finish(bytes) : SUCCEEDED(hr);
    }
    if (!ok && !quit) {
        LARGE_INTEGER length{};
        ok = GetFileSizeEx(file, &length) != FALSE;
        std::vector<BYTE> buffer(512 * 1024);
        for (LONGLONG pos = 0; ok && pos < length.QuadPart && !quit;) {
            ResetEvent(op.hEvent);
            op.Offset = static_cast<DWORD>(pos);
            op.OffsetHigh = static_cast<DWORD>(pos >> 32);
            DWORD bytes = 0;
            ok = ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &bytes, &op) != FALSE;
            if (!ok && GetLastError() == ERROR_IO_PENDING)
                ok = finish(bytes);
            if (!bytes)
                ok = false;
            pos += bytes;
        }
    }
    CloseHandle(op.hEvent);
    CloseHandle(file);
    DWORD after = GetFileAttributesW(path.c_str());
    return ok && !quit && after != INVALID_FILE_ATTRIBUTES && !recallRequired(after);
}
} // namespace

double videoDuration(const std::wstring& path) {
    if (recallRequired(GetFileAttributesW(path.c_str())))
        return -1;
    ComPtr<IShellItem2> item;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))))
        return -1;
    // System.Media.Duration is expressed in 100 ns units.
    static constexpr PROPERTYKEY duration = {
        {0x64440490, 0x4c8b, 0x11d1, {0x8b, 0x70, 0x08, 0x00, 0x36, 0xb1, 0x1a, 0x03}}, 3};
    ULONGLONG ticks = 0;
    return SUCCEEDED(item->GetUInt64(duration, &ticks)) && ticks ? ticks / 1.0e7 : -1;
}

double cloudVideoDuration(const std::filesystem::path& folder, const std::wstring& path, bool onlineOnly,
                          double known) {
    const auto file = thumb::cacheFile(folder, path);
    const auto cached = thumb::readDuration(file);
    if (known < 0 && (onlineOnly || (cached && *cached >= 0))) return cached.value_or(-1);
    // Only read properties while the file is available. Playback can also
    // supply a duration for formats the Windows property handler missed.
    const auto attributes = GetFileAttributesW(path.c_str());
    if (known < 0 && (attributes == INVALID_FILE_ATTRIBUTES || recallRequired(attributes))) return -1;
    const auto seconds = known >= 0 ? known : videoDuration(path);
    if (!file.empty() && (!cached || *cached != seconds) && thumb::cacheFile(folder, path) == file &&
        (seconds >= 0 || !recallRequired(GetFileAttributesW(path.c_str()))))
        thumb::saveDuration(file, seconds);
    return seconds;
}

struct MediaJobs::Impl {
    struct Cached {
        Bitmap image;
        uint64_t lastUse;
        unsigned pixels;
    };
    struct Done {
        uint64_t version;
        MediaRequest job;
        Bitmap bitmap;
        PixelSize pixels;
    };
    using Cancel = std::shared_ptr<std::atomic<bool>>;
    struct Transfer {
        std::wstring path;
        Cancel cancelled;
    };
    struct Finished {
        Transfer job;
        bool success;
    };
    std::unordered_map<std::wstring, Cached> cache;
    std::unordered_map<std::wstring, Cancel> downloading;
    std::wstring previewDownload;
    std::atomic<bool> quit{false};
    std::mutex mutex;
    std::condition_variable wake;
    std::array<std::thread, 2> images;
    std::array<std::thread, 2> sync;
    std::array<std::deque<MediaRequest>, 2> queue;
    std::array<std::wstring, 2> active;
    std::array<std::wstring, 2> activeTransfers, shownTransfers;
    std::atomic<bool> fetching{false};
    std::array<std::deque<Transfer>, 2> transfers;
    std::vector<MediaRequest> inspect, changed;
    std::vector<Done> ready;
    std::vector<Finished> downloads;
    uint64_t version = 0, use = 0;

    std::filesystem::path folder;
    ThumbnailQueue viewport;
    std::unordered_map<std::wstring, const tr::Text*> skipped;
    std::unordered_set<std::wstring> attempted, displayed;
    std::wstring temporary, warning;
    ULONGLONG nextAttempt = 0;
    std::atomic<bool> cancel{false}, keep{false};
    std::thread retrieval;
    bool complete = false, temporaryDuration = false, temporaryVideo = false;
    thumb::Result result;
    uint64_t retrievalVersion = 0, availabilityEpoch = 0;

    void requestStop() {
        cancel = true;
        for (auto& transfer : downloading)
            *transfer.second = true;
        {
            std::lock_guard<std::mutex> lock(mutex);
            quit = true;
        }
        wake.notify_all();
    }
    ~Impl() {
        requestStop();
        if (retrieval.joinable())
            retrieval.join();
        for (auto& thread : sync)
            if (thread.joinable())
                thread.join();
        for (auto& thread : images)
            if (thread.joinable())
                thread.join();
    }
    void thumbnails(size_t lane) {
        SetThreadPriority(GetCurrentThread(), lane == 0 ? THREAD_PRIORITY_NORMAL : THREAD_PRIORITY_BELOW_NORMAL);
        const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ComPtr<IThumbnailCache> provider;
        CoCreateInstance(__uuidof(LocalThumbnailCache), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&provider));
        for (;;) {
            MediaRequest job;
            uint64_t token;
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock, [&] { return quit || !queue[lane].empty(); });
                if (quit)
                    break;
                job = std::move(queue[lane].front());
                queue[lane].pop_front();
                active[lane] = job.path;
                token = version;
            }
            auto fetch = [&] { return fetchImage(provider.Get(), job); };
            // Store ordinary synced previews and Windows cache hits too.
            // A large local image still needs its higher-resolution preview.
            const auto key = job.onlineOnly || job.synced ? thumb::cacheFile(folder, job.path) : thumb::Path{};
            auto bitmap = job.onlineOnly || (job.synced && job.pixels <= 448)
                ? thumb::loadPreview(key, job.path, fetch) : fetch();
            auto pixels = thumb::readPixels(key);
            if (!pixels && !job.onlineOnly && !quit) {
                pixels = sourcePixels(job.path, job.video);
                if (pixels && !key.empty() && thumb::cacheFile(folder, job.path) == key)
                    thumb::savePixels(key, pixels);
            }
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (token == version && active[lane] == job.path)
                    ready.push_back({token, std::move(job), std::move(bitmap), pixels});
                active[lane].clear();
            }
        }
        provider.Reset();
        if (SUCCEEDED(init))
            CoUninitialize();
    }
    void retrieve() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ComPtr<IThumbnailCache> provider;
        CoCreateInstance(__uuidof(LocalThumbnailCache), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&provider));
        for (;;) {
            std::wstring path;
            bool needDuration = false, video = false;
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock, [&] { return quit || (!temporary.empty() && !complete); });
                if (quit) break;
                path = temporary;
                needDuration = temporaryDuration;
                video = temporaryVideo;
            }
            auto output = thumb::retrieve(folder, path, cancel, keep, [&] {
                return fetchImage(provider.Get(), {path, false});
            }, [&] {
                return fetchImage(provider.Get(), {path, true});
            }, [&] { fetching = true; }, needDuration
                    ? std::function<double()>([&] { return videoDuration(path); })
                    : std::function<double()>{}, provider.Get() != nullptr,
                    [&] { return sourcePixels(path, video); });
            {
                std::lock_guard<std::mutex> lock(mutex);
                result = std::move(output);
                complete = true;
            }
            wake.notify_all();
        }
        provider.Reset();
        if (SUCCEEDED(init)) CoUninitialize();
    }
    void syncFiles(size_t lane) {
        for (;;) {
            Transfer job;
            std::vector<MediaRequest> check;
            {
                std::unique_lock<std::mutex> lock(mutex);
                auto& queue = transfers[lane];
                wake.wait(lock, [&] { return quit || (!queue.empty() && (queue.front().path != temporary || complete)) ||
                                           (queue.empty() && lane == 1 && !inspect.empty()); });
                if (quit)
                    break;
                if (!queue.empty()) {
                    job = std::move(queue.front());
                    queue.pop_front();
                    if (*job.cancelled) continue;
                    activeTransfers[lane] = job.path;
                } else
                    check.swap(inspect);
            }
            if (!check.empty()) {
                // Attribute queries do not read file contents. Recheck the
                // visible rows for downloads or evictions made outside Abser.
                for (auto& item : check) {
                    if (quit)
                        break;
                    // A scan queued before retrieval can observe the brief local
                    // copy. Never publish that as a permanent download after release.
                    uint64_t epoch;
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        if (temporary == item.path) continue;
                        epoch = availabilityEpoch;
                    }
                    auto flags = GetFileAttributesW(item.path.c_str());
                    if (flags == INVALID_FILE_ATTRIBUTES || recallRequired(flags) == item.onlineOnly)
                        continue;
                    item.onlineOnly = recallRequired(flags);
                    std::lock_guard<std::mutex> lock(mutex);
                    if (epoch == availabilityEpoch) changed.push_back(std::move(item));
                }
                continue;
            }
            bool ok = hydrate(job.path, *job.cancelled);
            std::lock_guard<std::mutex> lock(mutex);
            activeTransfers[lane].clear();
            downloads.push_back({std::move(job), ok});
        }
    }
};
MediaJobs::MediaJobs() : impl_(std::make_unique<Impl>()) {
}
MediaJobs::~MediaJobs() = default;
void MediaJobs::setCacheFolder(std::filesystem::path folder) {
    impl_->folder = std::move(folder);
}
void MediaJobs::requestStop() {
    impl_->requestStop();
}
bool MediaJobs::retrieving() const {
    return !impl_->temporary.empty();
}
bool MediaJobs::retrieving(const std::wstring& path) const {
    return !impl_->temporary.empty() && impl_->temporary == path;
}
std::wstring MediaJobs::retrievalWarning() {
    std::wstring warning;
    warning.swap(impl_->warning);
    return warning;
}
const wchar_t* MediaJobs::activityLabel(const std::wstring& path) const {
    const auto& p = *impl_;
    // The UI owns the request from enqueue to completion. The workers
    // report only the transfers that have actually started.
    const bool fetching = retrieving(path) && p.fetching;
    if (downloading(path)) {
        for (const auto& transfer : p.shownTransfers)
            if (transfer == path) return tr::downloadStatus();
        // An explicit download can take over a temporary thumbnail fetch.
        return fetching ? tr::downloadStatus() : tr::waitingStatus();
    }
    return fetching ? tr::retrieveStatus() : nullptr;
}
std::wstring MediaJobs::activity() const {
    auto& p = *impl_;
    for (const auto& path : p.shownTransfers)
        if (!path.empty() && downloading(path)) return std::wstring(tr::downloadStatus()) + L" · " + std::filesystem::path(path).filename().wstring();
    if (p.fetching && !p.temporary.empty())
        return std::wstring(activityLabel(p.temporary)) + L" · " + std::filesystem::path(p.temporary).filename().wstring();
    return {};
}
const wchar_t* MediaJobs::skippedReason(const std::wstring& path) const {
    const auto it = impl_->skipped.find(path);
    return it == impl_->skipped.end() ? nullptr : (*it->second)();
}
void MediaJobs::cancelRetrieval() {
    impl_->cancel = true;
    impl_->viewport = {};
}
void MediaJobs::refreshRetrieval() {
    impl_->viewport.refresh();
}
void MediaJobs::retrieveThumbnails(const std::vector<FileEntry>& files, const std::vector<size_t>& rows,
                                int first, int end, int offset, bool moving, bool video) {
    auto& p = *impl_;
    const auto now = GetTickCount64();
    // Observe movement even while a file is being fetched. It can finish
    // and be released normally, then the latest viewport supplies the next.
    if (!p.viewport.settled(first, end, offset, moving, now) || !p.temporary.empty() ||
        !p.downloading.empty() || now < p.nextAttempt) return;
    const auto* file = p.viewport.next(files, rows, [&](const FileEntry& f) {
        if (p.attempted.count(f.path)) return false;
        const auto cached = p.cache.find(f.path);
        return (video && f.duration < 0) || cached == p.cache.end() || !cached->second.image;
    }, video);
    if (!file) return;
    p.nextAttempt = now + 20;
    p.attempted.insert(file->path);
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        ++p.availabilityEpoch;
        p.temporary = file->path;
        p.temporaryDuration = video && file->duration < 0;
        p.temporaryVideo = video;
        p.retrievalVersion = p.version;
        p.cancel = false;
        p.keep = false;
        p.fetching = false;
    }
    if (!p.retrieval.joinable())
        p.retrieval = std::thread([&p] { p.retrieve(); });
    p.wake.notify_all();
}
void MediaJobs::clearImages() {
    auto& p = *impl_;
    cancelRetrieval();
    p.attempted.clear();
    p.displayed.clear();
    p.skipped.clear();
    p.cache.clear();
    std::lock_guard<std::mutex> lock(p.mutex);
    ++p.version;
    p.ready.clear();
    p.inspect.clear();
    p.changed.clear();
    for (auto& path : p.active)
        path.clear();
    for (auto& lane : p.queue)
        lane.clear();
}
void MediaJobs::prioritize(const std::vector<MediaRequest>& viewport, const std::wstring& selected) {
    auto& p = *impl_;
    p.displayed.clear();
    for (const auto& job : viewport) p.displayed.insert(job.path);
    // Replace the queue instead of appending. Fast scrolling only pays for
    // the single request already inside the shell. Selection has its own lane.
    std::lock_guard<std::mutex> lock(p.mutex);
    for (auto& lane : p.queue)
        lane.clear();
    for (const auto& job : viewport) {
        const auto cached = p.cache.find(job.path);
        if ((cached != p.cache.end() && cached->second.pixels >= job.pixels) || p.active[0] == job.path || p.active[1] == job.path)
            continue;
        if (std::any_of(p.ready.begin(), p.ready.end(), [&](const auto& r) { return r.job.path == job.path; }))
            continue;
        size_t lane = job.path == selected ? 0 : 1;
        p.queue[lane].push_back(job);
        if (!p.images[lane].joinable())
            p.images[lane] = std::thread([&p, lane] { p.thumbnails(lane); });
    }
    p.wake.notify_all();
}
HBITMAP MediaJobs::image(const std::wstring& path) {
    auto& p = *impl_;
    auto it = p.cache.find(path);
    if (it == p.cache.end())
        return nullptr;
    it->second.lastUse = ++p.use;
    return it->second.image.get();
}
void MediaJobs::retryImage(const std::wstring& path, bool keepPreview) {
    // A provider availability change is not a content change. Keep the
    // displayed bitmap until a replacement succeeds, even on a cache miss.
    auto& p = *impl_;
    auto cached = p.cache.find(path);
    if (keepPreview && cached != p.cache.end() && cached->second.image)
        cached->second.pixels = 0;
    else
        p.cache.erase(path);
    p.skipped.erase(path);
    p.attempted.erase(path);
    std::lock_guard<std::mutex> lock(p.mutex);
    for (auto& active : p.active)
        if (active == path)
            active.clear();
    p.ready.erase(
        std::remove_if(p.ready.begin(), p.ready.end(), [&](const auto& done) { return done.job.path == path; }),
        p.ready.end());
}
bool MediaJobs::collect(std::vector<DownloadResult>& results, std::vector<PreviewMetadata>& metadata) {
    auto& p = *impl_;
    std::vector<Impl::Done> ready;
    std::vector<Impl::Finished> completed;
    bool retrieved = false;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        p.shownTransfers = p.activeTransfers;
        p.downloads.swap(completed);
        ready.swap(p.ready);
        if (p.complete) {
            if (p.retrievalVersion == p.version) {
                if (p.result.pixels || p.result.duration.value_or(-1) >= 0)
                    metadata.push_back({p.temporary, p.result.duration.value_or(-1), p.result.pixels});
                // Off-screen results belong on disk. They must not evict
                // the visible thumbnails from the bounded bitmap cache.
                if (p.result.image) {
                    if (p.displayed.count(p.temporary))
                        ready.push_back({p.version, {p.temporary, true}, std::move(p.result.image)});
                    else {
                        // A previous visit may have cached an empty Shell result.
                        // Let the next visit load the JPEG that just completed.
                        auto old = p.cache.find(p.temporary);
                        if (old != p.cache.end() && !old->second.image) p.cache.erase(old);
                        ready.erase(std::remove_if(ready.begin(), ready.end(), [&](const auto& done) {
                            return !done.bitmap && done.job.path == p.temporary;
                        }), ready.end());
                    }
                }
                if (p.result.skipped)
                    p.skipped[p.temporary] = p.result.skipped;
                if (p.result.retry || p.cancel) {
                    if (p.result.retry) p.nextAttempt = GetTickCount64() + 500;
                    p.attempted.erase(p.temporary);
                    p.viewport.refresh();
                }
            }
            p.warning = std::move(p.result.warning);
            p.result = {};
            retrieved = p.displayed.count(p.temporary) != 0;
            p.temporary.clear();
            p.complete = false;
        }
    }
    for (auto& done : ready) {
        if (done.version != p.version)
            continue;
        if (done.pixels) metadata.push_back({done.job.path, -1, done.pixels});
        auto& item = p.cache[done.job.path];
        // A viewport cache miss can finish after the retrieval worker supplied an image.
        if (done.bitmap && (!item.image || done.job.pixels >= item.pixels))
            item.image = std::move(done.bitmap);
        item.pixels = std::max(item.pixels, done.job.pixels);
        item.lastUse = ++p.use;
    }
    while (p.cache.size() > 96) {
        auto oldest = std::min_element(
            p.cache.begin(), p.cache.end(), [](auto& l, auto& r) { return l.second.lastUse < r.second.lastUse; });
        p.cache.erase(oldest);
    }
    for (auto& result : completed) {
        if (*result.job.cancelled)
            continue;
        p.downloading.erase(result.job.path);
        if (p.previewDownload == result.job.path)
            p.previewDownload.clear();
        results.push_back({std::move(result.job.path), result.success});
    }
    return retrieved || !ready.empty();
}
void MediaJobs::cancelPreviewDownload() {
    auto& p = *impl_;
    if (p.previewDownload.empty())
        return;
    auto job = p.downloading.find(p.previewDownload);
    if (job != p.downloading.end()) {
        *job->second = true;
        p.downloading.erase(job);
    }
    p.previewDownload.clear();
}
void MediaJobs::inspectVisible(std::vector<MediaRequest> viewport) {
    if (viewport.empty())
        return;
    auto& p = *impl_;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        p.inspect = std::move(viewport);
    }
    if (!p.sync[1].joinable())
        p.sync[1] = std::thread([&p] { p.syncFiles(1); });
    p.wake.notify_all();
}
std::vector<MediaRequest> MediaJobs::changedAvailability() {
    auto& p = *impl_;
    std::vector<MediaRequest> result;
    std::lock_guard<std::mutex> lock(p.mutex);
    result.swap(p.changed);
    return result;
}
void MediaJobs::download(const std::wstring& path, bool forPlayback) {
    auto& p = *impl_;
    // A real download takes ownership. Wait for any in-flight release before
    // confirming local availability, even if the request raced with cleanup.
    if (retrieving(path)) p.keep = true;
    // Files explicitly requested via a cloud icon keep downloading even
    // when the selection changes. Browsing has its own cancellable worker.
    if (!forPlayback && p.previewDownload == path)
        p.previewDownload.clear();
    if (p.downloading.count(path))
        return;
    if (forPlayback) {
        cancelPreviewDownload();
        p.previewDownload = path;
    }
    const size_t lane = forPlayback ? 0 : 1;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    p.downloading.emplace(path, cancel);
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        // An idle lane starts this request immediately. Avoid flashing
        // “Waiting” before the first worker update reaches the UI.
        if (p.activeTransfers[lane].empty() && p.transfers[lane].empty() && path != p.temporary)
            p.shownTransfers[lane] = path;
        p.transfers[lane].push_back({path, cancel});
    }
    if (!p.sync[lane].joinable())
        p.sync[lane] = std::thread([&p, lane] { p.syncFiles(lane); });
    p.wake.notify_all();
}
bool MediaJobs::foregroundIdle() const {
    auto& p = *impl_;
    std::lock_guard<std::mutex> lock(p.mutex);
    return p.queue[0].empty() && p.queue[1].empty() && p.active[0].empty() &&
           p.active[1].empty() && p.ready.empty() && !p.displayed.count(p.temporary) && p.downloading.empty();
}
bool MediaJobs::busy() const {
    return !impl_->downloading.empty() || !impl_->temporary.empty();
}
bool MediaJobs::downloading(const std::wstring& path) const {
    return impl_->downloading.count(path) != 0;
}
} // namespace abser
