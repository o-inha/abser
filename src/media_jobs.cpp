#include "media_jobs.h"
#include "cloud.h"
#include <shobjidl.h>
#include <thumbcache.h>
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
struct DeleteBitmap {
    void operator()(HBITMAP h) const {
        if (h)
            DeleteObject(h);
    }
};
using Bitmap = std::unique_ptr<std::remove_pointer_t<HBITMAP>, DeleteBitmap>;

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
    HRESULT hr = cache->GetThumbnail(item.Get(), 448, mode, &shared, &flags, &id);
    if (FAILED(hr) || !shared)
        return {};
    HBITMAP bitmap = nullptr;
    if (FAILED(shared->Detach(&bitmap)))
        return {};
    return Bitmap(bitmap);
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

struct MediaJobs::Impl {
    struct Cached {
        Bitmap image;
        uint64_t lastUse;
    };
    struct Done {
        uint64_t version;
        MediaRequest job;
        Bitmap bitmap;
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
    std::array<std::deque<Transfer>, 2> transfers;
    std::vector<MediaRequest> inspect, changed;
    std::vector<Done> ready;
    std::vector<Finished> downloads;
    uint64_t version = 0, use = 0;

    ~Impl() {
        for (auto& transfer : downloading)
            *transfer.second = true;
        {
            std::lock_guard<std::mutex> lock(mutex);
            quit = true;
        }
        wake.notify_all();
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
            auto bitmap = fetchImage(provider.Get(), job);
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (token == version && active[lane] == job.path)
                    ready.push_back({token, std::move(job), std::move(bitmap)});
                active[lane].clear();
            }
        }
        provider.Reset();
        if (SUCCEEDED(init))
            CoUninitialize();
    }
    void syncFiles(size_t lane) {
        for (;;) {
            Transfer job;
            std::vector<MediaRequest> check;
            {
                std::unique_lock<std::mutex> lock(mutex);
                auto& queue = transfers[lane];
                wake.wait(lock, [&] { return quit || !queue.empty() || (lane == 1 && !inspect.empty()); });
                if (quit)
                    break;
                if (!queue.empty()) {
                    job = std::move(queue.front());
                    queue.pop_front();
                } else
                    check.swap(inspect);
            }
            if (!check.empty()) {
                // Attribute queries do not read file contents. Recheck the
                // visible rows for downloads or evictions made outside Abser.
                for (auto& item : check) {
                    if (quit)
                        break;
                    auto flags = GetFileAttributesW(item.path.c_str());
                    if (flags == INVALID_FILE_ATTRIBUTES || recallRequired(flags) == item.onlineOnly)
                        continue;
                    item.onlineOnly = recallRequired(flags);
                    std::lock_guard<std::mutex> lock(mutex);
                    changed.push_back(std::move(item));
                }
                continue;
            }
            if (*job.cancelled)
                continue;
            bool ok = hydrate(job.path, *job.cancelled);
            std::lock_guard<std::mutex> lock(mutex);
            downloads.push_back({std::move(job), ok});
        }
    }
};
MediaJobs::MediaJobs() : impl_(std::make_unique<Impl>()) {
}
MediaJobs::~MediaJobs() = default;
void MediaJobs::clearImages() {
    auto& p = *impl_;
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
    // Replace the queue instead of appending. Fast scrolling only pays for
    // the single request already inside the shell. Selection has its own lane.
    std::lock_guard<std::mutex> lock(p.mutex);
    for (auto& lane : p.queue)
        lane.clear();
    for (const auto& job : viewport) {
        if (p.cache.count(job.path) || p.active[0] == job.path || p.active[1] == job.path)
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
void MediaJobs::retryImage(const std::wstring& path) {
    // Discard old cache-only misses, including one still inside the shell
    // when the provider finished making this file locally available.
    auto& p = *impl_;
    p.cache.erase(path);
    std::lock_guard<std::mutex> lock(p.mutex);
    for (auto& active : p.active)
        if (active == path)
            active.clear();
    p.ready.erase(
        std::remove_if(p.ready.begin(), p.ready.end(), [&](const auto& done) { return done.job.path == path; }),
        p.ready.end());
}
bool MediaJobs::collect(std::vector<DownloadResult>& results) {
    auto& p = *impl_;
    std::vector<Impl::Done> ready;
    std::vector<Impl::Finished> completed;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        p.downloads.swap(completed);
        ready.swap(p.ready);
    }
    for (auto& done : ready) {
        if (done.version != p.version)
            continue;
        p.cache[done.job.path] = {std::move(done.bitmap), ++p.use};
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
    return !ready.empty();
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
        p.transfers[lane].push_back({path, cancel});
    }
    if (!p.sync[lane].joinable())
        p.sync[lane] = std::thread([&p, lane] { p.syncFiles(lane); });
    p.wake.notify_all();
}
bool MediaJobs::busy() const {
    return !impl_->downloading.empty();
}
bool MediaJobs::downloading(const std::wstring& path) const {
    return impl_->downloading.count(path) != 0;
}
} // namespace abser
