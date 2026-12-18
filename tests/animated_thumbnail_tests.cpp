#include "animated_thumbnails.h"
#include "clip.h"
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
    try {
        makeVideo(path);
        AnimatedThumbnails tested;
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
