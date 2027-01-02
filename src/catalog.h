#pragma once
#include "resolution.h"

#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <map>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace abser {

// Keep the stored colour IDs 1..10. Zero means no tag and has no filter bit.
constexpr unsigned kCategoryCount = 11;
constexpr uint16_t kAllCategories = (1u << kCategoryCount) - 2u;

constexpr bool categoryVisible(int category, uint16_t mask) {
    mask &= kAllCategories;
    if (category == 0) return mask == 0 || mask == kAllCategories;
    return category > 0 && category < int(kCategoryCount) && (mask & (1u << category));
}
constexpr int kMinVideoHeight = 96, kMaxVideoHeight = 1080;
constexpr int kMaxNoteLength = 100000, kMinNoteSize = 9, kMaxNoteSize = 36;
// Selection and scroll offsets in a Windows EDIT are UTF-16 offsets. A
// character can take two units (a surrogate pair or a Windows line break).
constexpr int kMaxNoteUnits = 2 * kMaxNoteLength;
size_t noteLength(std::wstring_view text);
inline bool noteFits(std::wstring_view text) {
    return text.size() <= kMaxNoteLength || (text.size() <= kMaxNoteUnits && noteLength(text) <= kMaxNoteLength);
}
constexpr int kMaxThumbnailDelay = 9999;
using CategoryLabels = std::array<std::wstring, kCategoryCount>;

enum class SortColumn { Category = 0, Name = 1, Duration = 2, Modified = 3, Preview = 4, Status = 5 };

enum class MediaMode { Audio, Video, Image };

enum class PreviewLimit { LongestSide, Height, Width };

// Convert the chosen maximum dimension into a height for aspect-ratio fitting.
inline int previewHeightLimit(int pixels, double aspect, PreviewLimit limit) {
    double divisor = limit == PreviewLimit::Width ? aspect :
                     limit == PreviewLimit::LongestSide ? std::max(1.0, aspect) : 1.0;
    return std::max(1, int(std::floor(pixels / std::max(.0001, divisor))));
}

enum class Availability { Local, Synced, OnlineOnly };

struct FileEntry {
    std::wstring path;
    std::wstring name;
    int category = 0;
    double duration = -1.0; // Unknown until the background metadata worker reads it.
    int64_t modified = 0;   // Unix seconds, for local display.
    Availability availability = Availability::Local;
    bool directory = false;
    size_t parent = 0, section = 0; // Stable IDs within the open folder tree.
    int64_t created = 0;
    uint64_t sizeBytes = 0;
    std::wstring searchName; // folded once, never rebuilt on each keystroke
    PixelSize pixels; // Original dimensions, independent of preview size.
};

// A manual choice, independent of whether the current frame is visible.
struct VideoSize {
    bool enlarged = false;
    int height = 0; // logical pixels at 96 DPI, zero follows the configured maximum
    bool operator!=(const VideoSize& other) const { return enlarged != other.enlarged || height != other.height; }
};

struct ScrollAnchor {
    std::wstring path;
    int index = -1, offset = 0;
    bool tiles = false;
    int horizontal = 0;
};

struct BrowserView {
    std::wstring folder, selected;
    ScrollAnchor anchor;
    std::unordered_set<std::wstring> expanded;
    bool operator!=(const BrowserView& other) const {
        return folder != other.folder || selected != other.selected || expanded != other.expanded ||
               anchor.path != other.anchor.path || anchor.index != other.anchor.index ||
               anchor.offset != other.anchor.offset || anchor.tiles != other.anchor.tiles ||
               anchor.horizontal != other.anchor.horizontal;
    }
};

struct NoteView {
    int firstChar = 0, left = 0, start = 0, end = 0;
    bool operator!=(const NoteView& other) const {
        return firstChar != other.firstChar || left != other.left || start != other.start || end != other.end;
    }
};

