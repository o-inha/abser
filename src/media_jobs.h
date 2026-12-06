#pragma once
#include "catalog.h"
#include <windows.h>
#include <memory>
#include <vector>

namespace abser {
struct ThumbnailJob {
    std::wstring path;
    bool onlineOnly;
};

struct DownloadResult {
    std::wstring path;
    bool success;
};

// All public methods run on the UI thread. The three workers never call the
// UI and hold no locks while asking the shell or provider for file contents.
class MediaJobs {
public:
    MediaJobs();
    ~MediaJobs();
    void clearImages();
    void prioritize(const std::vector<ThumbnailJob>& viewport, const std::wstring& selected);
    HBITMAP image(const std::wstring& path);
    bool collect(std::vector<DownloadResult>& results);
    void download(const std::wstring& path);
    bool busy() const;
    bool downloading(const std::wstring& path) const;
    void retryImage(const std::wstring& path);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
double videoDuration(const std::wstring& path);
} // namespace abser
