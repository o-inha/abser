#pragma once
#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace abser {
struct AnimationRequest {
    std::wstring path;
    uint64_t size = 0;
    int64_t modified = 0;
    bool operator==(const AnimationRequest& other) const {
        return path == other.path && size == other.size && modified == other.modified;
    }
};

// One lazily started background decoder, one outstanding video at a time.
// The UI uses the ordinary thumbnail whenever a frame isn't available.
class AnimatedThumbnails {
  public:
    AnimatedThumbnails();
    ~AnimatedThumbnails();
    AnimatedThumbnails(const AnimatedThumbnails&) = delete;
    AnimatedThumbnails& operator=(const AnimatedThumbnails&) = delete;
    void setCacheFolder(std::filesystem::path folder);
    void cancel();
    bool setScrolling(bool moving);
    bool hasResults() const;
    bool extracting() const;
    void setPaused(bool paused, ULONGLONG now);
    bool paused() const;
    void clear(const std::filesystem::path& scope = {});
    // Return the visible paths whose displayed frame changed.
    std::vector<std::wstring> update(const std::vector<AnimationRequest>& visible, bool allowExtraction,
                                     ULONGLONG now, bool startNew = true);
    HBITMAP image(const AnimationRequest& request) const;
  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace abser
