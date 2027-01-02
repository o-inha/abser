#include "localization.h"
#include "temporary_thumbnails.h"
#include "cloud.h"
#include <algorithm>
#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>
#include <vector>
#include <fstream>
#include <unordered_set>
#include <unordered_map>
#include <mutex>
#include <cmath>

namespace abser::thumb {
namespace {
ULONGLONG joined(DWORD high, DWORD low) { return (ULONGLONG(high) << 32) | low; }
struct Handle {
    HANDLE value;
    ~Handle() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
    }
    operator HANDLE() const { return value; }
};
template <class T> T api(const char* name) {
    return cloudApi() ? reinterpret_cast<T>(GetProcAddress(cloudApi(), name)) : nullptr;
}
// Dynamically resolve Cloud Files as in cloud.h. Keep the standard info ABI
// usable on MinGW versions without cfapi.h, including room for file identity.
struct Standard {
    LARGE_INTEGER onDisk, validated, dirty, properties;
    DWORD pin, inSync;
    LARGE_INTEGER id, root;
    DWORD identityLength;
    BYTE identity[4096];
};
const auto query = api<HRESULT(WINAPI*)(HANDLE, int, void*, DWORD, DWORD*)>("CfGetPlaceholderInfo");
const auto hydrate =
    api<HRESULT(WINAPI*)(HANDLE, LARGE_INTEGER, LARGE_INTEGER, DWORD, OVERLAPPED*)>("CfHydratePlaceholder");
const auto dehydrate =
    api<HRESULT(WINAPI*)(HANDLE, LARGE_INTEGER, LARGE_INTEGER, DWORD, OVERLAPPED*)>("CfDehydratePlaceholder");
const auto setPin = api<HRESULT(WINAPI*)(HANDLE, int, DWORD, OVERLAPPED*)>("CfSetPinState");

bool inspect(HANDLE file, State& out) {
    BY_HANDLE_FILE_INFORMATION info{};
    Standard s{};
    DWORD count = 0;
    if (file == INVALID_HANDLE_VALUE || !query || !GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || info.nNumberOfLinks != 1 ||
        FAILED(query(file, 1 /* CF_PLACEHOLDER_INFO_STANDARD */, &s, sizeof(s), &count)) ||
        count < offsetof(Standard, identityLength) || !s.id.QuadPart)
        return false;
    out = {info.dwVolumeSerialNumber,
           s.id.QuadPart,
           s.root.QuadPart,
           joined(info.nFileSizeHigh, info.nFileSizeLow),
           joined(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime),
           ULONGLONG(s.onDisk.QuadPart),
           s.pin,
           s.inSync == 1 && s.dirty.QuadPart == 0 && !(info.dwFileAttributes & 0x80000 /* PINNED */),
           recallRequired(info.dwFileAttributes)};
    return true;
}
constexpr DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
bool snapshot(const std::wstring& path, State& out) {
    Handle h{CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, share, nullptr, OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    return inspect(h, out);
}
// Read through the provider only after verifying the very same handle.
// Cancelling still goes through the release path for partially received data.
bool fetch(const std::wstring& path, const State& initial, const std::atomic<bool>& cancel, bool& started) {
    Handle h{CreateFileW(path.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING,
                         FILE_FLAG_OVERLAPPED | FILE_FLAG_OPEN_NO_RECALL, nullptr)};
    State now;
    if (!inspect(h, now) || !now.eligible() || !now.unchanged(initial) || cancel) return false;
    Handle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    if (!event.value) return false;
    OVERLAPPED op{};
    op.hEvent = event;
    LARGE_INTEGER length{};
    length.QuadPart = -1;
    started = true;
    const auto hr = hydrate(h, {}, length, 0, &op);
    if (hr != HRESULT_FROM_WIN32(ERROR_IO_PENDING)) return SUCCEEDED(hr);
    while (!cancel && WaitForSingleObject(event, 100) == WAIT_TIMEOUT) {
    }
    if (cancel) CancelIoEx(h, &op);
    DWORD bytes = 0;
    return GetOverlappedResult(h, &op, &bytes, TRUE) != FALSE;
}
bool release(const std::wstring& path, const State& initial, const std::atomic<bool>& keep) {
    // Don't touch anything replaced, edited, pinned or open elsewhere.
    // Ask the provider to evict through Windows. Never delete or truncate.
    bool requested = false;
    for (int i = 0; i < 80; ++i) {
        if (keep) return true;
        if (i) Sleep(125);
        State now;
        if (!snapshot(path, now)) continue;
        if (now.bytes == 0 && now.remote) return true;
        if (requested) continue;
        if (!now.unchanged(initial)) return false;
        Handle h{
            CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
        if (!inspect(h, now)) continue;
        if (!now.unchanged(initial) || keep) return keep.load();
        LARGE_INTEGER length{};
        length.QuadPart = -1;
        if (dehydrate && SUCCEEDED(dehydrate(h, {}, length, 0, nullptr))) {
            requested = true;
        } else if (setPin && !keep && inspect(h, now) && now.unchanged(initial)) {
            // Some providers only honour an asynchronous "free up space" request.
            requested = SUCCEEDED(setPin(h, 2 /* CF_PIN_STATE_UNPINNED */, 0, nullptr));
            if (!requested) return false;
        }
    }
    return keep.load();
}
// Both the ordinary preview workers and the temporary download worker can
// contribute to the cache, including in separate Abser windows.
Path stagingFile(const Path& file) {
    return file.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
           std::to_wstring(GetCurrentThreadId()) + L".tmp";
}
void cacheWritten(const Path& file) {
    static std::atomic<unsigned> writes{0};
    if (writes.fetch_add(1, std::memory_order_relaxed) % 128 == 0) trim(file.parent_path());
}
std::mutex publish;
std::wstring digest(std::wstring key) {
    BYTE hash[16]{};
    if (FAILED(HashData(reinterpret_cast<BYTE*>(key.data()), DWORD(key.size() * sizeof(wchar_t)), hash, sizeof(hash))))
        return {};
    constexpr wchar_t hex[] = L"0123456789abcdef";
    std::wstring name;
    for (BYTE b : hash) {
        name += hex[b >> 4];
        name += hex[b & 15];
    }
    return name;
}
std::wstring folderPrefix(Path scope) {
    scope = scope.lexically_normal();
    if (!scope.has_filename() && scope.has_relative_path()) scope = scope.parent_path();
    auto name = scope.wstring();
    CharLowerBuffW(name.data(), DWORD(name.size()));
    return digest(name) + L"-";
}
std::wstring fileKey(const std::wstring& path, const WIN32_FILE_ATTRIBUTE_DATA& data) {
    return digest(path + L"|" + std::to_wstring(joined(data.nFileSizeHigh, data.nFileSizeLow)) + L"|" +
                  std::to_wstring(joined(data.ftLastWriteTime.dwHighDateTime, data.ftLastWriteTime.dwLowDateTime)));
}
} // namespace

Path cacheFile(const Path& folder, const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (folder.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return {};
    const auto key = fileKey(path, data);
    if (key.empty()) return {};
    const auto prefix = folderPrefix(Path(path).parent_path());
    const auto file = folder / (prefix + key + L".jpg");
    // Adopt existing v0.14.1 entries without copying or downloading media.
    for (const auto* ext : {L".jpg", L".duration"}) {
        const auto old = folder / (key + ext);
        if (GetFileAttributesW(old.c_str()) != INVALID_FILE_ATTRIBUTES) {
            std::lock_guard<std::mutex> lock(publish);
            MoveFileW(old.c_str(), (folder / (prefix + key + ext)).c_str());
        }
    }
    return file;
}
Bitmap read(const Path& file) {
    if (file.empty() || GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) return {};
    Gdiplus::Bitmap jpeg(file.c_str());
    HBITMAP image = nullptr;
    if (jpeg.GetLastStatus() != Gdiplus::Ok || jpeg.GetWidth() > 1024 || jpeg.GetHeight() > 1024 ||
        jpeg.GetHBITMAP(Gdiplus::Color(0, 0, 0), &image) != Gdiplus::Ok)
        return {};
    return Bitmap(image);
}
Bitmap loadPreview(const Path& file, const std::wstring& path, const std::function<Bitmap()>& fallback) {
    if (auto hit = read(file)) return hit;
    auto image = fallback ? fallback() : Bitmap{};
    if (image && !file.empty() && cacheFile(file.parent_path(), path) == file)
        save(file, image.get());
    return image;
}
bool save(const Path& file, HBITMAP image) {
    if (file.empty() || !image) return false;
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    if (ec) return false;
    static constexpr CLSID jpeg = {0x557cf401, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    const auto temp = stagingFile(file);
    Gdiplus::Bitmap bitmap(image, nullptr);
    if (bitmap.Save(temp.c_str(), &jpeg, nullptr) == Gdiplus::Ok) {
        std::lock_guard<std::mutex> lock(publish);
        if (MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            cacheWritten(file);
            return true;
        }
    }
    DeleteFileW(temp.c_str());
    return false;
}
std::optional<double> readDuration(const Path& file) {
    if (file.empty()) return {};
    auto sidecar = file;
    sidecar.replace_extension(L".duration");
    std::ifstream in(sidecar, std::ios::binary);
    double seconds = -1;
    if (!in.read(reinterpret_cast<char*>(&seconds), sizeof(seconds)) || in.peek() != EOF ||
        !std::isfinite(seconds) || seconds < -1 || seconds > 1e12) return {};
    return seconds;
}
PixelSize readPixels(const Path& file) {
    if (file.empty()) return {};
    auto sidecar = file;
    sidecar.replace_extension(L".pixels");
    std::ifstream in(sidecar, std::ios::binary);
    PixelSize size;
    if (!in.read(reinterpret_cast<char*>(&size), sizeof(size)) || in.peek() != EOF ||
        !size || size.width > 1000000 || size.height > 1000000) return {};
    return size;
}
namespace {
template<class T>
bool saveSidecar(const Path& file, const wchar_t* extension, const T& value) {
    auto sidecar = file;
    sidecar.replace_extension(extension);
    std::error_code ec;
    std::filesystem::create_directories(sidecar.parent_path(), ec);
    const auto temp = stagingFile(sidecar);
    {
        std::ofstream out(std::filesystem::path(temp), std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(&value), sizeof(value));
        out.close();
        if (!out) {
            DeleteFileW(temp.c_str());
            return false;
        }
    }
    std::lock_guard<std::mutex> lock(publish);
    if (MoveFileExW(temp.c_str(), sidecar.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        cacheWritten(file);
        return true;
    }
    DeleteFileW(temp.c_str());
    return false;
}
} // namespace
bool saveDuration(const Path& file, double seconds) {
    if (file.empty() || !std::isfinite(seconds) || seconds < -1 || seconds > 1e12) return false;
    return saveSidecar(file, L".duration", seconds);
}
bool savePixels(const Path& file, PixelSize size) {
    return !file.empty() && size && saveSidecar(file, L".pixels", size);
}
namespace {
bool owned(const Path& file) {
    if (file.extension() != L".jpg" && file.extension() != L".duration" && file.extension() != L".pixels" &&
        file.extension() != L".frames") return false;
    auto stem = file.stem().wstring();
    if (stem.size() == 65 && stem[32] == L'-') stem.erase(32, 1);
    else if (stem.size() != 32) return false;
    return stem.find_first_not_of(L"0123456789abcdef") == stem.npos;
}
// Enumerate cache files only. Do not follow links or remove the cache
// directory itself, even when the user requests a complete clear.
template<class Visit>
CacheInfo scanCache(const Path& folder, Visit visit) {
    CacheInfo info;
    if (folder.empty()) return info;
    WIN32_FIND_DATAW data{};
    auto h = FindFirstFileW((folder / L"*").c_str(), &data);
    if (h == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        info.ok = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        return info;
    }
    do {
        if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        Path file = folder / data.cFileName;
        if (!owned(file)) continue;
        const auto bytes = joined(data.nFileSizeHigh, data.nFileSizeLow);
        info.bytes += bytes;
        visit(file, bytes, joined(data.ftLastWriteTime.dwHighDateTime, data.ftLastWriteTime.dwLowDateTime), info);
    } while (FindNextFileW(h, &data));
    if (GetLastError() != ERROR_NO_MORE_FILES) info.ok = false;
    FindClose(h);
    return info;
}
} // namespace
CacheInfo cacheSize(const Path& folder) {
    return scanCache(folder, [](const Path&, uintmax_t, ULONGLONG, CacheInfo&) {});
}
CacheInfo clearCache(const Path& folder, const Path& scope) {
    const auto prefix = scope.empty() ? std::wstring{} : folderPrefix(scope);
    std::unordered_set<std::wstring> legacy;
    bool checkedLegacy = false;
    std::lock_guard<std::mutex> lock(publish);
    return scanCache(folder, [&](const Path& file, uintmax_t bytes, ULONGLONG, CacheInfo& info) {
        const auto stem = file.stem().wstring();
        if (!scope.empty() && stem.size() == 32) {
            // Legacy names have no folder identifier. Match only existing
            // direct children by metadata, never open their contents.
            if (!checkedLegacy) {
                checkedLegacy = true;
                std::error_code ec;
                for (std::filesystem::directory_iterator i(scope, ec), end; !ec && i != end; i.increment(ec)) {
                    WIN32_FILE_ATTRIBUTE_DATA data{};
                    const auto path = i->path().wstring();
                    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) &&
                        !(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) legacy.insert(fileKey(path, data));
                }
                if (ec) info.ok = false;
            }
            if (!legacy.count(stem)) return;
        } else if (stem.compare(0, prefix.size(), prefix) != 0) return;
        if (DeleteFileW(file.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND)
            info.bytes -= bytes;
        else
            info.ok = false;
    });
}
void trim(const Path& folder, uintmax_t limit) {
    // Evict each preview and its metadata together, so trimming never
    // causes a fresh cloud transfer just to replace a lost sidecar.
    struct Entry {
        ULONGLONG time = 0;
        uintmax_t bytes = 0;
        bool animation = false;
        std::vector<Path> files;
    };
    std::unordered_map<std::wstring, Entry> groups;
    auto info = scanCache(folder, [&](const Path& path, uintmax_t bytes, ULONGLONG time, CacheInfo&) {
        // Discard replaceable animation sheets before cloud stills and metadata.
        const bool animation = path.extension() == L".frames";
        auto& item = groups[animation ? path.filename().wstring() : path.stem().wstring()];
        item.animation = animation;
        item.time = std::max(item.time, time);
        item.bytes += bytes;
        item.files.push_back(path);
    });
    if (info.bytes <= limit) return;
    std::vector<Entry*> order;
    for (auto& pair : groups) order.push_back(&pair.second);
    std::sort(order.begin(), order.end(), [](auto a, auto b) {
        return a->animation != b->animation ? a->animation : a->time < b->time;
    });
    for (const auto* item : order) {
        if (info.bytes <= limit) break;
        for (const auto& file : item->files) DeleteFileW(file.c_str());
        info.bytes -= item->bytes;
    }
}
Result retrieve(const Path& folder, const std::wstring& path, const std::atomic<bool>& cancel,
                const std::atomic<bool>& keep, const std::function<Bitmap()>& extract,
                const std::function<Bitmap()>& cached, const std::function<void()>& onFetch,
                const std::function<double()>& probeDuration, bool canExtract,
                const std::function<PixelSize()>& probePixels) {
    Result result;
    if (cancel || keep || folder.empty()) return result;
    // Serialize across Abser windows too. Never queue a backlog behind a busy instance.
    Handle mutex{CreateMutexW(nullptr, FALSE, L"Local\\Abser.TemporaryThumbnail.v1")};
    if (!mutex.value) return result;
    DWORD status = WaitForSingleObject(mutex, 0);
    if (status != WAIT_OBJECT_0 && status != WAIT_ABANDONED) {
        result.retry = true;
        return result;
    }
    struct Unlock {
        HANDLE m;
        ~Unlock() { ReleaseMutex(m); }
    } unlock{mutex};
    const auto file = cacheFile(folder, path);
    if (file.empty()) return result;
    // Save Shell cache hits too. Windows may discard them on "Make online-only".
    result.image = loadPreview(file, path, cached);
    if (probeDuration) result.duration = readDuration(file);
    if (probePixels) result.pixels = readPixels(file);
    // A missing resolution alone never justifies downloading an old preview again.
    if (result.image && (!probeDuration || result.duration.has_value())) return result;
    if (cancel || keep || (!canExtract && !result.image)) return result;
    auto extractMissing = [&] {
        if (probePixels && !result.pixels) {
            result.pixels = probePixels();
            if (result.pixels && cacheFile(folder, path) == file)
                savePixels(file, result.pixels);
        }
        if (probeDuration && !result.duration.has_value()) {
            const double seconds = probeDuration();
            result.duration = std::isfinite(seconds) && seconds >= 0 ? seconds : -1;
            if (cacheFile(folder, path) == file)
                saveDuration(file, *result.duration);
        }
        if (!result.image && !cancel) {
            result.image = extract();
            if (result.image && cacheFile(folder, path) == file && !save(file, result.image.get()))
                result.warning = tr::saveThumbnail();
        }
    };
    // A synced video can be outside the viewport or have finished a manual
    // download since scheduling. Cache it without changing its cloud status.
    const auto flags = GetFileAttributesW(path.c_str());
    if (flags != INVALID_FILE_ATTRIBUTES && !recallRequired(flags)) {
        try {
            extractMissing();
        } catch (...) {
            result.warning = tr::createThumbnail();
        }
        return result;
    }
    State initial;
    if (!hydrate || !setPin || !snapshot(path, initial)) {
        result.skipped = &tr::placeholder;
        return result;
    }
    if (!initial.eligible()) {
        result.skipped = initial.bytes && initial.remote ? &tr::partial : &tr::noTemporary;
        return result;
    }
    ULARGE_INTEGER available{};
    if (!GetDiskFreeSpaceExW(Path(path).parent_path().c_str(), &available, nullptr, nullptr) ||
        !fits(available.QuadPart, initial.size)) {
        result.skipped = &tr::noSpace;
        return result;
    }
    if (cancel || keep) return result;
    if (onFetch) onFetch();
    bool started = false;
    const bool success = fetch(path, initial, cancel, started);
    if (!started) {
        result.skipped = &tr::cloudOpen;
        return result;
    }
    try {
        State local;
        if (success && !cancel && snapshot(path, local) && local.unchanged(initial) && !local.remote)
            extractMissing();
    } catch (...) {
        result.warning = tr::createThumbnail();
    }
    if (!result.image && !cancel && !keep)
        result.skipped = success ? &tr::noThumbnail : &tr::noDownload;
    if (!release(path, initial, keep)) {
        result.warning = tr::releaseWarning() + path;
    }
    return result;
}
} // namespace abser::thumb
