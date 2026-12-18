#include "temporary_thumbnails.h"
#include "cloud.h"
#include <algorithm>
#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>
#include <vector>
#include <fstream>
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
} // namespace

Path cacheFile(const Path& folder, const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (folder.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return {};
    auto key = path + L"|" + std::to_wstring(joined(data.nFileSizeHigh, data.nFileSizeLow)) + L"|" +
               std::to_wstring(joined(data.ftLastWriteTime.dwHighDateTime, data.ftLastWriteTime.dwLowDateTime));
    BYTE hash[16]{};
    if (FAILED(HashData(reinterpret_cast<BYTE*>(key.data()), DWORD(key.size() * sizeof(wchar_t)), hash, sizeof(hash))))
        return {};
    constexpr wchar_t hex[] = L"0123456789abcdef";
    std::wstring name;
    for (BYTE b : hash) {
        name += hex[b >> 4];
        name += hex[b & 15];
    }
    return folder / (name + L".jpg");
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
bool save(const Path& file, HBITMAP image) {
    if (file.empty() || !image) return false;
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    if (ec) return false;
    static constexpr CLSID jpeg = {0x557cf401, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    const auto temp = file.wstring() + L".tmp";
    Gdiplus::Bitmap bitmap(image, nullptr);
    if (bitmap.Save(temp.c_str(), &jpeg, nullptr) == Gdiplus::Ok &&
        MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING))
        return true;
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
bool saveDuration(const Path& file, double seconds) {
    if (file.empty() || !std::isfinite(seconds) || seconds < -1 || seconds > 1e12) return false;
    auto sidecar = file;
    sidecar.replace_extension(L".duration");
    std::error_code ec;
    std::filesystem::create_directories(sidecar.parent_path(), ec);
    const auto temp = sidecar.wstring() + L".tmp";
    {
        std::ofstream out(std::filesystem::path(temp), std::ios::binary | std::ios::trunc);
        if (!out.write(reinterpret_cast<const char*>(&seconds), sizeof(seconds))) return false;
    }
    if (MoveFileExW(temp.c_str(), sidecar.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(temp.c_str());
    return false;
}
void trim(const Path& folder, uintmax_t limit) {
    namespace fs = std::filesystem;
    struct Entry {
        fs::file_time_type time;
        Path path;
        uintmax_t size;
    };
    std::vector<Entry> entries;
    uintmax_t total = 0;
    std::error_code ec;
    for (fs::directory_iterator i(folder, ec), end; !ec && i != end; i.increment(ec)) {
        const auto& file = i->path();
        const auto name = file.stem().wstring();
        if ((file.extension() != L".jpg" && file.extension() != L".duration") || name.size() != 32 ||
            name.find_first_not_of(L"0123456789abcdef") != name.npos || !i->is_regular_file(ec))
            continue;
        auto size = i->file_size(ec);
        if (ec) continue;
        auto time = i->last_write_time(ec);
        if (ec) continue;
        total += size;
        entries.push_back({time, file, size});
    }
    if (total <= limit) return;
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.time < b.time; });
    for (const auto& e : entries) {
        if (total <= limit) break;
        if (fs::remove(e.path, ec)) total -= e.size;
    }
}
Result retrieve(const Path& folder, const std::wstring& path, const std::atomic<bool>& cancel,
                const std::atomic<bool>& keep, const std::function<Bitmap()>& extract,
                const std::function<Bitmap()>& cached, const std::function<void()>& onFetch,
                const std::function<double()>& probeDuration) {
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
    // Recheck the shell inside the cross-instance lock. Explorer may have
    // populated its cache since the row was first painted.
    if (cached) result.image = cached();
    if (!result.image) result.image = read(file);
    if (probeDuration) result.duration = readDuration(file);
    if (result.image && (!probeDuration || result.duration.has_value())) return result;
    State initial;
    if (!hydrate || !setPin || !snapshot(path, initial)) {
        result.skipped = L"Cloud placeholder unavailable";
        return result;
    }
    if (!initial.eligible()) {
        result.skipped = initial.bytes && initial.remote ? L"Partially available locally" : L"Unavailable for temporary download";
        return result;
    }
    ULARGE_INTEGER available{};
    if (!GetDiskFreeSpaceExW(Path(path).parent_path().c_str(), &available, nullptr, nullptr) ||
        !fits(available.QuadPart, initial.size)) {
        result.skipped = L"Insufficient free space";
        return result;
    }
    if (cancel || keep) return result;
    if (onFetch) onFetch();
    bool started = false;
    const bool success = fetch(path, initial, cancel, started);
    if (!started) {
        result.skipped = L"Could not open cloud file";
        return result;
    }
    try {
        State local;
        if (success && !cancel && snapshot(path, local) && local.unchanged(initial) && !local.remote) {
            if (probeDuration && !result.duration.has_value()) {
                const double seconds = probeDuration();
                result.duration = std::isfinite(seconds) && seconds >= 0 ? seconds : -1;
                if (cacheFile(folder, path) == file)
                    saveDuration(file, *result.duration);
            }
            if (!result.image) {
                result.image = extract();
                if (result.image && cacheFile(folder, path) == file && !save(file, result.image.get()))
                    result.warning = L"Could not save the thumbnail in local AppData.";
            }
        }
    } catch (...) {
        result.warning = L"Could not create the thumbnail.";
    }
    if (!result.image && !cancel && !keep)
        result.skipped = success ? L"No thumbnail available" : L"Download unavailable";
    if (!release(path, initial, keep)) {
        result.warning = L"Windows could not confirm this file was returned to online-only. "
                         L"Check its status in Explorer before trying again.\n\n" +
                         path;
    }
    static unsigned saved = 0;
    if ((result.image || result.duration) && saved++ % 32 == 0) trim(folder);
    return result;
}
} // namespace abser::thumb