struct Settings {
    float volume = 0.8f;
    int windowX = 100;
    int windowY = 100;
    int windowWidth = 380;
    int windowHeight = 760;
    std::array<int, 6> columnWidths{{34, 135, 56, 114, 56, 46}};
    std::array<SortColumn, 6> columnOrder{{SortColumn::Category, SortColumn::Preview, SortColumn::Name,
                                          SortColumn::Status, SortColumn::Duration, SortColumn::Modified}};
    unsigned columns = 63; // Stable SortColumn IDs, independent of visible order.
    bool japanese = false;
    bool wordWrap = true, notepadOpen = false;
    int noteSize = 12;
    NoteView noteView;
    std::array<BrowserView, 3> views;
    std::wstring note;
    bool showFolders = false, separatePaths = true, muted = false;
    MediaMode mode = MediaMode::Audio;
    bool audio() const { return mode == MediaMode::Audio; }
    bool video() const { return mode == MediaMode::Video; }
    bool image() const { return mode == MediaMode::Image; }
    std::wstring audioFolder, videoFolder, imageFolder;
    void remember(const std::wstring& path) {
        lastFolder = path;
        (image() ? imageFolder : video() ? videoFolder : audioFolder) = path;
        if (!separatePaths)
            audioFolder = videoFolder = imageFolder = path;
    }
    std::wstring pathFor(MediaMode target) const {
        const auto& own = target == MediaMode::Image   ? imageFolder
                          : target == MediaMode::Video ? videoFolder
                                                       : audioFolder;
        return separatePaths && !own.empty() ? own : lastFolder;
    }
    bool alignNameRight = false, alignDateRight = false;
    bool pauseOnBlur = true, grid = true, autoSyncFolder = false;
    bool retrieveThumbnails = false;
    bool animatedThumbnails = true;
    bool pauseThumbnails = true, videoAtBottom = false, clickToPause = false, loopMedia = false;
    int thumbnailDelay = 0; // Seconds after losing activation.
    bool showDate = true, showResolution = true, truncate = true;
    int perRow = 0, lastColor = -1;
    bool previewAlwaysOnTop = false;
    int previewMaxSize = 320; // logical pixels at 96 DPI
    PreviewLimit previewLimit = PreviewLimit::LongestSide;
    VideoSize videoSize;
    std::vector<std::wstring> saved, recent;
    bool categories() const { return (columns & 1u) != 0; }
    bool shows(SortColumn column) const { return (columns & (1u << static_cast<int>(column))) != 0; }
    void visit(const std::wstring& folder);
    int savedIndex(const std::wstring& folder) const;
    bool addSaved(const std::wstring& folder);
    bool moveSaved(const std::wstring& folder, int target);
    SortColumn sortColumn = SortColumn::Name;
    bool ascending = true;
    uint16_t categoryMask = kAllCategories;
    std::wstring lastFolder;
};

class MetadataStore {
  public:
    // Defaults to %LOCALAPPDATA%\Abser\metadata.txt on Windows.
    MetadataStore();
    explicit MetadataStore(std::filesystem::path file);
    bool load(std::wstring* error = nullptr);
    // Merge edits from other instances before atomically replacing the store.
    bool save(std::wstring* error = nullptr);
    int category(const std::wstring& fullPath) const;
    void setCategory(const std::wstring& fullPath, int category);
    CategoryLabels labelsFor(const std::wstring& folder) const;
    void setLabel(const std::wstring& folder, int category, const std::wstring& name);
    const std::filesystem::path& dataFile() const { return file_; }
    Settings settings;

  private:
    bool writeFile(std::wstring* error) const;
    Settings previous_;
    std::unordered_map<std::wstring, int> categoryEdits_;
    std::map<std::pair<std::wstring, int>, std::wstring> labelEdits_;
    std::filesystem::path file_;
    std::unordered_map<std::wstring, int> categories_;
    std::map<std::wstring, CategoryLabels> labels_;
};

struct ScanResult {
    std::wstring folder;
    std::vector<FileEntry> files;
    std::vector<std::wstring> onlineFiles; // Includes files outside the selected media mode.
    bool cloud = false;
    std::wstring error;
};

std::wstring normalizeDirectoryInput(const std::wstring& input);
std::wstring foldName(const std::wstring& value);
bool isImageFile(const std::wstring& filename);
bool isVideoFile(const std::wstring& filename);
bool isAudioFile(const std::wstring& filename);
ScanResult scanDirectory(const std::wstring& input, const MetadataStore& metadata, MediaMode mode = MediaMode::Audio,
                         const std::function<bool()>& cancelled = {});
// Natural filename order, including numeric segments (take2 before take10).
int naturalCompare(const std::wstring& left, const std::wstring& right);
void sortFiles(std::vector<FileEntry>& files, SortColumn column, bool ascending);
std::vector<FileEntry> filterFiles(const std::vector<FileEntry>& files, uint16_t categoryMask);

} // namespace abser
