#include "animated_thumbnails.h"
#include "clip.h"
#include "temporary_thumbnails.h"
#include <objidl.h>
#include <gdiplus.h>
#include <iostream>
#include <set>
#include <stdexcept>

using namespace abser;
int main() {
    const auto path = std::filesystem::temp_directory_path() /
        (L"Abser animation # " + std::to_wstring(GetCurrentProcessId()) + L".mp4");
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() { std::error_code error; std::filesystem::remove(path, error); }
    } cleanup{path};
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) return 1;
    struct Graphics {
        ULONG_PTR token;
        ~Graphics() { Gdiplus::GdiplusShutdown(token); }
    } graphics{token};
    const auto cache = std::filesystem::path(path.wstring() + L".cache");
    struct CacheCleanup {
        std::filesystem::path path;
        ~CacheCleanup() { std::error_code ec; std::filesystem::remove_all(path, ec); }
    } removeCache{cache};
    try {
        makeVideo(path);
        AnimatedThumbnails tested;
        tested.setCacheFolder(cache);
        AnimationRequest request{path.wstring(), std::filesystem::file_size(path), 1};
        const std::vector<AnimationRequest> wanted{request};
        auto start = GetTickCount64();
        // Blocking foreground activity must not schedule an extraction.
        while (GetTickCount64() - start < 1000) {
            tested.update(wanted, false, GetTickCount64());
            if (tested.image(request)) throw std::runtime_error("Decoded during foreground activity");
            Sleep(25);
        }
        // The small local MP4 uses the same standard codec as video_tests.
        // Observe five different bitmap handles across at least one cycle.
        std::set<HBITMAP> frames;
        const auto until = GetTickCount64() + 15000;
        while (GetTickCount64() < until && frames.size() < 5) {
            tested.update(wanted, true, GetTickCount64());
            if (auto frame = tested.image(request)) {
                BITMAP bitmap{};
                if (!GetObjectW(frame, sizeof(bitmap), &bitmap) || bitmap.bmWidth != 160 || bitmap.bmHeight != 90)
                    throw std::runtime_error("Expected 160x90, got " + std::to_string(bitmap.bmWidth) +
                                             "x" + std::to_string(bitmap.bmHeight));
                frames.insert(frame);
            }
            Sleep(25);
        }
        if (frames.size() != 5) throw std::runtime_error("Did not decode five animation frames");
        // A fresh worker has no RAM frames. Deny video extraction and hold
        // the animation clock fixed to prove a disk hit needs no idle delay.
        AnimatedThumbnails restarted;
        restarted.setCacheFolder(cache);
        restarted.setScrolling(true);
        for (int i = 0; i < 10; ++i) {
            restarted.update(wanted, true, GetTickCount64());
            if (restarted.extracting() || restarted.hasResults() || restarted.image(request))
                throw std::runtime_error("Started new work before scrolling stopped");
            Sleep(10);
        }
        restarted.setScrolling(false);
        auto lookup = GetTickCount64();
        while (!restarted.image(request) && GetTickCount64() - lookup < 4000) {
            restarted.update(wanted, false, lookup, false);
            Sleep(10);
        }
        if (!restarted.image(request)) throw std::runtime_error("Restart decoded instead of reusing the cached sheet");
        std::cout << "Disk cache hit in " << GetTickCount64() - lookup << " ms without decoding video.\n";
        std::set<HBITMAP> restored;
        for (int i = 0; i < 5; ++i) {
            restarted.update(wanted, false, lookup + i * 500, false);
            if (auto h = restarted.image(request)) restored.insert(h);
        }
        if (restored.size() != 5) throw std::runtime_error("Disk cache lost animation frames");
        // Scroll over more than the previous 32-video limit, with fresh
        // decoding still forbidden. Returning to the first clip is a RAM hit.
        const auto sheet = thumb::cacheFile(cache, request.path).replace_extension(L".frames");
        const auto media = cache / "fixtures";
        std::filesystem::create_directories(media);
        std::vector<AnimationRequest> page;
        for (int i = 1; i <= 36; ++i) {
            const auto clip = media / (std::to_wstring(i) + L".mp4");
            std::filesystem::copy_file(path, clip);
            std::filesystem::copy_file(sheet, thumb::cacheFile(cache, clip.wstring()).replace_extension(L".frames"));
            page.push_back({clip.wstring(), request.size, 1});
            if (i % 12) continue;
            const auto deadline = GetTickCount64() + 3000;
            while (!restarted.image(page.back()) && GetTickCount64() < deadline) {
                restarted.update(page, false, lookup + 3000 + i, false);
                Sleep(10);
            }
            for (const auto& clipRequest : page)
                if (!restarted.image(clipRequest)) throw std::runtime_error("Missed cached animation after a scroll");
            page.clear();
        }
        restarted.setScrolling(true);
        if (!restarted.image(request)) throw std::runtime_error("Small animations still evicted after 32 clips");
        restarted.setScrolling(false);
        if (thumb::clearCache(cache, media).bytes != std::filesystem::file_size(sheet))
            throw std::runtime_error("Animation clear crossed a folder boundary");
        restarted.clear(path.parent_path());
        if (restarted.image(request) || !thumb::cacheSize(cache).bytes || thumb::clearCache(cache, path.parent_path()).bytes)
            throw std::runtime_error("Scoped clear failed to remove the animation");
        const auto frozen = tested.image(request);
        auto now = GetTickCount64();
        tested.setPaused(true, now);
        now += 86'401'000;
        if (!tested.update(wanted, true, now).empty() || tested.extracting() || tested.image(request) != frozen)
            throw std::runtime_error("Paused thumbnail advanced in the background");
        tested.setPaused(false, now);
        tested.update(wanted, true, now + 500);
        if (tested.image(request) == frozen || !frames.count(tested.image(request)))
            throw std::runtime_error("Reactivation did not resume the cached animation");
        auto obsolete = request;
        ++obsolete.modified;
        if (tested.image(obsolete)) throw std::runtime_error("Stale thumbnail returned for modified file");
        tested.clear();
        if (tested.image(request)) throw std::runtime_error("Cache did not clear");
        std::cout << "Five native MP4 frames, cache invalidation, and foreground gating passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
