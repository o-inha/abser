#pragma once
#include "catalog.h"
#include <windows.h>
#include <memory>
#include <vector>

namespace abser {
struct MediaRequest {
    std::wstring path;
    bool onlineOnly;
    unsigned pixels = 448;
    bool synced = false;
    bool video = false;
};

struct PreviewMetadata { std::wstring path; double seconds; PixelSize pixels; };

struct DownloadResult {
    std::wstring path;
    bool success;
};

// All public methods run on the UI thread. The workers never call the
// UI and hold no locks while asking the shell or provider for file contents.
class MediaJobs {
  public:
    MediaJobs();
    ~MediaJobs();
    void setCacheFolder(std::filesystem::path folder);
    void requestStop();
    void clearImages();
    void cancelRetrieval();
    void refreshRetrieval();
    void retrieveThumbnails(const std::vector<FileEntry>& files, const std::vector<size_t>& rows,
                         int first, int end, int offset, bool moving, bool video);
    const wchar_t* activityLabel(const std::wstring& path) const;
    std::wstring activity() const;
    const wchar_t* skippedReason(const std::wstring& path) const;
    bool retrieving(const std::wstring& path) const;
    std::wstring retrievalWarning();
    void prioritize(const std::vector<MediaRequest>& viewport, const std::wstring& selected);
    HBITMAP image(const std::wstring& path);
    bool collect(std::vector<DownloadResult>& results, std::vector<PreviewMetadata>& metadata);
    void download(const std::wstring& path, bool forPlayback = false);
    void cancelPreviewDownload();
    void inspectVisible(std::vector<MediaRequest> viewport);
    std::vector<MediaRequest> changedAvailability();
    bool busy() const;
    bool retrieving() const;
    bool foregroundIdle() const;
    // True for both queued and active requests. Use activityLabel for display.
    bool downloading(const std::wstring& path) const;
    void retryImage(const std::wstring& path, bool keepPreview = false);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
double videoDuration(const std::wstring& path);
double cloudVideoDuration(const std::filesystem::path& folder, const std::wstring& path, bool onlineOnly,
                          double known = -1);
} // namespace abser
