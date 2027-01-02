#pragma once
#include "localization.h"
#include "resolution.h"
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <windows.h>

namespace abser::thumb {
using Path = std::filesystem::path;
struct DeleteBitmap {
    void operator()(HBITMAP h) const {
        if (h) DeleteObject(h);
    }
};
using Bitmap = std::unique_ptr<std::remove_pointer_t<HBITMAP>, DeleteBitmap>;

struct State {
    DWORD volume = 0;
    LONGLONG id = 0, root = 0;
    ULONGLONG size = 0, modified = 0, bytes = 0;
    DWORD pin = 0;
    bool clean = false, remote = false;
    bool safe() const { return clean && (pin == 0 || pin == 2); }
    bool eligible() const { return safe() && remote && bytes == 0 && size != 0; }
    bool unchanged(const State& old) const {
        return safe() && volume == old.volume && id == old.id && root == old.root && size == old.size &&
               modified == old.modified && pin == old.pin;
    }
};
constexpr ULONGLONG reserve = 512ull << 20;
inline bool fits(ULONGLONG free, ULONGLONG size) { return free >= reserve && size <= free - reserve; }
Path cacheFile(const Path& folder, const std::wstring& path);
Bitmap read(const Path& file);
// Call on a worker. A hit never needs the Shell or the contents of the source file.
Bitmap loadPreview(const Path& file, const std::wstring& path, const std::function<Bitmap()>& fallback);
// Sidecar uses the same path/size/mtime key as the JPEG. -1 records an
// attempted but unavailable duration; absence means not yet attempted.
std::optional<double> readDuration(const Path& file);
bool saveDuration(const Path& file, double seconds);
PixelSize readPixels(const Path& file);
bool savePixels(const Path& file, PixelSize size);
bool save(const Path& file, HBITMAP image);
void trim(const Path& folder, uintmax_t limit = 256ull << 20);
struct CacheInfo {
    uintmax_t bytes = 0;
    bool ok = true;
};
CacheInfo cacheSize(const Path& folder);
// Empty scope clears the entire Abser preview cache. A folder scope is nonrecursive.
CacheInfo clearCache(const Path& folder, const Path& scope = {});
struct Result {
    Bitmap image;
    std::optional<double> duration;
    PixelSize pixels;
    std::wstring warning;
    bool retry = false;
    const tr::Text* skipped = nullptr;
};
Result retrieve(const Path& folder, const std::wstring& path, const std::atomic<bool>& cancel,
                const std::atomic<bool>& keep, const std::function<Bitmap()>& extract,
                const std::function<Bitmap()>& cached = {}, const std::function<void()>& onFetch = {},
                const std::function<double()>& probeDuration = {}, bool canExtract = true,
                const std::function<PixelSize()>& probePixels = {});
} // namespace abser::thumb
