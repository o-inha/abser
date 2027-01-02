#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>
#include "frame_export.h"
#include <shellapi.h>
#include <uxtheme.h>
#include <dwmapi.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <ctime>
#include <future>
#include "temporary_thumbnails.h"
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <objidl.h>
#include <gdiplus.h>
#include "localization.h"
#include "browser.h"
#include "sections.h"
#include <deque>
#include "calendar.h"
#include "cloud.h"
#include "grid.h"
#include "notepad.h"
#include "media_jobs.h"
#include "animated_thumbnails.h"
#include "popup.h"
#include "ui.h"
#include "video.h"
#include "player_view.h"
#include "audio.h"
#include "catalog.h"
#include "file_drag.h"
#include "clipboard.h"
#include "slim_scrollbars.h"

namespace {
using namespace abser;
using namespace abser::ui;
constexpr UINT WM_SCAN = WM_APP + 1, WM_DURATION = WM_APP + 2, WM_AUDIO = WM_APP + 3, WM_AUDIO_READY = WM_APP + 4,
               WM_QUERY_AUDIO = WM_APP + 5, WM_BROWSE = WM_APP + 6, WM_REORDER = WM_APP + 7, WM_RENAME_FILE = WM_APP + 8;
constexpr UINT TIMER_UI = 1, TIMER_SAVE = 2, TIMER_CHECK = 3;
constexpr int ID_PATH = 101, ID_CALENDAR = 102, ID_LIST = 103, ID_VOLUME = 104, ID_PLAY = 105, ID_FILTER = 200;
constexpr int ID_MUTE = 106, ID_AUDIO = 108, ID_VIDEO = 109, ID_SEARCH = 110, ID_SETTINGS = 111,
              ID_GRID = 112, ID_NAME_SORT = 114, ID_DATE_SORT = 115, ID_IMAGE = 120, ID_RENAME = 121,
              ID_CLEAR_SEARCH = 122, ID_EXTRA_SORT = 123, ID_DATE_CHIP = 124;

struct App;
void layout(App& a);
void changeLanguage(App& a, bool japanese);
void drawTile(App& a, HDC dc, int index, const Grid::Tile& tile);
void paintEmpty(App& a, HDC dc, RECT r);
bool modifiedClick() {
    return ((GetKeyState(VK_SHIFT) | GetKeyState(VK_MENU) | GetKeyState(VK_CONTROL)) & 0x8000) != 0;
}
std::wstring contents(HWND edit) {
    int n = GetWindowTextLengthW(edit);
    std::wstring s(n + 1, 0);
    GetWindowTextW(edit, s.data(), n + 1);
    s.resize(n);
    return s;
}
struct ScanMessage {
    uint64_t generation;
    ScanResult result;
    FolderSections sections;
    size_t section = 0;
};
struct DurationMessage {
    uint64_t generation;
    std::vector<std::pair<std::wstring, double>> values;
};

class FolderWorker {
  public:
    explicit FolderWorker(HWND window) : window_(window), thread_([this] { run(); }) {}
    ~FolderWorker() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            quit_ = true;
            ++generation_;
        }
        cv_.notify_one();
        thread_.join();
    }
    uint64_t request(std::wstring path, const MetadataStore& store, std::unordered_set<std::wstring> reopen) {
        std::lock_guard<std::mutex> lock(mutex_);
        requests_.clear();
        extraProbes_.clear();
        requests_.push_back({0, std::move(path)});
        store_ = store;
        reopen_ = std::move(reopen);
        durations_ = needsDuration(store.settings);
        auto result = ++generation_;
        cv_.notify_one();
        return result;
    }
    void expand(size_t section, const std::wstring& path) {
        std::lock_guard<std::mutex> lock(mutex_);
        requests_.push_back({section, path});
        cv_.notify_one();
    }
    void probe(const std::wstring& path, double known = -1) {
        std::lock_guard<std::mutex> lock(mutex_);
        extraProbes_.emplace_back(path, known);
        cv_.notify_one();
    }
    void setView(const Settings& s) {
        std::lock_guard<std::mutex> lock(mutex_);
        durations_ = needsDuration(s);
        if (durations_)
            cv_.notify_one();
    }

  private:
    static bool needsDuration(const Settings& s) {
        return !s.image() &&
               (s.video() || s.sortColumn == SortColumn::Duration || s.shows(SortColumn::Duration));
    }
    void run() {
        struct ComApartment {
            HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            ~ComApartment() {
                if (SUCCEEDED(result))
                    CoUninitialize();
            }
        } apartment;
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        // New folder requests take priority over duration probes. Opening a
        // section leaves other scans and the current media source intact.
        struct Probe {
            std::wstring path;
            Availability availability;
            double known = -1;
        };
        std::deque<Probe> probes;
        uint64_t generation = 0;
        MetadataStore store;
        for (;;) {
            std::pair<size_t, std::wstring> request;
            std::unordered_set<std::wstring> reopen;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [&] { return quit_ || !requests_.empty() || (durations_ && (!probes.empty() || !extraProbes_.empty())); });
                if (quit_)
                    return;
                if (!requests_.empty()) {
                    request = std::move(requests_.front());
                    requests_.pop_front();
                    if (!request.first) {
                        generation = generation_.load();
                        store = store_;
                        reopen = std::move(reopen_);
                        probes.clear();
                    }
                } else {
                    for (auto& [path, known] : extraProbes_)
                        probes.push_front({std::move(path), Availability::Synced, known});
                    extraProbes_.clear();
                }
            }
            if (!request.second.empty()) {
                auto scan = std::make_unique<ScanMessage>();
                scan->generation = generation;
                scan->section = request.first;
                scan->result = scanDirectory(
                    request.second, store, store.settings.mode, [&] { return generation_.load() != generation; });
                if (generation_.load() != generation)
                    continue;
                if (!request.first) {
                    // Build an entire refreshed tree off the UI thread, then publish
                    // once. Only previously expanded, still reachable paths are read.
                    auto& entries = scan->result.files;
                    auto& tree = scan->sections;
                    for (auto& f : entries) tree.attach(f, 0);
                    for (size_t i = 0; !reopen.empty() && i < entries.size(); ++i) {
                        if (!entries[i].directory || !reopen.erase(entries[i].path)) continue;
                        const size_t id = entries[i].section;
                        auto child = scanDirectory(entries[i].path, store, store.settings.mode,
                                                   [&] { return generation_.load() != generation; });
                        if (generation_.load() != generation) break;
                        tree.nodes[id].expanded = true;
                        tree.nodes[id].loaded = child.error.empty();
                        tree.nodes[id].error = child.error;
                        scan->result.cloud |= child.cloud;
                        for (auto& path : child.onlineFiles) scan->result.onlineFiles.push_back(std::move(path));
                        for (auto& item : child.files) {
                            tree.attach(item, id);
                            entries.push_back(std::move(item));
                        }
                    }
                    if (generation_.load() != generation) continue;
                }
                for (const auto& file : scan->result.files)
                    if (!store.settings.image() && !file.directory &&
                        (store.settings.video() || file.availability != Availability::OnlineOnly))
                        probes.push_back({file.path, file.availability});
                if (PostMessageW(window_, WM_SCAN, 0, reinterpret_cast<LPARAM>(scan.get())))
                    scan.release();
                continue;
            }
            auto batch = std::make_unique<DurationMessage>();
            batch->generation = generation;
            const auto start = std::chrono::steady_clock::now();
            while (!probes.empty() && durations_ && generation_.load() == generation) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (!requests_.empty() || quit_)
                        break;
                }
                auto file = std::move(probes.front());
                probes.pop_front();
                const bool remote = file.availability == Availability::OnlineOnly ||
                    (file.availability == Availability::Synced && recallRequired(GetFileAttributesW(file.path.c_str())));
                const double duration = store.settings.video()
                    ? (file.availability == Availability::Local
                           ? videoDuration(file.path)
                           : cloudVideoDuration(store.dataFile().parent_path() / L"Thumbnails", file.path,
                                                remote, file.known))
                    : (remote ? -1 : probeDuration(file.path));
                batch->values.emplace_back(std::move(file.path), duration);
                if (batch->values.size() >= 16 ||
                    std::chrono::steady_clock::now() - start > std::chrono::milliseconds(140))
                    break;
            }
            if (!batch->values.empty() && generation_.load() == generation &&
                PostMessageW(window_, WM_DURATION, 0, reinterpret_cast<LPARAM>(batch.get())))
                batch.release();
        }
    }
    HWND window_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool quit_ = false;
    std::atomic<uint64_t> generation_{0};
    std::atomic<bool> durations_{true};
    std::deque<std::pair<size_t, std::wstring>> requests_;
    std::vector<std::pair<std::wstring, double>> extraProbes_;
    MetadataStore store_;
    std::unordered_set<std::wstring> reopen_;
    std::thread thread_;
};

enum class Transport { None, Audio, Video };

struct App {
    Notepad notes;
    // The browser can show a different media type while the original engine runs.
    Transport transport = Transport::None;
    Transport idleTransport() const {
        if (notes.open || store.settings.image()) return Transport::None;
        return store.settings.video() ? Transport::Video : Transport::Audio;
    }
    bool running() const {
        return awaiting.empty() && (playback.state == AudioState::Playing || playback.state == AudioState::Loading);
    }
    HWND focusView() const { return notes.open ? notes.edit : browser(); }
    HWND window{}, path{}, calendarButton{}, list{}, volume{}, play{}, tooltip{}, filters[kCategoryCount]{};
    HFONT font{}, smallFont{};
    HBRUSH bgBrush{}, panelBrush{};
    HIMAGELIST rowImages{};
    UINT dpi = 96;
    MetadataStore store;
    AudioEngine audio;
    std::unique_ptr<FolderWorker> worker;
    SlimScrollbars scrollbars;
    std::thread audioInit;
    bool audioReady = false, audioStarting = true, smokeTest = false, queuedPaused = false;
    std::wstring queuedPlay;
    std::vector<FileEntry> files;
    FolderSections sections;
    std::vector<FolderSections::Pin> pins;
    HWND pinned{};
    int pinnedHeight = 0;
    bool updatingRows = false;
    std::vector<size_t> visible;
    std::unordered_map<std::wstring, size_t> fileIndex;
    uint64_t generation = 0;
    bool suppressSelection = false, ready = false, loading = false, closing = false;
    bool durationSortDirty = false, captionLayoutDirty = false;
    HWND imagePopup{};
    std::wstring enlargedImage, activityTitle;
    std::wstring folder, notice;
    AudioSnapshot playback;
    WaveformSnapshot waveform;
    uint64_t dragSerial = 0;
    struct FilePress {
        HWND owner{};
        std::wstring path;
        POINT start{};
        RECT area{}, previewArea{};
        bool dragging = false, resume = false, fromPreview = false;
    } filePress;
    bool externalDrag = false, holdPausedDock = false, closeAfterDrag = false;
    HBITMAP displayedImage{};
    DWORD launchedPid = 0;
    std::wstring savedSelection, addressAtScanStart;
    int scale(int value) const { return MulDiv(value, static_cast<int>(dpi), 96); }
    RECT pathBox(int width) const {
        return {scale(10) + scale(102), scale(8), width - scale(10) - scale(30), scale(32)};
    }
    int logical(int value) const { return MulDiv(value, 96, static_cast<int>(dpi)); }
    int selected() const { return ListView_GetNextItem(list, -1, LVNI_SELECTED); }
    const FileEntry* entry(int row) const {
        return row >= 0 && static_cast<size_t>(row) < visible.size() && visible[row] < files.size()
                   ? &files[visible[row]]
                   : nullptr;
    }
    void dirty() {
        if (!closing)
            SetTimer(window, TIMER_SAVE, 500, nullptr);
    }
    HWND search{}, clearSearch{}, dateChip{}, extraSort{}, mute{}, nameSort{}, dateSort{}, music{}, movies{}, photos{}, gear{};
    PlayerView videoView{store.settings.videoSize};
    Grid grid;
    Popup popup;
    Calendar calendar;
    DateFilter dates;
    float effectiveVolume() const { return store.settings.muted ? 0.f : store.settings.volume; }
    void setLoop(bool enabled) {
        store.settings.loopMedia = enabled;
        audio.setLoop(enabled);
        player.setLoop(enabled);
    }
    void updateVolume() {
        audio.setVolume(effectiveVolume());
        player.setVolume(effectiveVolume());
        SetWindowTextW(mute, store.settings.muted ? tr::unmute() : tr::mute());
        InvalidateRect(mute, nullptr, FALSE);
        dirty();
    }
    void showCalendar() {
        RECT r{};
        GetWindowRect(calendarButton, &r);
        calendar.show(
            window, browser(), {r.right, r.bottom + scale(3)}, dpi, font, smallFont, dates, [this](DateFilter d) {
                dates = d;
                layoutHeadings();
                InvalidateRect(calendarButton, nullptr, FALSE);
                rebuild(false, true);
            });
    }
    void sortBy(SortColumn col) {
        auto& s = store.settings;
        if (col == s.sortColumn)
            s.ascending = !s.ascending;
        else {
            s.sortColumn = col;
            s.ascending = true;
        }
        worker->setView(s);
        rebuild();
        dirty();
    }
    CategoryFilter filter;
    CategoryLabels categoryLabels;
    VideoPlayer player;
    MediaJobs jobs;
    AnimatedThumbnails animations;
    std::future<thumb::CacheInfo> cacheTask;
    thumb::CacheInfo cacheInfo{};
    bool clearingCache = false, measuringCache = false, measuredCache = false;
    std::wstring cacheScope;
    ULONGLONG nextCacheCheck = 0;
    uint64_t cacheGeneration = 0;
    ULONGLONG lastAnimationTick = 0;
    bool appActive = false;
    ULONGLONG inactiveSince = GetTickCount64();
    bool cloud = false, checked = false, autoPlayWhenReady = false, frame = false;
    std::wstring query, previous, current, awaiting, revealed, revealAfterScan;
    std::vector<SortColumn> columns;
    RECT view{}, preview{};
    bool docked = false;
    double aspect = 16.0 / 9;
    std::pair<int, int> lastRange{-1, -1};
    int lastPriority = -1;
    bool thumbnails() const { return !store.settings.audio() && store.settings.grid; }
    HWND browser() const { return thumbnails() ? grid.window : list; }
    int listTop() const { return scale(store.settings.categories() ? 98 : 68); }
    void invalidateTransport() {
        if (transport == Transport::None)
            return;
        RECT r{};
        GetClientRect(window, &r);
        // The Media Engine owns the video surface once its first frame is
        // ready. Progress updates only need a small transport-sized bitmap.
        r.top = std::max(0L, transport == Transport::Video ? (frame ? preview.bottom : preview.top) : r.bottom - scale(152));
        r.bottom -= scale(44);
        InvalidateRect(window, &r, FALSE);
    }
    void rememberWidths() {
        for (int i = 0; i < static_cast<int>(columns.size()); ++i) {
            int width = logical(ListView_GetColumnWidth(list, i));
            if (width >= 16)
                store.settings.columnWidths[static_cast<int>(columns[i])] = width;
        }
    }
    void save() {
        if (!ready)
            return;
        rememberWidths();
        rememberView();
        store.settings.notepadOpen = notes.open;
        if (notes.edit) {
            store.settings.note = notes.text();
            store.settings.noteView = notes.view();
        }
        WINDOWPLACEMENT placement{sizeof(placement)};
        if (GetWindowPlacement(window, &placement)) {
            auto r = placement.rcNormalPosition;
            store.settings.windowX = r.left;
            store.settings.windowY = r.top;
            store.settings.windowWidth = logical(r.right - r.left);
            store.settings.windowHeight = logical(r.bottom - r.top);
        }
        std::wstring error;
        auto active = store.settings.categoryMask;
        if (filter.solo >= 0)
            store.settings.categoryMask = filter.previous;
        if (!store.save(&error)) {
            notice = error;
            InvalidateRect(window, nullptr, FALSE);
        }
        store.settings.categoryMask = active;
    }
    int lastColumnOffset = 0;
    void refreshFolderRows() {
        const int offset = GetScrollPos(list, SB_HORZ);
        if (offset == lastColumnOffset) return;
        lastColumnOffset = offset;
        if (!store.settings.showFolders) return;
        // Report view copies pixels sideways and repaints only the exposed
        // strip. Our folder headings stay fixed across the full viewport.
        RECT client{};
        GetClientRect(list, &client);
        const int first = ListView_GetTopIndex(list);
        const int end = std::min(int(visible.size()), first + ListView_GetCountPerPage(list) + 1);
        for (int row = first; row < end; ++row) {
            const auto* file = entry(row);
            RECT rect{};
            if (!file || !file->directory || !ListView_GetItemRect(list, row, &rect, LVIR_BOUNDS)) continue;
            rect.left = 0;
            rect.right = client.right;
            InvalidateRect(list, &rect, FALSE);
        }
    }
    bool showExtraSort = false, hasSearch = false, hasDate = false;
    void layoutHeadings(bool force = false) {
        if (!extraSort || !list || notes.open) return;
        const auto col = store.settings.sortColumn;
        const bool tiles = thumbnails();
        RECT client{};
        GetClientRect(window, &client);
        const int w = client.right;
        if (w <= 0) return;
        bool extra = col != SortColumn::Name && col != SortColumn::Modified;
        if (!tiles) {
            // Keep the chosen sort visible even if the user hides its column
            // or scrolls it out of the narrow Details viewport.
            auto it = std::find(columns.begin(), columns.end(), col);
            RECT cell{};
            const int index = int(it - columns.begin());
            extra = it == columns.end() || !Header_GetItemRect(ListView_GetHeader(list), index, &cell);
            if (!extra) {
                const int left = cell.left - GetScrollPos(list, SB_HORZ);
                extra = left < 0 || left + std::min(int(cell.right - cell.left), scale(100)) > w ||
                        cell.right - cell.left < scale(16);
            }
        }
        const bool text = GetWindowTextLengthW(search) > 0;
        const bool date = dates.active();
        if (!force && extra == showExtraSort && text == hasSearch && date == hasDate) return;
        showExtraSort = extra;
        hasSearch = text;
        hasDate = date;
        const int right = w - scale(40), x = scale(34), button = scale(24);
        const int chip = date ? scale(48) : 0;
        const int inset = text ? button : scale(6);
        // Keep the text editable even when a hidden sort heading shares this row.
        const int sortSpace = std::clamp(right - x - chip - inset - scale(60), 0, scale(104));
        const int searchEnd = right - (!tiles && extra ? sortSpace : 0);
        const int clearEnd = searchEnd - chip;
        MoveWindow(search, x, scale(42), std::max(1, clearEnd - x - inset), scale(16), TRUE);
        MoveWindow(clearSearch, clearEnd - button, scale(38), button, button, TRUE);
        ShowWindow(clearSearch, text ? SW_SHOWNA : SW_HIDE);
        if (date) MoveWindow(dateChip, clearEnd, scale(38), chip, button, TRUE);
        ShowWindow(dateChip, date ? SW_SHOWNA : SW_HIDE);
        const int split = extra ? w / 3 : w * 58 / 100;
        const int dateX = extra ? split * 2 : split;
        MoveWindow(nameSort, 0, listTop(), split, scale(21), TRUE);
        MoveWindow(dateSort, dateX, listTop(), w - dateX, scale(21), TRUE);
        for (HWND b : {nameSort, dateSort}) ShowWindow(b, tiles ? SW_SHOWNA : SW_HIDE);
        if (extra) {
            if (tiles) MoveWindow(extraSort, split, listTop(), split, scale(21), TRUE);
            else MoveWindow(extraSort, searchEnd, scale(38), right - searchEnd, button, TRUE);
        }
        ShowWindow(extraSort, extra ? SW_SHOWNA : SW_HIDE);
    }
    void headerSort() {
        layoutHeadings();
        InvalidateRect(extraSort, nullptr, FALSE);
        InvalidateRect(ListView_GetHeader(list), nullptr, FALSE);
        InvalidateRect(nameSort, nullptr, FALSE);
        InvalidateRect(dateSort, nullptr, FALSE);
    }
    void setColumns(bool force = false) {
        if (worker)
            worker->setView(store.settings);
        auto next = visibleColumns(store.settings, cloud);
        if (!force && next == columns)
            return;
        if (!force)
            rememberWidths();
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        for (int i = static_cast<int>(columns.size()) - 1; i >= 0; --i)
            ListView_DeleteColumn(list, i);
        columns = std::move(next);
        for (int i = 0; i < static_cast<int>(columns.size()); ++i) {
            int id = static_cast<int>(columns[i]);
            LVCOLUMNW c{};
            c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
            c.iSubItem = i;
            c.pszText = const_cast<LPWSTR>(tr::columns[id]());
            c.cx = scale(store.settings.columnWidths[id]);
            c.fmt = id == 2 ? LVCFMT_RIGHT : LVCFMT_LEFT;
            ListView_InsertColumn(list, i, &c);
        }
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        headerSort();
        scrollbars.refresh();
        InvalidateRect(list, nullptr, FALSE);
    }
    void priority(bool force = false) {
        const auto& s = store.settings;
        if (s.audio() || notes.open)
            return;
        auto [first, end] = thumbnails() || s.shows(SortColumn::Preview) ? viewportRows() : std::make_pair(0, 0);
        const int row = selected();
        if (!force && lastRange == std::make_pair(first, end) && lastPriority == row)
            return;
        lastRange = {first, end};
        lastPriority = row;
        std::vector<MediaRequest> requests;
        auto add = [&](int i) {
            if (auto file = entry(i); file && !file->directory)
                requests.push_back({file->path, file->availability == Availability::OnlineOnly,
                                    enlargedImage == file->path ? 1536u : 448u,
                                    file->availability == Availability::Synced, s.video()});
        };
        if (row >= 0)
            add(row);
        for (int i = first; i < end; ++i)
            if (i != row)
                add(i);
        jobs.prioritize(requests, entry(row) ? entry(row)->path : std::wstring{});
    }
    void updatePins() {
        if (!pinned || !ready || closing || updatingRows)
            return;
        if (notes.open) {
            ShowWindow(pinned, SW_HIDE);
            return;
        }
        if (sections.nodes.size() == 1 && pins.empty())
            return;
        const bool tiles = thumbnails();
        int inset = tiles ? 0 : scrollbars.bodyOffset();
        const int h = tiles ? grid.headerHeight() : scrollbars.itemHeight();
        const double first = tiles ? 0. : scrollbars.topRow();
        pins = sections.pins(
            files,
            visible,
            h,
            int(view.bottom - view.top) - inset,
            [&](int y) { return tiles ? grid.indexAt(y) : int(std::floor(first + double(y) / h)); },
            [&](int i) { return tiles ? grid.itemTop(i) : int(std::lround((i - first) * h)); });
        pinnedHeight = pins.empty() ? 0 : pins.back().top + pins.back().height;
        if (!pinnedHeight) {
            if (IsWindowVisible(pinned))
                ShowWindow(pinned, SW_HIDE);
            return;
        }
        SetWindowPos(pinned,
                     HWND_TOP,
                     view.left,
                     view.top + inset,
                     view.right - view.left - scale(8),
                     pinnedHeight,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(pinned, nullptr, FALSE);
    }
    RECT filenameBounds() const {
        RECT client{};
        GetClientRect(window, &client);
        return {scale(44), client.bottom - scale(89), client.right - scale(10), client.bottom - scale(68)};
    }
    bool overFilename(POINT pt) const {
        RECT r = filenameBounds();
        return transport != Transport::None && notice.empty() && !playback.path.empty() &&
               playback.state != AudioState::Error && PtInRect(&r, pt);
    }
    void revealPlaying() {
        if (notes.open || transport != idleTransport()) {
            switchMode(transport == Transport::Video ? MediaMode::Video : MediaMode::Audio);
            if (loading) {
                revealAfterScan = playback.path;
                return;
            }
        }
        auto found = fileIndex.find(playback.path);
        if (found == fileIndex.end())
            return;
        const size_t index = found->second;
        if (sections.positions[index] < 0) {
            for (auto parent = files[index].parent; parent; parent = sections.nodes[parent].parent)
                sections.nodes[parent].expanded = true;
            // Keep the search, date and colour filters intact. The current
            // file can be revealed until the next filter change.
            revealed = playback.path;
            rebuild(false, false, true);
        }
        const int row = sections.positions[index];
        if (row < 0)
            return;
        SetFocus(browser());
        ensureRow(row);
        priority(true);
    }
    void ensureRow(int row) {
        const auto* f = entry(row);
        if (!f)
            return;
        int depth = sections.nodes[f->parent].depth;
        int h = thumbnails() ? grid.headerHeight() : scrollbars.itemHeight();
        int slots =
            std::min(depth, int(view.bottom - view.top - (thumbnails() ? 0 : scrollbars.bodyOffset())) / (2 * h));
        if (thumbnails())
            grid.ensure(row, slots * h);
        else {
            ListView_EnsureVisible(list, row, FALSE);
            int top = ListView_GetTopIndex(list);
            if (slots && row < top + slots)
                ListView_Scroll(list, 0, (row - top - slots) * h);
        }
    }
    void toggleFolder(int row) {
        auto* f = entry(row);
        if (!f || !f->directory || loading)
            return;
        SetFocus(browser());
        auto& n = sections.nodes[f->section];
        n.expanded = !n.expanded;
        if (n.expanded && !n.loaded && !n.loading) {
            n.loading = true;
            n.error.clear();
            worker->expand(f->section, f->path);
        }
        int anchor = -1;
        for (auto pin : pins)
            if (pin.row == row)
                anchor = pin.top;
        rebuild(false, false, true);
        if (anchor >= 0) {
            if (thumbnails())
                grid.restoreTop(row, anchor);
            else
                ListView_Scroll(list, 0, (row - ListView_GetTopIndex(list)) * scrollbars.itemHeight() - anchor);
        }
        updatePins();
    }
    bool retrievesThumbnails() const {
        return cloud && store.settings.retrieveThumbnails && !store.settings.audio() &&
               (store.settings.video() || thumbnails() || store.settings.shows(SortColumn::Preview));
    }
    std::pair<int, int> viewportRows() const {
        const int count = static_cast<int>(visible.size());
        const int body = int(view.bottom - view.top) - (thumbnails() ? 0 : scrollbars.bodyOffset());
        if (!count || body <= pinnedHeight) return {0, 0};
        if (thumbnails()) {
            auto [first, end] = grid.range();
            if (pinnedHeight) first = grid.indexAt(pinnedHeight);
            return {first, std::min(end, count)};
        }
        // Include partial rows, excluding rows fully behind sticky headers.
        const int h = scrollbars.itemHeight();
        const double top = scrollbars.topRow();
        return {std::clamp(int(std::floor(top + double(pinnedHeight) / h)), 0, count),
                std::clamp(int(std::ceil(top + double(body) / h)), 0, count)};
    }
    bool scrolling() const { return thumbnails() ? grid.scrolling() : scrollbars.scrolling(); }
    void retrieveThumbnails() {
        if (!retrievesThumbnails() || clearingCache || loading || closing || IsIconic(window)) return;
        auto [first, end] = viewportRows();
        const int offset = thumbnails() ? grid.scrollOffset() : ListView_GetTopIndex(list);
        jobs.retrieveThumbnails(files, visible, first, end, offset, scrolling(), store.settings.video());
    }
    void rebuild(bool sort = true, bool reset = false, bool preserve = false, bool captionsOnly = false) {
        if (reset || (!sort && !preserve))
            revealed.clear();
        std::wstring selectedPath;
        if (auto f = entry(selected()))
            selectedPath = f->path;
        else if (!playback.path.empty() && transport == idleTransport())
            selectedPath = playback.path;
        else if (reset)
            selectedPath = savedSelection;
        updatingRows = true;
        suppressSelection = true;
        ListView_SetItemState(list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        if (sort) {
            sortFiles(files, store.settings.sortColumn, store.settings.ascending);
            fileIndex.clear();
            fileIndex.reserve(files.size());
            for (size_t i = 0; i < files.size(); ++i)
                fileIndex.emplace(files[i].path, i);
            sections.index(files);
        }
        sections.flatten(files, visible, [&](const auto& f) {
            return (!revealed.empty() && f.path == revealed) || (matches(f, store.settings, query) && dates.matches(f));
        });
        if (!captionsOnly) jobs.refreshRetrieval();
        const auto found = fileIndex.find(selectedPath);
        int restore = found == fileIndex.end() ? -1 : sections.positions[found->second];
        ListView_SetItemCountEx(list, static_cast<int>(visible.size()), LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
        if (restore >= 0) {
            ListView_SetItemState(list, restore, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            if (!thumbnails() && !preserve)
                ensureRow(restore);
        } else if (!visible.empty() && reset)
            ListView_EnsureVisible(list, 0, FALSE);
        suppressSelection = false;
        if (thumbnails()) {
            hideResolution();
            grid.layout(view, dpi, font, smallFont, store.settings, static_cast<int>(visible.size()), cloud, reset, preserve);
            if (reset && !preserve && restore >= 0)
                ensureRow(restore);
        }
        updatingRows = false;
        headerSort();
        scrollbars.refresh();
        updatePins();
        if (thumbnails())
            positionVideo();
        InvalidateRect(browser(), nullptr, FALSE);
        InvalidateRect(window, nullptr, FALSE);
        priority(true);
    }
    bool scrubbing = false;
    double scrubProgress = 0;
    ULONGLONG lastScrub = 0;
    bool overWave(POINT pt) const {
        return transport == Transport::Audio && !playback.path.empty() && playback.durationSeconds > 0 &&
               playback.state != AudioState::Error && PtInRect(&preview, pt);
    }
    void scrubWave(int x, bool exact) {
        scrubProgress = std::clamp(double(x - preview.left) / std::max(1L, preview.right - preview.left - 1), 0., 1.);
        const auto now = GetTickCount64();
        if (exact || now - lastScrub >= 32) {
            lastScrub = now;
            audio.seek(scrubProgress * playback.durationSeconds);
            updateAudio();
        }
        InvalidateRect(window, &preview, FALSE);
    }
    void cancelScrub() {
        if (scrubbing && GetCapture() == window) ReleaseCapture();
        scrubbing = false;
    }
    void stop() {
        holdPausedDock = false;
        closeImage();
        cancelScrub();
        jobs.cancelPreviewDownload();
        queuedPlay.clear();
        queuedPaused = false;
        awaiting.clear();
        autoPlayWhenReady = false;
        audio.stop();
        player.stop();
        if (transport == Transport::Video && thumbnails() && !playback.path.empty())
            InvalidateRect(grid.window, nullptr, FALSE);
        frame = false;
        playback = {};
        waveform = {};
        if (transport != idleTransport()) {
            transport = idleTransport();
            docked = false;
            layout(*this);
        } else positionVideo();
        invalidateTransport();
        InvalidateRect(play, nullptr, FALSE);
    }
    void pause() {
        if (transport == Transport::None)
            return;
        if (!awaiting.empty()) {
            autoPlayWhenReady = false;
            playback.state = AudioState::Paused;
        } else if (transport == Transport::Video)
            player.pause();
        else if (audioStarting) {
            if (!queuedPlay.empty()) {
                queuedPaused = true;
                playback.state = AudioState::Paused;
            }
        } else
            audio.pause();
        updateAudio();
        InvalidateRect(play, nullptr, FALSE);
    }
    bool onlineOnly(int row) {
        if (!cloud)
            return false;
        auto& file = files[visible[row]];
        if (file.availability == Availability::OnlineOnly && jobs.retrieving(file.path))
            return true;
        if (file.availability == Availability::Local)
            return false;
        // A provider can evict (or hydrate) data while this folder is open.
        // Check the attributes again before handing the file to a decoder.
        const DWORD flags = GetFileAttributesW(file.path.c_str());
        if (flags != INVALID_FILE_ATTRIBUTES) {
            auto availability = recallRequired(flags) ? Availability::OnlineOnly : Availability::Synced;
            if (availability != file.availability) {
                file.availability = availability;
                jobs.retryImage(file.path, true);
                priority(true);
                InvalidateRect(browser(), nullptr, FALSE);
            }
        }
        return file.availability == Availability::OnlineOnly;
    }
    void playRow(int row, bool forceSync = false) {
        animations.cancel();
        cancelScrub();
        const auto* f = entry(row);
        if (!f)
            return;
        if (f->directory) return;
        const auto value = f->path;
        // A real media choice replaces the old transport. Restoring a tab's
        // list selection suppresses this callback and never starts a decoder.
        if (transport != idleTransport()) stop();
        if (!forceSync && !store.settings.image() && playback.path == value &&
            (playback.state == AudioState::Playing || playback.state == AudioState::Loading))
            return;
        holdPausedDock = false;
        if (value != current) {
            closeImage();
            jobs.cancelPreviewDownload();
            previous = current;
            current = value;
        }
        notice.clear();
        autoPlayWhenReady = false;
        awaiting.clear();
        if (store.settings.image()) {
            InvalidateRect(browser(), nullptr, FALSE);
            priority(true);
            return;
        }
        // Show the selection on mouse-down, before cloud checks or decoder startup.
        if (thumbnails() && filePress.owner == grid.window)
            RedrawWindow(grid.window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
        if (onlineOnly(row)) {
            stop();
            awaiting = value;
            autoPlayWhenReady = forceSync;
            playback = {value, L"", autoPlayWhenReady ? AudioState::Loading : AudioState::Paused, -1, 0};
            if (autoPlayWhenReady)
                jobs.download(value, true);
        } else if (store.settings.video()) {
            frame = false;
            videoView.hide();
            player.play(videoView.surface, value, effectiveVolume());
            updateAudio();
            if (!frame)
                positionVideo();
        } else if (audioStarting) {
            queuedPlay = value;
            queuedPaused = false;
            playback = {value, L"", AudioState::Loading, -1.0, 0.0};
        } else
            audio.play(value);
        invalidateTransport();
        InvalidateRect(browser(), nullptr, FALSE);
        priority(true);
    }
    void selectRow(int row, bool repeat = false) {
        if (!entry(row))
            return;
        const bool same = selected() == row;
        ListView_SetItemState(list, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        if (same && repeat) {
            updateAudio();
            const auto* file = entry(row);
            if (file && !store.settings.image() && playback.path == file->path &&
                (playback.state == AudioState::Playing || playback.state == AudioState::Loading))
                return;
            if (file && !store.settings.image() && playback.path == file->path &&
                playback.state == AudioState::Paused && awaiting.empty()) {
                togglePlay();
                return;
            }
            playRow(row);
        }
    }
    void navigate(int step) {
        if (visible.empty())
            return;
        int row = selected();
        row = row < 0 ? (step < 0 ? int(visible.size()) - 1 : 0) : std::clamp(row + step, 0, int(visible.size()) - 1);
        selectRow(row);
        ensureRow(row);
        SetFocus(browser());
    }
    void togglePlay(bool keepDock = false) {
        holdPausedDock = keepDock;
        if (transport == Transport::None)
            return;
        if (!awaiting.empty()) {
            if (jobs.downloading(awaiting)) {
                autoPlayWhenReady = !autoPlayWhenReady;
                playback.state = autoPlayWhenReady ? AudioState::Loading : AudioState::Paused;
            } else
                playRow(selected(), true);
            return;
        }
        if (transport == Transport::Audio && audioStarting && !queuedPlay.empty()) {
            queuedPaused = !queuedPaused;
            playback.state = queuedPaused ? AudioState::Paused : AudioState::Loading;
            invalidateTransport();
            return;
        }
        updateAudio();
        if (playback.state == AudioState::Stopped || playback.state == AudioState::Error ||
            playback.state == AudioState::Finished) {
            if (transport != idleTransport()) {
                // A finished clip can be replayed from another tab without
                // starting the unrelated selection in the browser.
                if (playback.path.empty()) return;
                if (transport == Transport::Video)
                    player.play(videoView.surface, playback.path, effectiveVolume());
                else audio.play(playback.path);
                updateAudio();
                return;
            }
            int row = selected();
            if (row < 0 && !visible.empty()) {
                navigate(1);
                return;
            }
            playRow(row, true);
        } else if (transport == Transport::Video)
            player.togglePause();
        else
            audio.togglePause();
        updateAudio();
    }
    using Anchor = ScrollAnchor;
    Anchor refreshAnchor;
    bool viewReady = false;

    BrowserView& activeView() { return store.settings.views[static_cast<size_t>(store.settings.mode)]; }
    void rememberView() {
        if (notes.open || loading || !viewReady || folder.empty()) return;
        auto& tab = activeView();
        if (tab.folder != folder) tab = {};
        tab.folder = folder;
        tab.anchor = captureTopAnchor();
        const auto* file = entry(selected());
        tab.selected = file ? file->path : L"";
        // Keep dormant descendants of collapsed folders. They are read only
        // if their parent is reopened, never during a scan of a closed branch.
        for (const auto& f : files) {
            if (!f.directory) continue;
            if (sections.nodes[f.section].expanded) tab.expanded.insert(f.path);
            else tab.expanded.erase(f.path);
        }
    }
    Anchor captureAnchor() const {
        if (visible.empty()) return {};
        const bool tiles = thumbnails();
        const int top = ListView_GetTopIndex(list);
        int row = tiles ? grid.centerIndex() : top + ListView_GetCountPerPage(list) / 2;
        row = std::clamp(row, 0, int(visible.size()) - 1);
        return {entry(row)->path, row, tiles ? grid.itemTop(row) : row - top, tiles, tiles ? 0 : GetScrollPos(list, SB_HORZ)};
    }
    Anchor captureTopAnchor() const {
        if (visible.empty()) return {};
        const bool tiles = thumbnails();
        const int row = std::clamp(tiles ? grid.range().first : int(std::lround(scrollbars.topRow())),
                                   0, int(visible.size()) - 1);
        return {entry(row)->path, row, tiles ? grid.itemTop(row) : 0, tiles, tiles ? 0 : GetScrollPos(list, SB_HORZ)};
    }
    void restoreAnchor(const Anchor& anchor) {
        if (anchor.index < 0 || visible.empty() || thumbnails() != anchor.tiles) return;
        auto found = fileIndex.find(anchor.path);
        int row = found == fileIndex.end() ? -1 : sections.positions[found->second];
        if (row < 0) row = std::min(anchor.index, int(visible.size()) - 1);
        if (anchor.tiles)
            grid.restoreTop(row, anchor.offset);
        else
            ListView_Scroll(list, anchor.horizontal - GetScrollPos(list, SB_HORZ),
                            (row - anchor.offset - ListView_GetTopIndex(list)) * scrollbars.itemHeight());
        updatePins();
        scrollbars.refresh();
        priority(true);
    }
    void load(const std::wstring& input, bool refresh = false, bool restoreTab = false) {
        if (input.empty())
            return;
        if (notes.open && !refresh && !restoreTab) toggleNotes();
        clearFilePress();
        animations.cancel();
        std::unordered_set<std::wstring> reopen;
        const auto& tab = activeView();
        const bool restore = restoreTab && tab.folder == input;
        refreshAnchor = restore ? tab.anchor : refresh ? captureAnchor() : Anchor{};
        // Video and Image share the layout preference. If that changed since
        // leaving a tab, restore by filename rather than the old pixel offset.
        if (restore && refreshAnchor.index >= 0 && refreshAnchor.tiles != thumbnails()) {
            refreshAnchor.tiles = thumbnails();
            refreshAnchor.offset = 0;
        }
        if (restore && store.settings.showFolders) reopen = tab.expanded;
        if (refresh && store.settings.showFolders) {
            for (const auto& f : files)
                if (f.directory && sections.nodes[f.section].expanded) reopen.insert(f.path);
        }
        notice.clear();
        revealAfterScan.clear();
        jobs.cancelRetrieval();
        loading = true;
        addressAtScanStart = contents(path);
        savedSelection.clear();
        if (restore) savedSelection = tab.selected;
        else if (auto f = entry(selected()))
            savedSelection = f->path;
        // A tab scan must not reset either engine. Explicitly opening a
        // directory in the player's own browser still starts a fresh list.
        if (!restoreTab && (transport == idleTransport() || !running())) stop();
        generation = worker->request(input, store, std::move(reopen));
        InvalidateRect(window, nullptr, FALSE);
    }
    void refreshFolder() {
        if (!folder.empty())
            load(folder, true);
    }
    void updateModeButtons(bool initial = false) {
        auto update = [&](HWND button, MediaMode mode, const wchar_t* name, const wchar_t* refresh) {
            const auto label = !notes.open && store.settings.mode == mode ? refresh : name;
            SetWindowTextW(button, label);
            TOOLINFOW ti{sizeof(ti)};
            ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            ti.hwnd = window;
            ti.uId = reinterpret_cast<UINT_PTR>(button);
            ti.lpszText = const_cast<LPWSTR>(label);
            SendMessageW(tooltip, initial ? TTM_ADDTOOLW : TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
            InvalidateRect(button, nullptr, FALSE);
        };
        update(music, MediaMode::Audio, tr::audio(), tr::refreshAudio());
        update(movies, MediaMode::Video, tr::video(), tr::refreshVideo());
        update(photos, MediaMode::Image, tr::image(), tr::refreshImage());
    }
    bool leavingTab() {
        clearFilePress();
        closeImage();
        cancelScrub();
        updateAudio();
        if (running()) return true;
        stop();
        return false;
    }
    void toggleNotes() {
        rememberView();
        const bool keep = leavingTab();
        notes.open = !notes.open;
        if (!keep) transport = idleTransport();
        updateModeButtons();
        layout(*this);
        if (!notes.open && viewReady && activeView().folder == folder) restoreAnchor(activeView().anchor);
        lastAnimationTick = 0;
        animationTick();
        SetFocus(focusView());
        dirty();
    }
    void toggleWrap() {
        auto& enabled = store.settings.wordWrap;
        enabled = !enabled;
        notes.rewrap(enabled);
        dirty();
    }
    void switchMode(MediaMode mode) {
        if (notes.open && store.settings.mode == mode) {
            toggleNotes();
            return;
        }
        if (store.settings.mode == mode) {
            refreshFolder();
            SetFocus(browser());
            return;
        }
        rememberView();
        viewReady = false;
        const bool keep = leavingTab();
        notes.open = false;
        store.settings.mode = mode;
        if (!keep) {
            transport = idleTransport();
            aspect = 16. / 9;
        }
        updateModeButtons();
        durationSortDirty = false;
        current.clear();
        previous.clear();
        visible.clear();
        files.clear();
        sections = {};
        fileIndex.clear();
        jobs.clearImages();
        if ((store.settings.audio() && store.settings.sortColumn == SortColumn::Preview) ||
            (store.settings.image() && store.settings.sortColumn == SortColumn::Duration))
            store.settings.sortColumn = SortColumn::Name;
        setColumns();
        layout(*this);
        rebuild(false, true);
        auto input = store.settings.pathFor(mode);
        if (input.empty())
            input = loading ? contents(path) : folder;
        if (!input.empty()) {
            SetWindowTextW(path, input.c_str());
            load(input, false, true);
        }
        SetFocus(browser());
        dirty();
    }
    void newInstance() {
        std::wstring exe(32768, 0);
        const auto length = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
        if (!length || length >= exe.size())
            return;
        exe.resize(length);
        save();
        std::wstring command = L"\"" + exe + L"\"";
        if (smokeTest)
            command += L" --smoke-test-data \"" + store.dataFile().wstring() + L"\"";
        command += L" --new-window";
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION process{};
        if (CreateProcessW(
                exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
            launchedPid = process.dwProcessId;
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
        } else
            MessageBoxW(window, tr::newWindowError(), L"Abser", MB_ICONERROR | MB_OK);
    }
    void browse() {
        closeLocations();
        IFileOpenDialog* dialog = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
            DWORD options = 0;
            dialog->GetOptions(&options);
            dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
            dialog->SetTitle(tr::openFolder());
            IShellItem* initial = nullptr;
            if (!folder.empty() &&
                SUCCEEDED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&initial)))) {
                dialog->SetFolder(initial);
                initial->Release();
            }
            if (SUCCEEDED(dialog->Show(window))) {
                IShellItem* item = nullptr;
                if (SUCCEEDED(dialog->GetResult(&item))) {
                    PWSTR name = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
                        SetWindowTextW(path, name);
                        load(name);
                        CoTaskMemFree(name);
                    }
                    item->Release();
                }
            }
            dialog->Release();
        }
    }
    void updateBookmark(bool success = false) {
        checked = success;
        if (success)
            SetTimer(window, TIMER_CHECK, 2000, nullptr);
        else
            KillTimer(window, TIMER_CHECK);
        InvalidateRect(path, nullptr, FALSE);
    }
    void bookmarkClick() {
        if (folder.empty() || loading)
            return;
        auto& s = store.settings;
        int index = s.savedIndex(folder);
        if (index < 0)
            s.addSaved(folder);
        else
            s.saved.erase(s.saved.begin() + index);
        updateBookmark(index < 0);
        dirty();
        SetFocus(focusView());
    }
    POINT below(HWND control, bool alignLeft = false) const {
        RECT r{};
        GetWindowRect(control, &r);
        POINT p{0, 0};
        ClientToScreen(window, &p);
        return {alignLeft ? p.x : r.left, r.bottom + scale(3)};
    }
    void refreshLabels() {
        categoryLabels = store.labelsFor(folder);
        SendMessageW(tooltip, TTM_POP, 0, 0);
        SetWindowTextW(filters[0], tr::toggleAllCategories());
        for (int i = 1; i < int(kCategoryCount); ++i) {
            auto& name = categoryLabels[i];
            if (name.empty())
                name = tr::colors[i]();
            SetWindowTextW(filters[i], tr::showCategory(name).c_str());
            TOOLINFOW ti{sizeof(ti)};
            ti.uFlags = TTF_IDISHWND;
            ti.hwnd = window;
            ti.uId = reinterpret_cast<UINT_PTR>(filters[i]);
            ti.lpszText = name.data();
            SendMessageW(tooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
        }
    }
    void renameCategory(int category) {
        if (!category || folder.empty() || loading)
            return;
        const auto target = folder;
        auto point = below(filters[category]);
        RECT client{};
        GetClientRect(window, &client);
        POINT edge{client.right, 0};
        ClientToScreen(window, &edge);
        const int width = std::min<int>(scale(236), client.right);
        point.x = std::min<LONG>(point.x, edge.x - width);
        SendMessageW(tooltip, TTM_POP, 0, 0);
        popup.show(
            window,
            focusView(),
            dpi,
            font,
            smallFont,
            point,
            width,
            [this, category] {
                return Popup::Items{{Option::Title, tr::renameCategory()},
                                    {Option::Rename, categoryLabels[category], category},
                                    {Option::Hint, tr::restoreName(tr::colors[category]())}};
            },
            [this, target](const Option& item, int) {
                store.setLabel(target, item.id, item.label == tr::colors[item.id]() ? L"" : item.label);
                if (folder == target)
                    refreshLabels();
                dirty();
                return false;
            }, Popup::Style::Editor);
    }
    void closeLocations() {
        if (popup.attachedTo(path)) popup.close(false);
    }
    void showLocations() {
        if (popup.attachedTo(path)) return;
        SendMessageW(tooltip, TTM_POP, 0, 0);
        RECT client{};
        GetClientRect(window, &client);
        auto origin = below(path, true);
        origin.y += scale(4);
        popup.show(
            window,
            focusView(),
            dpi,
            font,
            smallFont,
            origin,
            client.right,
            [this] {
                Popup::Items items;
                const auto& s = store.settings;
                items.push_back({Option::Command, tr::openDirectory(), 2});
                const bool saved = s.savedIndex(folder) >= 0;
                items.push_back({Option::Command,
                                 saved ? tr::removeLocation() : tr::saveLocation(),
                                 saved ? 4 : 3,
                                 0,
                                 {},
                                 folder.empty() || loading});
                items.push_back({Option::Title, tr::saved()});
                if (s.saved.empty())
                    items.push_back({Option::Hint, tr::noSaved()});
                for (int i = 0; i < int(s.saved.size()); ++i)
                    items.push_back({Option::SavedLocation, s.saved[i], i});
                items.push_back({Option::Title, tr::recent()});
                for (auto& name : s.recent)
                    items.push_back({Option::RecentLocation, name, 0, s.savedIndex(name) >= 0});
                if (s.recent.empty())
                    items.push_back({Option::Hint, tr::noRecent()});
                return items;
            },
            [this](const Option& item, int action) {
                if (item.kind == Option::Command) {
                    if (item.id == 2) PostMessageW(window, WM_BROWSE, 0, 0);
                    else bookmarkClick();
                    return false;
                }
                auto& s = store.settings;
                if (action == Option::OpenLocation) {
                    SetWindowTextW(path, item.label.c_str());
                    load(item.label);
                    return false;
                }
                if (action == Option::SaveLocation) {
                    if (!s.addSaved(item.label)) return true;
                } else if (action == Option::MoveLocation) {
                    if (!s.moveSaved(item.label, item.value)) return true;
                } else if (action == Option::RemoveLocation) {
                    auto& paths = item.kind == Option::RecentLocation ? s.recent : s.saved;
                    paths.erase(std::remove(paths.begin(), paths.end(), item.label), paths.end());
                    updateBookmark();
                }
                dirty();
                return true;
            }, Popup::Style::Menu, path);
    }
    void toggleCategories() {
        store.settings.columns ^= 1u;
        setColumns();
        layout(*this);
        rebuild(false);
        dirty();
    }
    void setBrowsing(bool gridView) {
        clearFilePress();
        store.settings.grid = gridView;
        if (!retrievesThumbnails()) jobs.cancelRetrieval();
        setColumns();
        layout(*this);
        rebuild(true, false, true);
        popup.restoreTo(focusView());
        if (selected() >= 0) ensureRow(selected());
        dirty();
    }
    void setAnimatedThumbnails(bool enabled) {
        store.settings.animatedThumbnails = enabled;
        // Stop decoder work without discarding already displayed frames.
        // Painting still checks the file size and modification time.
        if (!enabled) animations.cancel();
        lastAnimationTick = 0;
        if (store.settings.video() && thumbnails()) {
            if (enabled) animationTick();
            InvalidateRect(grid.window, nullptr, FALSE);
        }
        dirty();
    }
    std::filesystem::path cacheDirectory() const { return store.dataFile().parent_path() / L"Thumbnails"; }
    std::wstring cacheLabel() const {
        auto label = std::wstring(tr::cacheSize()) + (tr::isJapanese() ? L"：" : L": ");
        if (clearingCache) return label + tr::clearing();
        if (!measuredCache) return label + L"…";
        if (!cacheInfo.ok) return label + L"—";
        wchar_t value[48]{};
        if (cacheInfo.bytes < 1024)
            swprintf(value, 48, L"%llu B", static_cast<unsigned long long>(cacheInfo.bytes));
        else if (cacheInfo.bytes < 1024 * 1024)
            swprintf(value, 48, L"%.1f KiB", double(cacheInfo.bytes) / 1024);
        else if (cacheInfo.bytes < (1ull << 30))
            swprintf(value, 48, L"%.1f MiB", double(cacheInfo.bytes) / (1024 * 1024));
        else
            swprintf(value, 48, L"%.2f GiB", double(cacheInfo.bytes) / (1ull << 30));
        return label + value;
    }
    void clearCache(const std::wstring& scope) {
        if (clearingCache) return;
        clearingCache = true;
        animations.clear(scope);
        if (thumbnails()) InvalidateRect(grid.window, nullptr, FALSE);
        cacheScope = scope;
        cacheGeneration = generation;
    }
    void cacheTick() {
        if (cacheTask.valid()) {
            if (cacheTask.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
            cacheInfo = cacheTask.get();
            measuredCache = true;
            if (!measuringCache) {
                clearingCache = false;
                if (!cacheScope.empty() && cacheScope == folder && cacheGeneration == generation && !loading)
                    refreshFolder();
                if (!cacheInfo.ok) {
                    popup.close(false);
                    MessageBoxW(window, tr::cacheError(), L"Abser", MB_OK | MB_ICONWARNING);
                }
            }
            nextCacheCheck = GetTickCount64() + 3000;
            popup.refreshCache();
        }
        if (clearingCache) {
            // Let the active file finish its online-only cleanup first.
            if (jobs.retrieving() || animations.extracting()) return;
            measuringCache = false;
            cacheTask = std::async(std::launch::async, thumb::clearCache, cacheDirectory(),
                                   std::filesystem::path(cacheScope));
        } else if (popup.hasCacheRow() && GetTickCount64() >= nextCacheCheck) {
            measuringCache = true;
            cacheTask = std::async(std::launch::async, thumb::cacheSize, cacheDirectory());
        }
    }
    void clearFolderCache() {
        // An empty scope means all folders, so never forward an empty path.
        if (!loading && !folder.empty() && !closing) clearCache(folder);
    }
    void showRefreshMenu(HWND source) {
        if (loading || folder.empty() || clearingCache) return;
        const auto target = folder;
        SendMessageW(tooltip, TTM_POP, 0, 0);
        popup.show(window, browser(), dpi, font, smallFont, below(source, true), scale(216),
                   [] { return Popup::Items{{Option::Command, tr::clearRefresh()}}; },
                   [this, target](const Option&, int) {
                       if (target == folder) clearFolderCache();
                       return false;
                   });
    }
    void showSettings() {
        nextCacheCheck = 0;
        const int width = scale(320);
        POINT pos = below(gear);
        pos.x += scale(24) - width;
        popup.show(
            window,
            focusView(),
            dpi,
            font,
            smallFont,
            pos,
            width,
            [this] {
                const auto& s = store.settings;
                return Popup::Items{
                    {Option::Title, tr::general()},
                    {Option::Choice, tr::language(), 20, s.japanese, {tr::englishName, tr::japaneseName}},
                    {Option::Toggle, tr::pauseOnBlur(), 1, s.pauseOnBlur},
                    {Option::Toggle, tr::separatePaths(), 13, s.separatePaths},
                    {Option::Toggle, tr::subfolders(), 11, s.showFolders},
                    {Option::Toggle, tr::categories(), 2, s.categories()},
                    {Option::Title, tr::browsing()},
                    {Option::Choice, L"", 4, s.grid, {tr::details(), tr::thumbnails()}},
                    {Option::Choice, L"", 9, s.perRow == 0 ? 0 : s.perRow - 1, {tr::automatic(), tr::twoAcross(), tr::threeAcross()}},
                    {Option::Dropdown, tr::maxPreview(), 5, static_cast<int>(s.previewLimit), {tr::longestSide(), tr::height(), tr::width()}},
                    {Option::Height, L"", 10, s.previewMaxSize},
                    {Option::Toggle, tr::alwaysOnTop(), 22, s.previewAlwaysOnTop},
                    {Option::Title, tr::thumbnailView()},
                    {Option::Pair, L"", 8, int(s.truncate) | (int(s.showDate) << 1), {tr::truncate(), tr::dateModified()}},
                    {Option::Pair, L"", 15, int(s.animatedThumbnails) | (int(s.showResolution) << 1),
                     {tr::animate(), tr::resolution()}},
                    {Option::Delay, tr::pauseAfter(), 16, s.thumbnailDelay, {}, false, 1, s.pauseThumbnails},
                    {Option::Title, tr::playback()},
                    {Option::Choice, tr::playerLocation(), 17, s.videoAtBottom, {tr::automatic(), tr::bottom()}, false, 2},
                    {Option::Choice, tr::videoClick(), 18, !s.clickToPause, {tr::togglePause(), tr::toggleSize()}, false, 2},
                    {Option::Toggle, tr::loop(), 19, s.loopMedia},
                    {Option::Title, tr::cloudFiles()},
                    {Option::Hint, tr::cloudHelp()},
                    {Option::Toggle, tr::syncAll(), 3, s.autoSyncFolder},
                    {Option::Toggle, tr::retrieve(), 14, s.retrieveThumbnails},
                    {Option::Hint, tr::temporaryFiles()},
                    {Option::Title, tr::cacheHeading()},
                    {Option::Cache, cacheLabel(), 21, 0, {}, clearingCache || !measuredCache ||
                        (cacheInfo.ok && cacheInfo.bytes == 0)},
                    {Option::Title, tr::shortcuts()},
                    {Option::Hint, tr::keyGuide()}
                };
            },
            [this](const Option& item, int value) {
                auto& s = store.settings;
                switch (item.id) {
                case 22:
                    s.previewAlwaysOnTop = value != 0;
                    // Keep the settings popup accessible until it closes.
                    dirty();
                    return true;
                case 21:
                    clearCache({});
                    return true;
                case 20:
                    changeLanguage(*this, value != 0);
                    return true;
                case 1:
                    s.pauseOnBlur = value != 0;
                    break;
                case 2:
                    toggleCategories();
                    return true;
                case 3:
                    s.autoSyncFolder = value != 0;
                    break;
                case 4:
                    setBrowsing(value != 0);
                    return true;
                case 5:
                    s.previewLimit = static_cast<PreviewLimit>(value);
                    positionVideo(true);
                    positionImage(true);
                    dirty();
                    return true;
                case 8:
                    s.truncate = (value & 1) != 0;
                    s.showDate = (value & 2) != 0;
                    break;
                case 9:
                    s.perRow = value == 0 ? 0 : value + 1;
                    break;
                case 11:
                    s.showFolders = value != 0;
                    setColumns();
                    dirty();
                    if (!folder.empty())
                        load(folder);
                    return true;
                case 15:
                    if (s.animatedThumbnails != ((value & 1) != 0)) {
                        setAnimatedThumbnails((value & 1) != 0);
                        return true;
                    }
                    s.showResolution = (value & 2) != 0;
                    break;
                case 16:
                    if (value < 0) s.pauseThumbnails = !s.pauseThumbnails;
                    else s.thumbnailDelay = value;
                    lastAnimationTick = 0;
                    animationTick();
                    dirty();
                    return true;
                case 17:
                    s.videoAtBottom = value != 0;
                    if (transport == Transport::Video) positionVideo(true);
                    dirty();
                    return true;
                case 18:
                    s.clickToPause = value == 0;
                    dirty();
                    return true;
                case 19:
                    setLoop(value != 0);
                    dirty();
                    return true;
                case 14:
                    s.retrieveThumbnails = value != 0;
                    jobs.clearImages();
                    rebuild(true, false, true);
                    dirty();
                    return true;
                case 13:
                    s.separatePaths = value != 0;
                    if (!folder.empty())
                        s.remember(folder);
                    dirty();
                    return true;
                case 10:
                    s.previewMaxSize = value;
                    if (transport == Transport::Video) positionVideo(true);
                    if (s.image()) positionImage(true);
                    dirty();
                    return true;
                }
                setColumns();
                layout(*this);
                dirty();
                return true;
            },
            Popup::Style::Settings);
    }
    void columnMenu(POINT point) {
        popup.show(
            window,
            focusView(),
            dpi,
            font,
            smallFont,
            point,
            scale(168),
            [this] {
                Popup::Items items;
                for (int i : {0, 4, 1, 5, 2, 3}) {
                    if (i == 2 && store.settings.image())
                        continue;
                    if (i == 4 && (store.settings.audio() || thumbnails()))
                        continue;
                    items.push_back(
                        {Option::Toggle, tr::columns[i](), i, store.settings.shows(static_cast<SortColumn>(i)), {}, i == 1});
                }
                return items;
            },
            [this](const Option& item, int) {
                if (item.id == 1)
                    return true;
                if (item.id == 0) {
                    toggleCategories();
                    return true;
                }
                store.settings.columns ^= 1u << item.id;
                setColumns();
                layout(*this);
                if (item.id == int(SortColumn::Preview)) {
                    if (!retrievesThumbnails()) jobs.cancelRetrieval();
                    rebuild(true, false, true);
                }
                dirty();
                return true;
            });
    }
    HWND renameEdit{};
    std::wstring renamePath;
    bool editingName() const { return renameEdit && IsWindowVisible(renameEdit); }
    void startRename() {
        auto it = fileIndex.find(renamePath);
        if (it == fileIndex.end() || loading) return;
        const int row = sections.positions[it->second];
        if (row < 0 || files[it->second].directory) return;
        ensureRow(row);
        RECT r{};
        if (thumbnails()) {
            auto tile = grid.tile(row);
            r = tile.label;
        } else {
            auto name = std::find(columns.begin(), columns.end(), SortColumn::Name);
            if (name == columns.end()) return;
            const int sub = int(name - columns.begin());
            RECT client{}, heading{};
            GetClientRect(list, &client);
            auto header = ListView_GetHeader(list);
            Header_GetItemRect(header, sub, &heading);
            MapWindowPoints(header, list, reinterpret_cast<POINT*>(&heading), 2);
            if (heading.left < 0 || heading.right > client.right)
                ListView_Scroll(list, heading.left, 0);
            ListView_GetSubItemRect(list, row, sub, LVIR_BOUNDS, &r);
            r.right = r.left + ListView_GetColumnWidth(list, sub);
        }
        MapWindowPoints(browser(), window, reinterpret_cast<POINT*>(&r), 2);
        const int h = scale(20);
        const int w = std::min<int>(view.right - scale(12), std::max<int>(scale(106), r.right - r.left));
        int x = std::clamp<int>(r.left, 0, view.right - w - scale(8));
        int y = std::clamp<int>(r.top, view.top, std::max<int>(view.top, view.bottom - h));
        if (!renameEdit) {
            renameEdit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
                                         0, 0, 0, 0, window, reinterpret_cast<HMENU>(ID_RENAME), nullptr, nullptr);
            SendMessageW(renameEdit, EM_SETLIMITTEXT, 255, 0);
        }
        const auto& filename = files[it->second].name;
        SendMessageW(renameEdit, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        SendMessageW(renameEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(scale(4), scale(4)));
        SetWindowTextW(renameEdit, filename.c_str());
        SetWindowPos(renameEdit, HWND_TOP, x, y, w, h, SWP_SHOWWINDOW);
        SetFocus(renameEdit);
        const auto dot = filename.find_last_of(L'.');
        SendMessageW(renameEdit, EM_SETSEL, 0, dot == 0 || dot == filename.npos ? filename.size() : dot);
    }
    void finishRename(bool save, bool focus) {
        if (!editingName() || renamePath.empty()) return;
        const auto source = renamePath;
        auto it = fileIndex.find(source);
        const auto name = contents(renameEdit);
        const wchar_t* error = nullptr;
        std::wstring dest;
        if (save && it != fileIndex.end() && name != files[it->second].name) {
            const bool invalid = name.empty() || name.back() == L'.' || name.back() == L' ' ||
                name.find_first_of(L"\\/:*?\"<>|") != name.npos ||
                std::any_of(name.begin(), name.end(), [](wchar_t c) { return c < 32; });
            if (invalid) {
                error = tr::invalidName();
            } else {
                dest = (std::filesystem::path(source).parent_path() / name).wstring();
                if (playback.path == source || queuedPlay == source) stop();
                // Never replace an existing file on a name collision.
                if (!MoveFileExW(source.c_str(), dest.c_str(), 0)) {
                    const auto code = GetLastError();
                    error = code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS
                                ? tr::duplicateName()
                                : tr::renameHelp();
                }
            }
        }
        if (error && focus) {
            EDITBALLOONTIP tip{sizeof(tip), tr::renameError(), error, TTI_ERROR};
            SendMessageW(renameEdit, EM_SHOWBALLOONTIP, 0, reinterpret_cast<LPARAM>(&tip));
            return;
        }
        renamePath.clear();
        ShowWindow(renameEdit, SW_HIDE);
        if (focus) SetFocus(browser());
        if (error || dest.empty()) return;
        auto& f = files[it->second];
        store.setCategory(source, 0);
        store.setCategory(dest, f.category);
        f.name = name;
        f.searchName = foldName(name);
        f.path = dest;
        if (current == source) current = dest;
        if (previous == source) previous = dest;
        if (revealed == source) revealed = dest;
        dirty();
        if (!(store.settings.audio() ? isAudioFile(name) :
              store.settings.video() ? isVideoFile(name) : isImageFile(name))) {
            refreshFolder();
            return;
        }
        rebuild(true, false, true);
        const auto newRow = sections.positions[fileIndex.at(dest)];
        if (newRow >= 0) ensureRow(newRow);
    }
    void setCategory(const std::wstring& value, int color) {
        store.setCategory(value, color);
        if (color > 0) store.settings.lastColor = color;
        auto it = fileIndex.find(value);
        if (it != fileIndex.end())
            files[it->second].category = color;
        rebuild(store.settings.sortColumn == SortColumn::Category);
        dirty();
    }
    void copyItem(const std::wstring& value, Option::Kind kind = Option::CopyMedia) {
        const bool ok = kind == Option::CopyFilename ? copyText(window, std::filesystem::path(value).filename().wstring())
                      : kind == Option::CopyPath ? copyText(window, value)
                      : copyMedia(window, value);
        if (!ok) MessageBoxW(window, tr::copyError(), L"Abser", MB_ICONWARNING | MB_OK);
    }
    bool pausedVideo(const std::wstring& value) const {
        return transport == Transport::Video && frame && playback.state == AudioState::Paused &&
               playback.path == value && awaiting.empty();
    }
    void frameAction(const std::wstring& value, bool save) {
        popup.close();
        Microsoft::WRL::ComPtr<IWICBitmap> image;
        if (!pausedVideo(value) || player.pausedFrame(&image) != S_OK || !image) {
            MessageBoxW(window, tr::frameError(), L"Abser", MB_ICONWARNING | MB_OK);
            return;
        }
        if (save) {
            if (!saveFrameAs(window, value, playback.positionSeconds, image.Get()))
                MessageBoxW(window, tr::saveFrameError(), L"Abser", MB_ICONWARNING | MB_OK);
        } else if (!copyFrame(window, image.Get()))
            MessageBoxW(window, tr::copyError(), L"Abser", MB_ICONWARNING | MB_OK);
    }
    void videoMenu(POINT point) {
        updateAudio();
        if (transport != Transport::Video || !frame) return;
        // A tab switch, a filter or sorting may change the selected row. Resolve
        // the player by path and never apply file commands to an unrelated row.
        const auto file = fileIndex.find(playback.path);
        if (file != fileIndex.end() && sections.positions[file->second] >= 0)
            assignCategory(sections.positions[file->second], point, true, true);
    }
    void assignCategory(int row, POINT point, bool menu = true, bool picture = false) {
        const auto* e = entry(row);
        if (!e || e->directory || (!menu && !store.settings.categories()))
            return;
        const std::wstring value = e->path;
        if (!menu && (e->category > 0 || store.settings.lastColor > 0)) {
            setCategory(value, e->category ? 0 : store.settings.lastColor);
            return;
        }
        const int active = e->category;
        const bool withFrame = picture && row == selected() && pausedVideo(value);
        popup.show(
            window,
            focusView(),
            dpi,
            font,
            smallFont,
            point,
            scale(214),
            [this, active, menu, withFrame] {
                Popup::Items items;
                auto separate = [&] {
                    items.push_back({Option::Separator, L"", 0, 0, {}, true});
                };
                if (withFrame) {
                    items.push_back({Option::CopyFrame, tr::copyFrame()});
                    items.push_back({Option::SaveFrame, tr::saveFrame()});
                    separate();
                }
                if (store.settings.categories()) {
                    for (int i = 1; i < int(kCategoryCount); ++i)
                        items.push_back({Option::Color, categoryLabels[i], i, active == i});
                    if (menu || active) separate();
                    if (active) items.push_back({Option::RemoveCategory, tr::removeCategory()});
                }
                if (menu) {
                    items.push_back({Option::RenameFile, tr::rename()});
                    items.push_back({Option::CopyMedia, tr::copyMedia()});
                    items.push_back({Option::CopyFilename, tr::copyFilename()});
                    items.push_back({Option::CopyPath, tr::copyPath()});
                }
                return items;
            },
            [this, value](const Option& item, int) {
                if (item.kind == Option::CopyFrame || item.kind == Option::SaveFrame) {
                    frameAction(value, item.kind == Option::SaveFrame);
                } else if (item.kind == Option::RenameFile) {
                    renamePath = value;
                    PostMessageW(window, WM_RENAME_FILE, 0, 0);
                } else if (item.kind == Option::CopyMedia || item.kind == Option::CopyFilename ||
                           item.kind == Option::CopyPath) {
                    copyItem(value, item.kind);
                } else setCategory(value, item.id);
                return false;
            });
    }
    void categoryForSelection() {
        int row = selected();
        if (row < 0)
            return;
        RECT r{};
        if (thumbnails())
            r = grid.tile(row).category;
        else
            ListView_GetSubItemRect(list, row, 0, LVIR_BOUNDS, &r);
        POINT p{r.left, r.bottom};
        ClientToScreen(browser(), &p);
        assignCategory(row, p);
    }
    void closeImage() {
        enlargedImage.clear();
        displayedImage = nullptr;
        if (imagePopup && IsWindowVisible(imagePopup)) ShowWindow(imagePopup, SW_HIDE);
    }
    void positionImage(bool = false) {
        if (enlargedImage.empty()) return;
        const int row = selected();
        auto f = entry(row);
        if (!store.settings.image() || IsIconic(window) || !f || f->path != enlargedImage) {
            closeImage();
            return;
        }
        RECT anchor{};
        if (thumbnails()) {
            auto range = grid.range();
            if (row < range.first || row >= range.second) { closeImage(); return; }
            anchor = grid.tile(row).image;
        } else {
            if (!ListView_GetItemRect(list, row, &anchor, LVIR_BOUNDS)) { closeImage(); return; }
            // Follow the displayed rows until the native list catches up.
            const int shift = int(std::lround((ListView_GetTopIndex(list) - scrollbars.topRow()) *
                                               scrollbars.itemHeight()));
            OffsetRect(&anchor, 0, shift);
            if (anchor.bottom <= scrollbars.bodyOffset() + pinnedHeight) { closeImage(); return; }
        }
        MapWindowPoints(browser(), window, reinterpret_cast<POINT*>(&anchor), 2);
        RECT clip{};
        if (!IntersectRect(&clip, &view, &anchor)) { closeImage(); return; }
        BITMAP info{};
        HBITMAP image = jobs.image(enlargedImage);
        if (!image || !GetObjectW(image, sizeof(info), &info) || info.bmHeight <= 0) {
            ShowWindow(imagePopup, SW_HIDE);
            return;
        }
        MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&anchor), 2);
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
        const RECT work = monitor.rcWork;
        const int height = previewHeightLimit(scale(store.settings.previewMaxSize), double(info.bmWidth) / info.bmHeight, store.settings.previewLimit);
        RECT r = mediaPopupBounds(anchor, work, double(info.bmWidth) / info.bmHeight, height,
                                  work.right - anchor.right >= anchor.left - work.left, false);
        RECT old{};
        GetWindowRect(imagePopup, &old);
        const bool changed = displayedImage != image;
        displayedImage = image;
        if (!IsWindowVisible(imagePopup) || !EqualRect(&old, &r)) {
            SetWindowPos(imagePopup, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
            InvalidateRect(imagePopup, nullptr, FALSE);
        } else if (changed) InvalidateRect(imagePopup, nullptr, FALSE);
    }
    void clickRow(int row, Grid::Hit hit, POINT screen) {
        auto file = entry(row);
        if (!file)
            return;
        if (file->directory) {
            if (hit != Grid::Hit::Menu)
                toggleFolder(row);
            return;
        }
        if (hit == Grid::Hit::Cloud && (!thumbnails() || file->availability != Availability::Local)) {
            if (onlineOnly(row)) {
                jobs.download(file->path);
                InvalidateRect(browser(), nullptr, FALSE);
            }
            return;
        }
        if (hit == Grid::Hit::Category || hit == Grid::Hit::Menu) {
            bool picture = false;
            if (hit == Grid::Hit::Menu && thumbnails() && store.settings.video()) {
                POINT point = screen;
                ScreenToClient(grid.window, &point);
                const auto tile = grid.tile(row);
                picture = PtInRect(&tile.image, point) != FALSE;
                if (picture) updateAudio();
            }
            assignCategory(row, screen, hit == Grid::Hit::Menu, picture);
            return;
        }
        const auto selectedPath = file->path;
        startFilePress(browser(), screen, selectedPath, false);
        selectRow(row, true);
    }
    void startFilePress(HWND owner, POINT screen, const std::wstring& value, bool fromPreview) {
        clearFilePress();
        animations.cancel();
        filePress.owner = owner;
        filePress.path = value;
        filePress.start = screen;
        filePress.fromPreview = fromPreview;
        HWND fileArea = focusView();
        GetClientRect(fileArea, &filePress.area);
        if (!notes.open && !thumbnails()) filePress.area.top += scrollbars.bodyOffset();
        MapWindowPoints(fileArea, nullptr, reinterpret_cast<POINT*>(&filePress.area), 2);
        if (fromPreview) GetWindowRect(owner, &filePress.previewArea);
        SetFocus(fileArea);
        SetCapture(owner);
    }
    void clearFilePress() {
        HWND owner = filePress.owner;
        filePress = {};
        if (owner && GetCapture() == owner) ReleaseCapture();
        if (!externalDrag && smokeTest) RemovePropW(window, L"Abser.Smoke.DragActive");
    }
    bool fileMouse(HWND owner, UINT msg, WPARAM w, LPARAM l) {
        if (filePress.owner != owner) return false;
        if (msg == WM_CAPTURECHANGED || msg == WM_CANCELMODE) {
            clearFilePress();
            return false;
        }
        if (msg != WM_MOUSEMOVE && msg != WM_LBUTTONUP) return false;
        POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ClientToScreen(owner, &pt);
        const bool outside = !PtInRect(&filePress.area, pt) && !PtInRect(&filePress.previewArea, pt);
        if (msg == WM_MOUSEMOVE && (w & MK_LBUTTON)) {
            if (!filePress.dragging &&
                (outside || std::abs(pt.x - filePress.start.x) >= std::max(1, GetSystemMetrics(SM_CXDRAG)) ||
                 std::abs(pt.y - filePress.start.y) >= std::max(1, GetSystemMetrics(SM_CYDRAG)))) {
                updateAudio();
                filePress.dragging = true;
                filePress.resume = playback.path == filePress.path &&
                    (playback.state == AudioState::Playing || playback.state == AudioState::Loading);
                // Keep the dock occupied during a drag pause so the grid does
                // not suddenly grow or scroll under the pointer.
                holdPausedDock = docked && frame;
                pause();
                ++dragSerial;
                if (smokeTest) {
                    SetPropW(window, L"Abser.Smoke.DragSerial", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(dragSerial)));
                    SetPropW(window, L"Abser.Smoke.DragActive", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(1)));
                }
            }
            if (filePress.dragging && outside) {
                const auto value = filePress.path;
                externalDrag = true;
                clearFilePress();
                beginDrag(value);
            }
            return true;
        }
        if (msg == WM_LBUTTONUP) {
            const auto completed = filePress;
            clearFilePress();
            if (completed.dragging) {
                updateAudio();
                if (!outside && completed.resume && playback.path == completed.path &&
                    playback.state == AudioState::Paused)
                    togglePlay();
            } else if (!outside && completed.fromPreview) {
                if (playback.path == completed.path && frame) {
                    if (store.settings.clickToPause)
                        togglePlay(docked && playback.state != AudioState::Paused);
                    else
                        videoView.toggle();
                }
            } else if (!outside && store.settings.image() && current == completed.path) {
                if (enlargedImage == completed.path) closeImage();
                else {
                    enlargedImage = completed.path;
                    priority(true);
                    positionImage();
                }
            }
            return true;
        }
        return true;
    }
    void removeMovedFile(const std::wstring& value) {
        const auto found = fileIndex.find(value);
        if (found == fileIndex.end() || files[found->second].directory) return;
        auto anchor = captureTopAnchor();
        if (anchor.path == value && visible.size() > 1) {
            int row = anchor.index + (anchor.index + 1 < int(visible.size()) ? 1 : -1);
            anchor.path = entry(row)->path;
            // Keep the neighboring file at its previous screen location.
            anchor.offset += thumbnails() ? grid.itemTop(row) - grid.itemTop(anchor.index) : row - anchor.index;
            anchor.index = row;
        }
        const auto selectedFile = entry(selected());
        const auto selectedPath = selectedFile ? selectedFile->path : std::wstring{};
        suppressSelection = true;
        ListView_SetItemState(list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        suppressSelection = false;
        // A successful MOVE can remain delete-pending on Windows while
        // the paused decoder has a handle open. The old path is no longer
        // playable. Release it and restore the saved viewport after layout.
        if (playback.path == value || enlargedImage == value) stop();
        if (current == value) current.clear();
        if (previous == value) previous.clear();
        jobs.retryImage(value);
        files.erase(files.begin() + static_cast<std::ptrdiff_t>(found->second));
        // Rebuild using the existing folder section IDs and expansion flags;
        // never rescan the root or close its subfolders after an OLE move.
        rebuild(true, false, true);
        if (selectedPath != value) {
            const auto it = fileIndex.find(selectedPath);
            if (it != fileIndex.end() && sections.positions[it->second] >= 0) {
                suppressSelection = true;
                ListView_SetItemState(list, sections.positions[it->second], LVIS_SELECTED | LVIS_FOCUSED,
                                      LVIS_SELECTED | LVIS_FOCUSED);
                suppressSelection = false;
            }
        }
        restoreAnchor(anchor);
    }
    void beginDrag(const std::wstring& value) {
        DragAcceptFiles(window, FALSE);
        auto result = dragFile(window, value);
        // The Shell ran a nested message loop. Leave the source controls
        // intact until the original mouse event has finished dispatching.
        if (closing) {
            PostQuitMessage(0);
            return;
        }
        MSG drop{};
        while (PeekMessageW(&drop, window, WM_DROPFILES, WM_DROPFILES, PM_REMOVE)) {
            // A filtered PeekMessage can still remove WM_QUIT.
            if (drop.message == WM_QUIT) {
                PostQuitMessage(static_cast<int>(drop.wParam));
                return;
            }
            DragFinish(reinterpret_cast<HDROP>(drop.wParam));
        }
        DragAcceptFiles(window, TRUE);
        externalDrag = false;
        if (closeAfterDrag) {
            closeAfterDrag = false;
            PostMessageW(window, WM_CLOSE, 0, 0);
            return;
        }
        if (smokeTest) {
            SetPropW(window, L"Abser.Smoke.DragResult",
                     reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(static_cast<uint32_t>(result.result))));
            RemovePropW(window, L"Abser.Smoke.DragActive");
        }
        if (FAILED(result.result)) {
            notice = tr::dragError();
            invalidateTransport();
        }
        if (result.sourceRemoved) removeMovedFile(value);
    }
    void updateAudio() {
        if (transport == Transport::None)
            return;
        const auto before = playback;
        bool changed = false;
        if (!awaiting.empty())
            return;
        if (transport == Transport::Video) {
            playback = player.snapshot();
            const bool showFrame = player.frameReady() && playback.state != AudioState::Finished;
            if (showFrame != frame || before.state != playback.state || std::abs(player.aspect() - aspect) > .0001) {
                const bool resizeDock = std::abs(player.aspect() - aspect) > .0001;
                aspect = player.aspect();
                frame = showFrame;
                positionVideo(resizeDock);
                if (thumbnails())
                    InvalidateRect(grid.window, nullptr, FALSE);
                changed = true;
            }
            if (frame)
                videoView.tick(playback);
            if (playback.durationSeconds > 0 && playback.durationSeconds != before.durationSeconds) {
                auto it = fileIndex.find(playback.path);
                if (it != fileIndex.end()) {
                    const auto& file = files[it->second];
                    if (file.availability == Availability::Synced && file.duration < 0)
                        worker->probe(file.path, playback.durationSeconds);
                    setDuration(it->second, playback.durationSeconds);
                }
            }
        } else {
            if (!audioStarting || queuedPlay.empty())
                playback = audio.snapshot();
            if (playback.state == AudioState::Stopped)
                playback = {};
            auto next = audio.waveformSnapshot();
            changed = next.path != waveform.path || next.loading != waveform.loading || next.peaks != waveform.peaks;
            waveform = std::move(next);
            if (waveform.path == playback.path && waveform.durationSeconds > 0 && playback.durationSeconds < 0)
                playback.durationSeconds = waveform.durationSeconds;
        }
        if (changed || before.state != playback.state || before.path != playback.path ||
            before.error != playback.error || before.durationSeconds != playback.durationSeconds ||
            std::abs(before.positionSeconds - playback.positionSeconds) > 0.0005)
            invalidateTransport();
        if (before.state != playback.state)
            InvalidateRect(play, nullptr, FALSE);
        if (smokeTest)
            SetPropW(
                window, L"Abser.Smoke.AudioState", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(playback.state) + 1));
    }
    // Keep a single Media Engine surface throughout a preview. Only its
    // clipping parent moves when a tile scrolls into or out of the viewport.
    void browserBounds(bool bottomPlayer) {
        RECT client{};
        GetClientRect(window, &client);
        const auto& s = store.settings;
        const int width = client.right, height = client.bottom, padding = scale(10);
        const int contentTop = notes.open ? scale(68) : listTop() + (thumbnails() ? scale(21) : 0);
        if (transport == Transport::None) {
            docked = false;
            preview = {0, height, width, height};
            view = {0, contentTop, width, height};
            return;
        }
        const int bottom = height - scale(98);
        docked = bottomPlayer && transport == Transport::Video && frame;
        int ph = transport == Transport::Video ? 0 : scale(46);
        if (docked) {
            const double ratio = aspect;
            const int available = std::max(1, height - contentTop - scale(166));
            ph = std::clamp(
                int(std::lround((width - 2 * padding) / ratio)), 1, std::min(previewHeightLimit(scale(s.previewMaxSize), ratio, s.previewLimit), available));
        }
        preview = {padding, bottom - ph, width - padding, bottom};
        view = {0, contentTop, width, std::max<LONG>(contentTop + scale(38), preview.top - scale(8))};
    }
    RECT fitted(RECT box) const {
        const int w = box.right - box.left, h = box.bottom - box.top;
        const int limit = std::min(h, previewHeightLimit(scale(store.settings.previewMaxSize), aspect, store.settings.previewLimit));
        const int vw = std::max(1, std::min(w, int(std::lround(limit * aspect))));
        const int vh = std::max(1, std::min(limit, int(std::lround(w / aspect))));
        const int x = box.left + (w - vw) / 2, y = box.top + (h - vh) / 2;
        return {x, y, x + vw, y + vh};
    }
    bool inlineBounds(RECT& tile, RECT& clip) const {
        if (notes.open || !store.settings.video() || store.settings.videoAtBottom || !thumbnails() || !frame)
            return false;
        // Filtering can clear the list selection while playback continues.
        // Resolve the actual playing file in the filtered, sorted index.
        const auto file = fileIndex.find(playback.path);
        if (file == fileIndex.end())
            return false;
        const int row = sections.positions[file->second];
        if (row < 0)
            return false;
        auto [first, last] = grid.range();
        if (row < first || row >= last)
            return false;
        tile = grid.tile(row).image;
        OffsetRect(&tile, view.left, view.top);
        const RECT picture = fitted(tile);
        RECT visiblePicture{};
        RECT available = view;
        available.top += pinnedHeight;
        return IntersectRect(&visiblePicture, &picture, &available) && IntersectRect(&clip, &tile, &available);
    }
    void positionVideo(bool heightChanged = false) {
        if (transport != Transport::Video || !frame) {
            videoView.hide();
            if (!docked)
                return;
        }
        RECT box{}, clip{};
        bool inGrid = inlineBounds(box, clip);
        const bool needDock = transport == Transport::Video && frame && !inGrid &&
            (notes.open || !store.settings.video() || store.settings.videoAtBottom || playback.state != AudioState::Paused || holdPausedDock);
        if (docked != needDock || (needDock && heightChanged)) {
            browserBounds(needDock);
            if (notes.open) notes.layout(view, dpi);
            else if (thumbnails()) {
                grid.setViewportHeight(view.bottom - view.top);
                updatePins();
                // Growing the grid can clamp the scroll offset near the end.
                if (!needDock)
                    inGrid = inlineBounds(box, clip);
            } else
                scrollbars.layout(view, dpi);
            InvalidateRect(window, nullptr, FALSE);
            InvalidateRect(browser(), nullptr, FALSE);
            priority(true);
        }
        if (!frame || transport != Transport::Video || (!inGrid && !needDock)) {
            videoView.hide();
            return;
        }
        if (!inGrid)
            box = clip = preview;
        if (heightChanged && inGrid)
            InvalidateRect(grid.window, nullptr, FALSE);
        if (IsRectEmpty(&clip))
            return;
        const RECT picture = fitted(box);
        const auto file = fileIndex.find(playback.path);
        const bool synced = file != fileIndex.end() && files[file->second].availability == Availability::Synced;
        videoView.place(box, clip, picture, docked, synced, previewHeightLimit(scale(store.settings.previewMaxSize), aspect, store.settings.previewLimit), dpi);
    }
    ULONGLONG lastSpin = 0, lastInspect = 0;
    void setDuration(size_t index, double seconds) {
        if (seconds < 0 || !std::isfinite(seconds) || files[index].duration == seconds) return;
        files[index].duration = seconds;
        if (store.settings.sortColumn == SortColumn::Duration) durationSortDirty = true;
        if (thumbnails() && !store.settings.truncate) captionLayoutDirty = true;
        else InvalidateRect(browser(), nullptr, FALSE);
    }
    RECT resolutionHover{};
    std::wstring resolutionText;
    RECT resolutionRect(int row) const {
        auto f = entry(row);
        if (!f || f->directory || !f->pixels || !store.settings.showResolution) return {};
        HDC dc = GetDC(grid.window);
        const auto cap = thumbnailCaption(dc, *f, store.settings, grid.tile(row).label, dpi, font, smallFont);
        ReleaseDC(grid.window, dc);
        return cap.resolutionBox;
    }
    void hideResolution() {
        if (resolutionText.empty()) return;
        TOOLINFOW tool{sizeof(tool)};
        tool.hwnd = grid.window;
        tool.uId = 1;
        SendMessageW(tooltip, TTM_TRACKACTIVATE, FALSE, reinterpret_cast<LPARAM>(&tool));
        SendMessageW(tooltip, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        resolutionText.clear();
    }
    void showResolution(POINT pt) {
        if (!store.settings.showResolution || !thumbnails() || grid.scrolling() || GetCapture() ||
            !resolutionText.empty() || !appActive) return;
        const auto [first, end] = grid.range();
        for (int i = first; i < end; ++i) {
            const auto tile = grid.tile(i);
            if (!PtInRect(&tile.label, pt)) continue;
            resolutionHover = resolutionRect(i);
            if (!PtInRect(&resolutionHover, pt)) return;
            resolutionText = entry(i)->pixels.exact();
            TOOLINFOW tool{sizeof(tool)};
            tool.hwnd = grid.window;
            tool.uId = 1;
            tool.uFlags = TTF_TRACK | TTF_ABSOLUTE | TTF_TRANSPARENT;
            tool.lpszText = resolutionText.data();
            SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
            pt.y = resolutionHover.bottom + scale(4);
            ClientToScreen(grid.window, &pt);
            SendMessageW(tooltip, TTM_TRACKPOSITION, 0, MAKELPARAM(pt.x, pt.y));
            SendMessageW(tooltip, TTM_TRACKACTIVATE, TRUE, reinterpret_cast<LPARAM>(&tool));
            return;
        }
    }
    void animationTick() {
        const auto now = GetTickCount64();
        const bool changed = animations.setScrolling(grid.scrolling());
        if (!changed && now - lastAnimationTick < 100 && !animations.hasResults()) return;
        lastAnimationTick = now;
        const auto& s = store.settings;
        const bool expired = !appActive && s.pauseThumbnails &&
            now - inactiveSince >= ULONGLONG(s.thumbnailDelay) * 1000;
        bool hidden = IsIconic(window);
        const bool animate = !notes.open && !expired && s.animatedThumbnails && s.video() && thumbnails() && !loading && !closing;
        const bool checkLoop = transport == Transport::Video && s.loopMedia && appActive && frame;
        if (!hidden && (animate || checkLoop)) {
            DWORD cloaked = 0;
            hidden = SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked;
        }
        // A virtual desktop switch can hide a window before focus moves.
        if (checkLoop) player.setActive(!hidden);
        const bool pause = !animate || hidden;
        animations.setPaused(pause, now);
        if (pause || clearingCache) return;
        std::vector<AnimationRequest> wanted;
        const auto [first, last] = grid.range();
        for (int i = first; i < last && wanted.size() < 24; ++i) {
            const auto* file = entry(i);
            if (!file || file->directory || file->availability == Availability::OnlineOnly ||
                jobs.retrieving(file->path) || (frame && playback.path == file->path)) continue;
            wanted.push_back({file->path, file->sizeBytes, file->modified});
        }
        const bool idle = !filePress.owner && !externalDrag && !scrubbing &&
            playback.state != AudioState::Playing && playback.state != AudioState::Loading;
        const bool startNew = !popup.hasCacheRow() && jobs.foregroundIdle();
        for (const auto& path : animations.update(wanted, idle, now, startNew)) {
            const auto found = fileIndex.find(path);
            if (found == fileIndex.end()) continue;
            const int row = sections.positions[found->second];
            if (row >= first && row < last) {
                const RECT image = grid.tile(row).image;
                InvalidateRect(grid.window, &image, FALSE);
            }
        }
    }
    void jobsTick() {
        std::vector<DownloadResult> results;
        std::vector<PreviewMetadata> metadata;
        bool repaint = jobs.collect(results, metadata);
        cacheTick();
        for (const auto& result : metadata) {
            auto it = fileIndex.find(result.path);
            if (it == fileIndex.end()) continue;
            setDuration(it->second, result.seconds);
            if (result.pixels) {
                files[it->second].pixels = result.pixels;
                const auto& s = store.settings;
                if (thumbnails() && s.showResolution) {
                    repaint = true;
                    if (!s.showDate && !s.truncate) captionLayoutDirty = true;
                }
            }
        }
        auto warning = jobs.retrievalWarning();
        if (!warning.empty() && !closing) {
            store.settings.retrieveThumbnails = false;
            rebuild(true, false, true);
            save();
            popup.close(false);
            MessageBoxW(window, warning.c_str(), tr::retrievalOff(), MB_OK | MB_ICONWARNING);
        }
        const auto activity = jobs.activity();
        if (activityTitle != activity) {
            activityTitle = activity;
            const auto title = activity.empty() ? L"Abser  ·  " + std::filesystem::path(folder).filename().wstring()
                                                : activity + L"  ·  Abser";
            SetWindowTextW(window, title.c_str());
        }
        if (cloud && !loading) {
            if (!IsIconic(window) && GetTickCount64() - lastInspect >= 2000) {
                lastInspect = GetTickCount64();
                auto [first, end] = viewportRows();
                std::vector<MediaRequest> viewport;
                for (int i = first; i < end; ++i)
                    if (auto file = entry(i); file && !file->directory && file->availability != Availability::Local &&
                        !jobs.retrieving(file->path))
                        viewport.push_back({file->path, file->availability == Availability::OnlineOnly});
                jobs.inspectVisible(std::move(viewport));
            }
            bool changed = false;
            for (const auto& item : jobs.changedAvailability()) {
                auto it = fileIndex.find(item.path);
                if (it == fileIndex.end() || jobs.downloading(item.path) || jobs.retrieving(item.path))
                    continue;
                auto& file = files[it->second];
                file.availability = item.onlineOnly ? Availability::OnlineOnly : Availability::Synced;
                if (!item.onlineOnly && store.settings.video() && file.duration < 0) worker->probe(file.path);
                if (!item.onlineOnly && awaiting == item.path) {
                    awaiting.clear();
                    playback = {};
                    invalidateTransport();
                }
                jobs.retryImage(item.path, true);
                repaint = changed = true;
            }
            if (changed) {
                jobs.refreshRetrieval();
                priority(true);
            }
        }
        for (auto& result : results) {
            auto it = fileIndex.find(result.path);
            if (it == fileIndex.end())
                continue;
            auto& file = files[it->second];
            repaint = true;
            if (result.success) {
                file.availability = Availability::Synced;
                if (store.settings.video() && file.duration < 0 && !loading) worker->probe(file.path);
                jobs.retryImage(result.path, true);
                priority(true);
            } else {
                notice = tr::downloadFailed();
                invalidateTransport();
            }
            if (awaiting == result.path) {
                bool start = result.success && autoPlayWhenReady;
                autoPlayWhenReady = false;
                if (result.success) {
                    awaiting.clear();
                    playback = {};
                    if (start && entry(selected()) && entry(selected())->path == result.path)
                        playRow(selected());
                }
                invalidateTransport();
            }
        }
        if (jobs.busy() && GetTickCount64() - lastSpin >= 65) {
            lastSpin = GetTickCount64();
            repaint = true;
            if (!awaiting.empty() && jobs.downloading(awaiting))
                invalidateTransport();
        }
        if (!enlargedImage.empty()) {
            positionImage();
            if (repaint) priority(true);
        }
        if (repaint) {
            InvalidateRect(browser(), nullptr, FALSE);
            if (transport == Transport::Video && !frame && !playback.path.empty())
                InvalidateRect(window, &preview, FALSE);
        }
        priority();
        retrieveThumbnails();
    }
};
App* app = nullptr;
std::wstring durationText(double seconds) {
    if (seconds < 0 || !std::isfinite(seconds))
        return L"\u2014";
    if (seconds < 10.0) {
        wchar_t value[32];
        swprintf(value, 32, seconds < 1.0 ? L"%.3fs" : L"%.2fs", seconds);
        return value;
    }
    auto s = static_cast<int64_t>(std::round(seconds));
    wchar_t value[64];
    if (s >= 3600)
        swprintf(value,
                 64,
                 L"%lld:%02lld:%02lld",
                 static_cast<long long>(s / 3600),
                 static_cast<long long>((s / 60) % 60),
                 static_cast<long long>(s % 60));
    else
        swprintf(value, 64, L"%lld:%02lld", static_cast<long long>(s / 60), static_cast<long long>(s % 60));
    return value;
}
std::wstring modifiedText(int64_t unixSeconds) {
    const time_t value = static_cast<time_t>(unixSeconds);
    std::tm local{};
    localtime_s(&local, &value);
    SYSTEMTIME st{};
    st.wYear = static_cast<WORD>(local.tm_year + 1900);
    st.wMonth = static_cast<WORD>(local.tm_mon + 1);
    st.wDay = static_cast<WORD>(local.tm_mday);
    wchar_t date[64]{};
    GetDateFormatEx(tr::isJapanese() ? L"ja-JP" : LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &st, nullptr, date, 64, nullptr);
    wchar_t time[32]{};
    swprintf(time, 32, L" %02d:%02d", local.tm_hour, local.tm_min);
    return std::wstring(date) + time;
}
void tooltip(HWND owner, HWND control, const wchar_t* text, bool initial) {
    TOOLINFOW ti{sizeof(ti)};
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = owner;
    ti.uId = reinterpret_cast<UINT_PTR>(control);
    ti.lpszText = const_cast<LPWSTR>(text);
    SendMessageW(app->tooltip, initial ? TTM_ADDTOOLW : TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
}

void updateTips(App& a, bool initial) {
    tooltip(a.window, a.calendarButton, tr::filterDates(), initial);
    tooltip(a.window, a.play, tr::playTip(), initial);
    tooltip(a.window, a.notes.tab, tr::notepad(), initial);
    tooltip(a.window, a.notes.smaller, tr::smallerText(), initial);
    tooltip(a.window, a.notes.larger, tr::largerText(), initial);
    tooltip(a.window, a.filters[0], tr::allCategoriesTip(), initial);
    if (initial)
        for (int i = 1; i < int(kCategoryCount); ++i)
            tooltip(a.window, a.filters[i], tr::colors[i](), true);
    tooltip(a.window, a.mute, tr::muteTip(), initial);
    a.updateModeButtons(initial);
    tooltip(a.window, a.gear, tr::settings(), initial);
    tooltip(a.window, a.search, tr::searchTip(), initial);
}

// Let the native edit own the caret/selection while editing. At rest draw the
// exact suffix flush with the right edge, even after resize or focus loss.
LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    auto& a = *app;
    if (hwnd == a.path) {
        if (msg == WM_LBUTTONDBLCLK) {
            a.closeLocations();
            PostMessageW(a.window, WM_BROWSE, 0, 0);
            return 0;
        }
        if (msg == WM_LBUTTONDOWN) {
            const bool wasOpen = a.popup.attachedTo(hwnd);
            if (wasOpen) a.closeLocations();
            const auto result = DefSubclassProc(hwnd, msg, w, l);
            if (!wasOpen && GetFocus() == hwnd) a.showLocations();
            return result;
        }
        if (msg == WM_KILLFOCUS) {
            if (!GetWindowTextLengthW(hwnd) && !a.folder.empty())
                SetWindowTextW(hwnd, a.folder.c_str());
            if (w && reinterpret_cast<HWND>(w) != a.popup.handle()) a.closeLocations();
        }
        if (msg == WM_MOUSEWHEEL && a.popup.attachedTo(hwnd))
            return SendMessageW(a.popup.handle(), msg, w, l);
    }
    if ((msg == WM_PAINT || msg == WM_PRINTCLIENT) && GetFocus() != hwnd) {
        PAINTSTRUCT ps{};
        HDC dc = msg == WM_PAINT ? BeginPaint(hwnd, &ps) : reinterpret_cast<HDC>(w);
        RECT r{};
        GetClientRect(hwnd, &r);
        auto value = contents(hwnd);
        bufferedPaint(dc, r, [&](HDC mem) {
            fill(mem, r, PANEL);
            SelectObject(mem, a.font);
            if (hwnd == a.path && a.checked) {
                icon(mem, {0, 0, a.scale(16), r.bottom}, Icon::Done, ACCENT, a.scale(15));
                r.left += a.scale(20);
            }
            bool right = hwnd == a.path && measure(mem, value) > r.right - r.left;
            if (value.empty())
                textDraw(mem, hwnd == a.path ? tr::folderPath() : tr::search(), r, MUTED);
            else
                textDraw(mem, value, r, TEXT, DT_SINGLELINE | DT_VCENTER | (right ? DT_RIGHT : DT_LEFT));
        });
        if (msg == WM_PAINT)
            EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_ERASEBKGND)
        return 1;
    auto result = DefSubclassProc(hwnd, msg, w, l);
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == WM_SIZE || msg == WM_SETTEXT)
        InvalidateRect(hwnd, nullptr, FALSE);
    return result;
}
int filterCheck(uint16_t mask, int index) {
    if (index) return (mask & (1u << index)) ? BST_CHECKED : BST_UNCHECKED;
    return mask == kAllCategories ? BST_CHECKED : mask ? BST_INDETERMINATE : BST_UNCHECKED;
}
LRESULT CALLBACK ButtonProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (message == WM_ERASEBKGND)
        return 1;
    const int id = GetDlgCtrlID(hwnd);
    const auto& mode = app->store.settings;
    if (!app->notes.open && ((id == ID_AUDIO && mode.audio()) || (id == ID_VIDEO && mode.video()) ||
                             (id == ID_IMAGE && mode.image()))) {
        if (message == WM_RBUTTONDOWN) return 0;
        if (message == WM_RBUTTONUP || message == WM_CONTEXTMENU) {
            app->showRefreshMenu(hwnd);
            return 0;
        }
    }
    if (id >= ID_FILTER && id < ID_FILTER + int(kCategoryCount)) {
        if (message == BM_GETCHECK)
            return filterCheck(mode.categoryMask, id - ID_FILTER);
        if (message == WM_RBUTTONDOWN)
            return 0;
        if (message == WM_RBUTTONUP || message == WM_CONTEXTMENU) {
            app->renameCategory(id - ID_FILTER);
            return 0;
        }
    }
    // Owner-drawn buttons normally turn a rapid second press into a
    // double-click notification. Each press should toggle the filter.
    if (message == WM_LBUTTONDBLCLK && GetDlgCtrlID(hwnd) >= ID_FILTER)
        message = WM_LBUTTONDOWN;
    return DefSubclassProc(hwnd, message, wParam, lParam);
}
RECT volumeChannel(HWND hwnd) {
    RECT r{};
    SendMessageW(hwnd, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&r));
    RECT client{};
    GetClientRect(hwnd, &client);
    if (r.right <= r.left) {
        r.left = app->scale(6);
        r.right = client.right - app->scale(6);
    }
    return r;
}
void volumeAt(HWND hwnd, int x, UINT event = TB_THUMBTRACK) {
    const RECT channel = volumeChannel(hwnd);
    const int position = std::clamp(MulDiv(x - channel.left, 100, std::max(1L, channel.right - channel.left)), 0, 100);
    SendMessageW(hwnd, TBM_SETPOS, TRUE, position);
    InvalidateRect(hwnd, nullptr, FALSE);
    SendMessageW(app->window, WM_HSCROLL, MAKEWPARAM(event, position), reinterpret_cast<LPARAM>(hwnd));
}
void paintVolume(HWND hwnd, HDC dc) {
    RECT r{};
    GetClientRect(hwnd, &r);
    fill(dc, r, BG);
    const auto channel = volumeChannel(hwnd);
    const int value = static_cast<int>(SendMessageW(hwnd, TBM_GETPOS, 0, 0)), y = (r.top + r.bottom) / 2;
    const int x = channel.left + MulDiv(value, channel.right - channel.left, 100);
    line(dc, channel.left, y, channel.right, y, LINE, app->scale(3));
    line(dc, channel.left, y, x, y, ACCENT, app->scale(2));
    RECT thumb{x - app->scale(4), y - app->scale(7), x + app->scale(4), y + app->scale(7)};
    HBRUSH brush = CreateSolidBrush(ACCENT);
    auto oldBrush = SelectObject(dc, brush);
    auto oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, thumb.left, thumb.top, thumb.right, thumb.bottom, app->scale(3), app->scale(3));
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(brush);
    if (GetFocus() == hwnd) {
        RECT focus = r;
        InflateRect(&focus, -1, -1);
        DrawFocusRect(dc, &focus);
    }
}
LRESULT CALLBACK VolumeProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (message == WM_ERASEBKGND)
        return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        bufferedPaint(dc, ps.rcPaint, [&](HDC memory) { paintVolume(hwnd, memory); });
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (message == WM_PRINTCLIENT) {
        paintVolume(hwnd, reinterpret_cast<HDC>(wParam));
        return 0;
    }
    if (message == WM_LBUTTONDOWN) {
        SetFocus(hwnd);
        SetCapture(hwnd);
        volumeAt(hwnd, GET_X_LPARAM(lParam));
        return 0;
    }
    if (message == WM_MOUSEMOVE && GetCapture() == hwnd) {
        volumeAt(hwnd, GET_X_LPARAM(lParam));
        return 0;
    }
    if (message == WM_LBUTTONUP && GetCapture() == hwnd) {
        volumeAt(hwnd, GET_X_LPARAM(lParam), TB_ENDTRACK);
        ReleaseCapture();
        return 0;
    }
    if (message == WM_SETFOCUS || message == WM_KILLFOCUS)
        InvalidateRect(hwnd, nullptr, FALSE);
    return DefSubclassProc(hwnd, message, wParam, lParam);
}
void drawHeading(App& a, HDC dc, RECT r, SortColumn col) {
    const bool active = a.store.settings.sortColumn == col;
    const auto* label = tr::columns[int(col)]();
    SelectObject(dc, a.smallFont);
    // Lay out the indicator independently so an ellipsis never consumes it.
    if (active) {
        RECT arrow = r;
        const int width = a.scale(11);
        arrow.left = std::max(r.left, std::min<LONG>(r.left + measure(dc, label) + a.scale(3), r.right - width));
        arrow.right = arrow.left + width;
        textDraw(dc, a.store.settings.ascending ? L"↑" : L"↓", arrow, ACCENT, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        r.right = arrow.left;
    }
    if (r.right > r.left) textDraw(dc, label, r, active ? ACCENT : MUTED);
}
void paintHeader(HWND hwnd, HDC dc) {
    RECT client{};
    GetClientRect(hwnd, &client);
    fill(dc, client, BG);
    SelectObject(dc, app->smallFont);
    for (int i = 0; i < static_cast<int>(app->columns.size()); ++i) {
        RECT cell{};
        if (!Header_GetItemRect(hwnd, i, &cell))
            continue;
        auto col = app->columns[i];
        RECT text = cell;
        text.left += app->scale(cell.right - cell.left < app->scale(40) ? 2 : 6);
        text.right -= app->scale(2);
        drawHeading(*app, dc, text, col);
        line(dc, cell.right - 1, cell.top + app->scale(5), cell.right - 1, cell.bottom - app->scale(5), LINE);
    }
    line(dc, 0, client.bottom - 1, client.right, client.bottom - 1, LINE);
}
LRESULT CALLBACK HeaderProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (msg == WM_ERASEBKGND)
        return 1;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        bufferedPaint(dc, ps.rcPaint, [&](HDC m) { paintHeader(hwnd, m); });
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_PRINTCLIENT) {
        paintHeader(hwnd, reinterpret_cast<HDC>(w));
        return 0;
    }
    if (msg == WM_RBUTTONDOWN)
        return 0;
    if (msg == WM_RBUTTONUP || msg == WM_CONTEXTMENU) {
        POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (msg == WM_RBUTTONUP)
            ClientToScreen(hwnd, &pt);
        app->columnMenu(pt);
        return 0;
    }
    if ((msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) && (modifiedClick() || (w & (MK_CONTROL | MK_SHIFT)))) {
        HDHITTESTINFO hit{};
        hit.pt = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        int i = static_cast<int>(SendMessageW(hwnd, HDM_HITTEST, 0, reinterpret_cast<LPARAM>(&hit)));
        if (i >= 0 && i < static_cast<int>(app->columns.size()) && (hit.flags & HHT_ONHEADER)) {
            auto col = app->columns[i];
            if (col == SortColumn::Name || col == SortColumn::Modified) {
                auto& s = app->store.settings;
                auto& align = col == SortColumn::Name ? s.alignNameRight : s.alignDateRight;
                align = !align;
                app->dirty();
                InvalidateRect(app->list, nullptr, FALSE);
                return 0;
            }
        }
    }
    return DefSubclassProc(hwnd, msg, w, l);
}
LRESULT CALLBACK GridFileProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    if (message == WM_MOUSEMOVE && !GetCapture()) {
        if (!PtInRect(&app->resolutionHover, pt)) app->hideResolution();
        if (app->resolutionText.empty() && app->store.settings.showResolution) {
            TRACKMOUSEEVENT track{sizeof(track), TME_HOVER | TME_LEAVE, hwnd, 350};
            TrackMouseEvent(&track);
        }
    } else if (message == WM_MOUSEHOVER) {
        app->showResolution(pt);
    } else if (message == WM_MOUSELEAVE || message == WM_MOUSEWHEEL || message == WM_LBUTTONDOWN ||
               message == WM_RBUTTONDOWN || message == WM_SHOWWINDOW || message == WM_SIZE) {
        app->hideResolution();
    }
    if (app->fileMouse(hwnd, message, wParam, lParam)) return 0;
    return DefSubclassProc(hwnd, message, wParam, lParam);
}
LRESULT CALLBACK ListProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (app->fileMouse(hwnd, message, wParam, lParam)) return 0;
    if (message == WM_NOTIFY) {
        auto h = reinterpret_cast<NMHDR*>(lParam);
        if (h->hwndFrom == ListView_GetHeader(hwnd) && h->code == HDN_ENDDRAG) {
            auto drag = reinterpret_cast<NMHEADERW*>(lParam);
            // Defer rebuilding the virtual columns until the native header has
            // released capture. This keeps subitem IDs and hit tests in sync.
            if (drag->pitem && (drag->pitem->mask & HDI_ORDER) && drag->pitem->iOrder != drag->iItem)
                PostMessageW(app->window, WM_REORDER, drag->iItem, drag->pitem->iOrder);
            return TRUE;
        }
        if (h->hwndFrom == ListView_GetHeader(hwnd) && (h->code == HDN_ENDTRACKW || h->code == HDN_ENDTRACKA)) {
            app->scrollbars.refresh();
            app->dirty();
        }
    }
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
        LVHITTESTINFO hit{};
        hit.pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int hitRow = ListView_SubItemHitTest(hwnd, &hit);
        int y = hit.pt.y - app->scrollbars.bodyOffset();
        if (y >= 0 && app->store.settings.showFolders) {
            int row = ListView_GetTopIndex(hwnd) + y / app->scrollbars.itemHeight();
            if (auto f = app->entry(row); f && f->directory) {
                app->toggleFolder(row);
                return 0;
            }
        }
        if (hitRow >= 0 && hit.iSubItem >= 0 && hit.iSubItem < int(app->columns.size())) {
            auto col = app->columns[hit.iSubItem];
            POINT screen = hit.pt;
            ClientToScreen(hwnd, &screen);
            app->clickRow(hitRow,
                          col == SortColumn::Category ? Grid::Hit::Category
                          : col == SortColumn::Status ? Grid::Hit::Cloud
                                                      : Grid::Hit::File,
                          screen);
            return 0;
        }
        if (y >= 0) return 0;
    }
    if (message == WM_RBUTTONDOWN)
        return 0;
    if (message == WM_RBUTTONUP || message == WM_CONTEXTMENU) {
        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (message == WM_RBUTTONUP)
            ClientToScreen(hwnd, &point);
        if (point.x == -1 && point.y == -1)
            app->categoryForSelection();
        else {
            POINT local = point;
            ScreenToClient(hwnd, &local);
            LVHITTESTINFO hit{};
            hit.pt = local;
            ListView_SubItemHitTest(hwnd, &hit);
            if (hit.iItem >= 0)
                app->assignCategory(hit.iItem, point);
        }
        return 0;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}
void paintEmpty(App& a, HDC dc, RECT r) {
    r.top = a.scale(50);
    r.left = a.scale(12);
    r.right -= a.scale(12);
    const auto& settings = a.store.settings;
    std::wstring msg = a.loading                                       ? tr::openingFolder()
                       : a.store.settings.image() && !a.notice.empty() ? a.notice
                       : a.folder.empty()
                           ? tr::emptyStart()
                       : a.files.empty() ? (settings.image() ? tr::noImages() : settings.video() ? tr::noVideos() : tr::noAudio())
                                         : tr::noMatches();
    SelectObject(dc, a.font);
    textDraw(dc, msg, r, MUTED, DT_CENTER | DT_TOP | DT_WORDBREAK);
}
void drawFolder(App& a, HDC dc, RECT r, int row) {
    const auto* f = a.entry(row);
    if (!f || !f->directory)
        return;
    const auto& n = a.sections.nodes[f->section];
    fill(dc, r, row == a.selected() ? SELECTED : SURFACE);
    line(dc, r.left, r.bottom - 1, r.right, r.bottom - 1, BG);
    int indent = std::min(a.scale(12 * (n.depth - 1)), int(r.right - r.left) / 4);
    RECT label = r;
    label.left += indent;
    icon(dc, {label.left, label.top, label.left + a.scale(33), label.bottom}, Icon::Folder, ACCENT, a.scale(17));
    label.left += a.scale(32);
    label.right -= a.scale(35);
    SelectObject(dc, a.font);
    if (n.expanded) {
        std::wstring status = n.loading                        ? tr::loading()
                              : !n.error.empty()               ? tr::unavailable()
                              : n.loaded && n.children.empty() ? tr::empty()
                                                               : L"";
        if (!status.empty()) {
            SelectObject(dc, a.smallFont);
            textDraw(dc, status, label, MUTED, DT_SINGLELINE | DT_RIGHT | DT_VCENTER);
            label.right -= measure(dc, status) + a.scale(8);
            SelectObject(dc, a.font);
        }
    }
    textDraw(dc, f->name, label, TEXT);
    const int x = r.right - a.scale(21), y = (r.top + r.bottom) / 2, d = a.scale(4), w = std::max(1, a.scale(2));
    if (n.expanded) {
        line(dc, x - d, y - d / 2, x, y + d / 2, ACCENT, w);
        line(dc, x, y + d / 2, x + d, y - d / 2, ACCENT, w);
    } else {
        line(dc, x - d / 2, y - d, x + d / 2, y, MUTED, w);
        line(dc, x + d / 2, y, x - d / 2, y + d, MUTED, w);
    }
}
LRESULT CALLBACK imagePreviewProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
    auto& a = *reinterpret_cast<App*>(data);
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_LBUTTONDOWN) { a.closeImage(); return 0; }
    if (msg == WM_MOUSEWHEEL) return SendMessageW(a.browser(), msg, w, l);
    if (msg == WM_SETCURSOR) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
    if (msg == WM_PAINT || msg == WM_PRINTCLIENT) {
        PAINTSTRUCT ps{};
        HDC dc = msg == WM_PAINT ? BeginPaint(hwnd, &ps) : reinterpret_cast<HDC>(w);
        RECT box{};
        GetClientRect(hwnd, &box);
        bufferedPaint(dc, box, [&](HDC memory) {
            fill(memory, box, BG);
            bitmapFit(memory, box, a.jobs.image(a.enlargedImage));
        });
        if (msg == WM_PAINT) EndPaint(hwnd, &ps);
        return 0;
    }
    return DefSubclassProc(hwnd, msg, w, l);
}
LRESULT CALLBACK PinnedProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    App& a = *app;
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PRINTCLIENT:
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = msg == WM_PAINT ? BeginPaint(hwnd, &ps) : reinterpret_cast<HDC>(w);
        RECT area{};
        GetClientRect(hwnd, &area);
        bufferedPaint(dc, area, [&](HDC memory) {
            fill(memory, area, PANEL);
            for (const auto& pin : a.pins) {
                int state = SaveDC(memory);
                IntersectClipRect(memory, 0, pin.top, area.right, pin.top + pin.height);
                drawFolder(
                    a, memory, {0, pin.top + pin.offset, area.right + a.scale(8), pin.top + pin.height}, pin.row);
                RestoreDC(memory, state);
            }
        });
        if (msg == WM_PAINT)
            EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    case WM_MOUSEWHEEL:
        return SendMessageW(a.browser(), msg, w, l);
    case WM_LBUTTONDOWN: {
        const int y = GET_Y_LPARAM(l);
        for (auto pin : a.pins)
            if (y >= pin.top && y < pin.top + pin.height) {
                a.toggleFolder(pin.row);
                return 0;
            }
        return 0;
    }
    }
    return DefSubclassProc(hwnd, msg, w, l);
}
void drawStatus(App& a, HDC dc, RECT box, const FileEntry& f, const wchar_t* action, bool details = false) {
    if (f.availability == Availability::Local)
        return;
    int size = a.scale(16);
    if (details && action) {
        SelectObject(dc, a.smallFont);
        const int width = measure(dc, action);
        // Keep the user's column width. The default Status cell fits
        // “Waiting” under the spinner. Wider cells can show both inline.
        if (width + a.scale(27) <= box.right - box.left) {
            RECT label = box;
            label.right -= a.scale(23);
            textDraw(dc, action, label, TEXT, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
            box.left = label.right;
        } else if (width + a.scale(2) <= box.right - box.left) {
            RECT label = box;
            label.top = box.top + a.scale(14);
            textDraw(dc, action, label, TEXT, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            box.bottom = label.top;
            size = a.scale(13);
        }
    }
    const bool online = f.availability == Availability::OnlineOnly;
    icon(dc, box, action ? Icon::Spinner : online ? Icon::Cloud : Icon::Synced,
         online ? ONLINE : SUCCESS, size);
}
void drawTile(App& a, HDC dc, int index, const Grid::Tile& t) {
    auto e = a.entry(index);
    if (!e)
        return;
    const auto& s = a.store.settings;
    if (e->directory) {
        drawFolder(a, dc, t.cell, index);
        return;
    }
    const bool selected = index == a.selected();
    const bool selectedVideo = s.video() && selected;
    const bool last = e->path == a.previous;
    const bool grayHighlight = selected || (s.video() && last);
    fill(dc, t.cell, selectedVideo ? VIDEO_SELECTED : grayHighlight ? SELECTED : last ? PREVIOUS : PANEL);
    const COLORREF nameInk = selectedVideo ? ON_ACCENT : TEXT;
    const COLORREF infoInk = selectedVideo ? ON_ACCENT : MUTED;
    fill(dc, t.image, VIDEO_MATTE);
    if (!(a.frame && !a.docked && !a.videoView.enlarged() && e->path == a.playback.path)) {
        HBITMAP image = nullptr;
        if (s.video() && s.animatedThumbnails && e->availability != Availability::OnlineOnly)
            image = a.animations.image({e->path, e->sizeBytes, e->modified});
        if (!image) image = a.jobs.image(e->path);
        if (image) bitmapFit(dc, t.image, image);
    }
    if (s.categories()) {
        auto rect = t.category;
        InflateRect(&rect, -a.scale(3), -a.scale(3));
        swatch(dc, rect, e->category, true, selectedVideo);
    }
    if (a.cloud && e->availability != Availability::Local) {
        const wchar_t* action = a.jobs.activityLabel(e->path);
        if (action) {
            SelectObject(dc, a.smallFont);
            RECT label = t.status;
            label.left = std::max<LONG>(t.image.left, label.left - measure(dc, action) - a.scale(10));
            fill(dc, label, BG);
            label.left += a.scale(4);
            label.right = t.status.left;
            textDraw(dc, action, label, TEXT, DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        } else if (!a.jobs.image(e->path)) {
            if (auto reason = a.jobs.skippedReason(e->path)) {
                SelectObject(dc, a.smallFont);
                textDraw(dc, reason, t.image, MUTED, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            }
        }
        badge(dc, t.status);
        drawStatus(a, dc, t.status, *e, action);
    }
    const auto cap = thumbnailCaption(dc, *e, s, t.label, a.dpi, a.font, a.smallFont);
    SelectObject(dc, a.font);
    if (s.truncate) {
        auto value = abbreviate(e->name, cap.name.right - cap.name.left, [&](const auto& text) { return measure(dc, text); });
        textDraw(dc, value, cap.name, nameInk, DT_TOP | DT_SINGLELINE);
    } else {
        textDraw(dc, e->name, cap.name, nameInk, DT_TOP | DT_WORDBREAK | DT_EDITCONTROL);
    }
    SelectObject(dc, a.smallFont);
    if (s.showDate)
        textDraw(dc, modifiedText(e->modified), cap.date, infoInk, DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    constexpr UINT right = DT_RIGHT | DT_SINGLELINE | DT_VCENTER;
    if (!cap.resolution.empty()) textDraw(dc, cap.resolution, cap.resolutionBox, infoInk, right);
    if (!cap.duration.empty()) textDraw(dc, cap.duration, cap.durationBox, infoInk, right);
}
void drawCell(App& a, HDC dc, int row, int sub, RECT r) {
    const auto* e = a.entry(row);
    if (!e || sub < 0 || sub >= int(a.columns.size()))
        return;
    auto col = a.columns[sub];
    bool selected = (ListView_GetItemState(a.list, row, LVIS_SELECTED) & LVIS_SELECTED) != 0;
    fill(dc, r, selected ? SELECTED : e->path == a.previous ? PREVIOUS : PANEL);
    const int saved = SaveDC(dc);
    IntersectClipRect(dc, r.left, r.top, r.right, r.bottom);
    const RECT cell = r;
    if (e->parent && col == SortColumn::Name) r.left += a.scale(6);
    if (col == SortColumn::Category) {
        int size = a.scale(11);
        RECT s{r.left + (r.right - r.left - size) / 2, r.top + (r.bottom - r.top - size) / 2, 0, 0};
        s.right = s.left + size;
        s.bottom = s.top + size;
        swatch(dc, s, e->category);
    } else if (col == SortColumn::Status)
        drawStatus(a, dc, r, *e, a.jobs.activityLabel(e->path), true);
    else if (col == SortColumn::Preview) {
        InflateRect(&r, -a.scale(3), -a.scale(2));
        bitmapFit(dc, r, a.jobs.image(e->path));
    } else {
        r.left += a.scale(7);
        r.right -= a.scale(7);
        SelectObject(dc, a.font);
        std::wstring value = col == SortColumn::Name       ? e->name
                             : col == SortColumn::Duration ? durationText(e->duration)
                                                           : modifiedText(e->modified);
        bool right = col == SortColumn::Duration || (col == SortColumn::Name && a.store.settings.alignNameRight) ||
                     (col == SortColumn::Modified && a.store.settings.alignDateRight);
        textDraw(dc,
                 value,
                 r,
                 col == SortColumn::Name ? TEXT : MUTED,
                 DT_VCENTER | DT_SINGLELINE | (right ? DT_RIGHT : DT_LEFT | DT_END_ELLIPSIS));
    }
    if (e->parent && a.sections.nodes[e->parent].end == row + 1)
        line(dc, cell.left, cell.bottom - 1, cell.right, cell.bottom - 1, SURFACE);
    RestoreDC(dc, saved);
}
void drawScrollingRows(App& a, HDC dc, RECT viewport, int first, int y, int h) {
    const int left = -GetScrollPos(a.list, SB_HORZ);
    std::array<int, 6> widths{};
    for (int i = 0; i < int(a.columns.size()); ++i)
        widths[i] = ListView_GetColumnWidth(a.list, i);
    for (int row = first; y < viewport.bottom && row < int(a.visible.size()); ++row, y += h) {
        const auto* file = a.entry(row);
        if (!file) continue;
        if (file->directory) {
            drawFolder(a, dc, {0, y, viewport.right, y + h}, row);
            continue;
        }
        int x = left;
        for (int i = 0; i < int(a.columns.size()) && x < viewport.right; ++i) {
            if (x + widths[i] > 0) drawCell(a, dc, row, i, {x, y, x + widths[i], y + h});
            x += widths[i];
        }
    }
}
void setFonts(App& a) {
    if (a.font)
        DeleteObject(a.font);
    if (a.smallFont)
        DeleteObject(a.smallFont);
    a.font = CreateFontW(-a.scale(12),
                         0,
                         0,
                         0,
                         FW_NORMAL,
                         FALSE,
                         FALSE,
                         FALSE,
                         DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS,
                         CLIP_DEFAULT_PRECIS,
                         CLEARTYPE_QUALITY,
                         DEFAULT_PITCH,
                         tr::isJapanese() ? L"Yu Gothic UI" : L"Segoe UI");
    a.smallFont = CreateFontW(-a.scale(11),
                              0,
                              0,
                              0,
                              FW_NORMAL,
                              FALSE,
                              FALSE,
                              FALSE,
                              DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY,
                              DEFAULT_PITCH,
                              tr::isJapanese() ? L"Yu Gothic UI" : L"Segoe UI");
    if (a.notes.edit) a.notes.setFont(a.font, a.store.settings.noteSize, a.dpi);
    for (HWND child : {a.path, a.search, a.list, a.volume, a.play})
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(a.font), TRUE);
    SendMessageW(ListView_GetHeader(a.list), WM_SETFONT, reinterpret_cast<WPARAM>(a.smallFont), TRUE);
    if (a.rowImages)
        ImageList_Destroy(a.rowImages);
    a.rowImages = ImageList_Create(1, a.scale(29), ILC_COLOR32, 1, 1);
    ListView_SetImageList(a.list, a.rowImages, LVSIL_SMALL);
}
void layout(App& a) {
    a.hideResolution();
    RECT r{};
    GetClientRect(a.window, &r);
    int w = r.right, h = r.bottom, p = a.scale(10), bh = a.scale(24);
    if (w <= 0 || h <= 0)
        return;
    auto& s = a.store.settings;
    MoveWindow(a.music, p, a.scale(8), bh, bh, TRUE);
    MoveWindow(a.movies, p + bh, a.scale(8), bh, bh, TRUE);
    MoveWindow(a.photos, p + 2 * bh, a.scale(8), bh, bh, TRUE);
    MoveWindow(a.notes.tab, p + 3 * bh, a.scale(8), bh, bh, TRUE);
    const auto box = a.pathBox(w);
    MoveWindow(a.path, box.left + a.scale(6), a.scale(12),
               std::max<int>(1, box.right - box.left - 2 * a.scale(6)), a.scale(16), TRUE);
    for (HWND control : {a.play, a.volume, a.mute})
        ShowWindow(control, a.transport == Transport::None ? SW_HIDE : SW_SHOWNA);
    MoveWindow(a.gear, w - p - bh, a.scale(8), bh, bh, TRUE);
    for (HWND control : {a.calendarButton, a.search}) ShowWindow(control, a.notes.open ? SW_HIDE : SW_SHOWNA);
    if (a.notes.open) {
        for (HWND control : {a.clearSearch, a.dateChip, a.nameSort, a.dateSort, a.extraSort}) ShowWindow(control, SW_HIDE);
        const int right = w - p, clearWidth = a.scale(tr::isJapanese() ? 76 : 66);
        const int group = right - clearWidth - a.scale(8) - 2 * bh;
        MoveWindow(a.notes.wrap, p, a.scale(38), group - p - a.scale(4), bh, TRUE);
        MoveWindow(a.notes.smaller, group, a.scale(38), bh, bh, TRUE);
        MoveWindow(a.notes.larger, group + bh + a.scale(2), a.scale(38), bh, bh, TRUE);
        MoveWindow(a.notes.clear, right - clearWidth, a.scale(38), clearWidth, bh, TRUE);
    } else a.layoutHeadings(true);
    MoveWindow(a.calendarButton, w - p - bh, a.scale(38), bh, bh, TRUE);
    MoveWindow(a.mute, p, h - a.scale(36), a.scale(24), a.scale(24), TRUE);
    const int cell = std::min(a.scale(27), (w - 2 * p) / int(kCategoryCount));
    for (int i = 0; i < int(kCategoryCount); ++i) {
        MoveWindow(a.filters[i], p + i * cell, a.scale(67), cell - 1, a.scale(26), TRUE);
        ShowWindow(a.filters[i], !a.notes.open && s.categories() ? SW_SHOWNA : SW_HIDE);
    }
    a.browserBounds(a.docked);
    a.notes.layout(a.view, a.dpi);
    ShowWindow(a.scrollbars.host(), a.notes.open || a.thumbnails() ? SW_HIDE : SW_SHOWNA);
    ShowWindow(a.grid.window, !a.notes.open && a.thumbnails() ? SW_SHOWNA : SW_HIDE);
    if (!a.notes.open && a.thumbnails())
        a.grid.layout(a.view, a.dpi, a.font, a.smallFont, s, static_cast<int>(a.visible.size()), a.cloud);
    else if (!a.notes.open)
        a.scrollbars.layout(a.view, a.dpi);
    a.updatePins();
    a.positionVideo();
    MoveWindow(a.play, p, h - a.scale(88), a.scale(26), a.scale(30), TRUE);
    MoveWindow(
        a.volume, p + a.scale(27), h - a.scale(36), std::max(a.scale(40), w - 2 * p - a.scale(71)), a.scale(24), TRUE);
    InvalidateRect(a.window, nullptr, FALSE);
    InvalidateRect(a.music, nullptr, FALSE);
    InvalidateRect(a.movies, nullptr, FALSE);
    InvalidateRect(a.photos, nullptr, FALSE);
    InvalidateRect(a.notes.tab, nullptr, FALSE);
    a.priority(true);
}
void changeLanguage(App& a, bool japanese) {
    if (a.store.settings.japanese == japanese) return;
    const auto anchor = a.captureTopAnchor();
    a.store.settings.japanese = japanese;
    tr::japanese = japanese;
    setFonts(a);
    a.popup.setFonts(a.font, a.smallFont);
    SendMessageW(a.path, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(tr::folderPath()));
    SendMessageW(a.search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(tr::search()));
    SetWindowTextW(a.gear, tr::settings());
    SetWindowTextW(a.calendarButton, tr::filterDates());
    SetWindowTextW(a.clearSearch, tr::clearSearch());
    SetWindowTextW(a.dateChip, tr::dateChip());
    SetWindowTextW(a.extraSort, tr::reverseSort());
    SetWindowTextW(a.nameSort, tr::sortName());
    SetWindowTextW(a.dateSort, tr::sortDate());
    SetWindowTextW(a.notes.tab, tr::notepad());
    SetWindowTextW(a.notes.wrap, tr::wordWrap());
    SetWindowTextW(a.notes.smaller, tr::smallerText());
    SetWindowTextW(a.notes.larger, tr::largerText());
    a.notes.refresh();
    SetWindowTextW(a.imagePopup, tr::previewWindow());
    SetWindowTextW(a.mute, a.store.settings.muted ? tr::unmute() : tr::mute());
    SetWindowTextW(a.play, tr::playPause());
    SetWindowTextW(a.volume, tr::volume());
    SetWindowTextW(a.pinned, tr::folderHeaders());
    SetWindowTextW(a.list, tr::mediaFiles());
    SetWindowTextW(a.grid.window, tr::thumbnails());
    if (HWND host = a.scrollbars.host()) {
        SetWindowTextW(host, tr::listViewport());
        SetWindowTextW(GetDlgItem(host, SlimScrollbars::AnimationId), tr::smoothScroll());
        SetWindowTextW(GetDlgItem(host, SlimScrollbars::VerticalId), tr::verticalScroll());
        SetWindowTextW(GetDlgItem(host, SlimScrollbars::HorizontalId), tr::horizontalScroll());
    }
    // Retain the current column order, widths, sort direction and selection.
    for (int i = 0; i < int(a.columns.size()); ++i) {
        LVCOLUMNW c{};
        c.mask = LVCF_TEXT;
        c.pszText = const_cast<LPWSTR>(tr::columns[int(a.columns[i])]());
        ListView_SetColumn(a.list, i, &c);
    }
    a.headerSort();
    updateTips(a, false);
    a.refreshLabels();
    layout(a);
    a.restoreAnchor(anchor);
    a.dirty();
    RedrawWindow(a.window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void drawButtonContent(const DRAWITEMSTRUCT& d) {
    App& a = *app;
    HDC dc = d.hDC;
    RECT r = d.rcItem;
    bool pressed = (d.itemState & ODS_SELECTED) != 0, focused = (d.itemState & ODS_FOCUS) != 0;
    fill(dc, r, pressed ? SELECTED : BG);
    if (d.CtlID == Notepad::Margin) {
        a.notes.drawMargin(dc, r);
        return;
    } else if (d.CtlID == Notepad::Smaller || d.CtlID == Notepad::Larger) {
        fill(dc, r, pressed ? SELECTED : SURFACE);
        const auto color = IsWindowEnabled(d.hwndItem) ? TEXT : OUTLINE;
        const int x = r.right / 2, y = r.bottom / 2, radius = a.scale(5);
        line(dc, x - radius, y, x + radius + 1, y, color, a.scale(1));
        if (d.CtlID == Notepad::Larger)
            line(dc, x, y - radius, x, y + radius + 1, color, a.scale(1));
    } else if (d.CtlID == Notepad::Wrap || d.CtlID == Notepad::Clear) {
        SelectObject(dc, a.font);
        if (d.CtlID == Notepad::Wrap) {
            const bool checked = a.store.settings.wordWrap;
            const int size = a.scale(13), top = (r.bottom - size) / 2;
            RECT box{0, top, size, top + size};
            fill(dc, box, checked ? ACCENT : OUTLINE);
            if (checked) icon(dc, box, Icon::Done, ON_ACCENT, size);
            else { InflateRect(&box, -1, -1); fill(dc, box, BG); }
            r.left += a.scale(21);
            textDraw(dc, tr::wordWrap(), r, TEXT);
            // Keep keyboard focus on the checkbox, never invert the label.
            if (focused && !(d.itemState & ODS_NOFOCUSRECT)) {
                InflateRect(&box, 1, 1);
                DrawFocusRect(dc, &box);
            }
            return;
        } else {
            const bool undo = a.notes.undoable();
            const auto ink = !IsWindowEnabled(a.notes.clear) ? OUTLINE : undo ? ACCENT : TEXT;
            fill(dc, r, pressed ? SELECTED : SURFACE);
            const auto label = undo ? tr::undoClear() : tr::clear();
            const int pad = (r.right - measure(dc, label) - a.scale(22)) / 2;
            icon(dc, {pad, 0, pad + a.scale(16), r.bottom}, undo ? Icon::Undo : Icon::Trash, ink, a.scale(15));
            r.left = pad + a.scale(22);
            textDraw(dc, label, r, ink);
        }
    } else if (d.CtlID >= ID_FILTER && d.CtlID < ID_FILTER + kCategoryCount) {
        int i = d.CtlID - ID_FILTER;
        const int check = filterCheck(a.store.settings.categoryMask, i);
        RECT s{r.left + a.scale(4), r.top + a.scale(5), r.left + a.scale(19), r.top + a.scale(20)};
        swatch(dc, s, i, i == 0 || check == BST_CHECKED);
        if (check == BST_INDETERMINATE) {
            const int mid = (s.top + s.bottom) / 2;
            line(dc, s.left + a.scale(3), mid, s.right - a.scale(3), mid, TEXT, a.scale(2));
        } else if (check == BST_CHECKED) {
            COLORREF c = i ? BG : TEXT;
            int x = s.left, y = s.top;
            line(dc, x + a.scale(3), y + a.scale(7), x + a.scale(6), y + a.scale(10), c, a.scale(1));
            line(dc, x + a.scale(6), y + a.scale(10), x + a.scale(12), y + a.scale(4), c, a.scale(1));
        }
    } else if (d.CtlID == ID_DATE_CHIP) {
        fill(dc, r, PANEL);
        r.right -= a.scale(4);
        InflateRect(&r, 0, -a.scale(3));
        pill(dc, r, pressed ? TEXT : ACCENT);
        SelectObject(dc, a.smallFont);
        textDraw(dc, tr::dateChip(), r, ON_ACCENT, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else if (d.CtlID == ID_CLEAR_SEARCH) {
        fill(dc, r, pressed ? SELECTED : PANEL);
        const int x = r.right / 2, y = r.bottom / 2, h = a.scale(4);
        const auto color = pressed || focused ? TEXT : MUTED;
        line(dc, x-h, y-h, x+h+1, y+h+1, color, a.scale(1));
        line(dc, x+h, y-h, x-h-1, y+h+1, color, a.scale(1));
    } else if (d.CtlID == ID_NAME_SORT || d.CtlID == ID_DATE_SORT || d.CtlID == ID_EXTRA_SORT) {
        auto col = d.CtlID == ID_NAME_SORT ? SortColumn::Name :
                   d.CtlID == ID_DATE_SORT ? SortColumn::Modified : a.store.settings.sortColumn;
        r.left += a.scale(8);
        drawHeading(a, dc, r, col);
        if (a.thumbnails()) line(dc, 0, r.bottom - 1, r.right, r.bottom - 1, LINE);
    } else if (d.CtlID == ID_MUTE) {
        icon(dc,
             r,
             a.store.settings.muted ? Icon::Muted : Icon::Speaker,
             a.store.settings.muted ? WARNING_INK : MUTED,
             a.scale(17));
    } else if (d.CtlID == Notepad::Tab || d.CtlID == ID_IMAGE || d.CtlID == ID_CALENDAR || (d.CtlID >= ID_AUDIO && d.CtlID <= ID_SETTINGS)) {
        bool active =
            (d.CtlID == Notepad::Tab && a.notes.open) || (d.CtlID == ID_CALENDAR && a.dates.active()) ||
            (!a.notes.open && ((d.CtlID == ID_IMAGE && a.store.settings.image()) ||
             (d.CtlID == ID_AUDIO && a.store.settings.audio()) || (d.CtlID == ID_VIDEO && a.store.settings.video())));
        fill(dc, r, pressed ? HOVER : active ? SELECTED : SURFACE);
        Icon kind = Icon::Folder;
        auto ink = active ? ACCENT : TEXT;
        switch (d.CtlID) {
        case Notepad::Tab:
            kind = Icon::Notepad;
            break;
        case ID_CALENDAR:
            kind = Icon::Calendar;
            break;
        case ID_AUDIO:
            kind = active ? Icon::Refresh : Icon::Music;
            break;
        case ID_IMAGE:
            kind = active ? Icon::Refresh : Icon::Image;
            break;
        case ID_VIDEO:
            kind = active ? Icon::Refresh : Icon::Video;
            break;
        case ID_SETTINGS:
            kind = Icon::Gear;
            break;
        }
        icon(dc, r, kind, ink, a.scale(17));
    } else if (d.CtlID == ID_PLAY) {
        int x = (r.left + r.right) / 2, y = (r.top + r.bottom) / 2;
        if (a.playback.state == AudioState::Playing) {
            RECT p{x - a.scale(5), y - a.scale(6), x - a.scale(1), y + a.scale(6)};
            fill(dc, p, ACCENT);
            p.left = x + a.scale(2);
            p.right = x + a.scale(6);
            fill(dc, p, ACCENT);
        } else {
            POINT pts[3]{{x - a.scale(4), y - a.scale(7)}, {x + a.scale(7), y}, {x - a.scale(4), y + a.scale(7)}};
            HBRUSH b = CreateSolidBrush(ACCENT);
            auto old = SelectObject(dc, b);
            auto pen = SelectObject(dc, GetStockObject(NULL_PEN));
            Polygon(dc, pts, 3);
            SelectObject(dc, pen);
            SelectObject(dc, old);
            DeleteObject(b);
        }
    }
    if (focused) {
        RECT f = r;
        InflateRect(&f, -1, -1);
        DrawFocusRect(dc, &f);
    }
}
void drawButton(const DRAWITEMSTRUCT& d) {
    bufferedPaint(d.hDC, d.rcItem, [&](HDC memory) {
        auto item = d;
        item.hDC = memory;
        drawButtonContent(item);
    });
}
void paintWaveform(App& a, HDC dc, const RECT& area) {
    fill(dc, area, PANEL);
    const int width = area.right - area.left, middle = (area.top + area.bottom) / 2,
              half = (area.bottom - area.top) / 2 - a.scale(4);
    if (width <= 0 || half <= 0)
        return;
    line(dc, area.left, middle, area.right, middle, LINE);
    const bool matching = a.waveform.path == a.playback.path && !a.playback.path.empty();
    double duration = a.playback.durationSeconds;
    if (matching && a.waveform.durationSeconds > 0)
        duration = a.waveform.durationSeconds;
    const double progress = a.scrubbing ? a.scrubProgress :
                            duration > 0 ? std::clamp(a.playback.positionSeconds / duration, 0.0, 1.0) : 0.0;
    const int playhead = area.left + static_cast<int>(std::round(progress * std::max(0, width - 1)));
    if (matching && !a.waveform.peaks.empty()) {
        const auto& peaks = a.waveform.peaks;
        const float maximum = *std::max_element(peaks.begin(), peaks.end());
        const float displayGain = maximum > 0 ? 1.0f / maximum : 1.0f;
        for (int x = 0; x < width; ++x) {
            size_t first = static_cast<size_t>(x) * peaks.size() / width,
                   last =
                       std::min(peaks.size(), std::max(first + 1, static_cast<size_t>(x + 1) * peaks.size() / width));
            float peak = 0;
            for (size_t i = first; i < last; ++i)
                peak = std::max(peak, peaks[i]);
            const int height =
                std::max(1, static_cast<int>(std::round(std::clamp(peak * displayGain, 0.0f, 1.0f) * half)));
            line(dc,
                 area.left + x,
                 middle - height,
                 area.left + x,
                 middle + height + 1,
                 area.left + x < playhead ? ACCENT : WAVEFORM);
        }
    }
    if (!a.playback.path.empty())
        line(dc, playhead, area.top + a.scale(2), playhead, area.bottom - a.scale(2), TEXT);
}
void paint(App& a, HDC dc) {
    RECT r{};
    GetClientRect(a.window, &r);
    fill(dc, r, BG);
    SelectObject(dc, a.smallFont);
    int w = r.right, h = r.bottom, p = a.scale(10);
    fill(dc, a.pathBox(w), PANEL);
    if (a.notes.open) {
        fill(dc, a.view, PANEL);
        line(dc, 0, a.view.top - 1, w, a.view.top - 1, LINE);
    } else {
        fill(dc, {p, a.scale(38), w - p - a.scale(30), a.scale(62)}, PANEL);
        icon(dc, {p, a.scale(38), p + a.scale(23), a.scale(62)}, Icon::Search, MUTED, a.scale(16));
        line(dc, 0, a.listTop() - a.scale(3), w, a.listTop() - a.scale(3), LINE);
    }
    if (a.transport == Transport::None)
        return;
    line(dc, 0, a.preview.top - a.scale(8), w, a.preview.top - a.scale(8), LINE);
    if (a.transport == Transport::Audio)
        paintWaveform(a, dc, a.preview);
    else if (a.docked)
        fill(dc, a.preview, VIDEO_MATTE);
    RECT now = a.filenameBounds();
    std::wstring name, detail;
    if (!a.notice.empty()) {
        name = a.notice;
        detail = L"";
    } else if (!a.awaiting.empty()) {
        name = std::filesystem::path(a.awaiting).filename().wstring();
        detail = a.jobs.downloading(a.awaiting) ? std::wstring(a.jobs.activityLabel(a.awaiting)) + L"…"
                                               : tr::onlineOnly();
    } else if (a.playback.state == AudioState::Error) {
        name = tr::cannotPlay();
        detail = a.playback.error;
    } else if (!a.playback.path.empty()) {
        name = std::filesystem::path(a.playback.path).filename().wstring();
        const wchar_t* state = tr::stopped();
        switch (a.playback.state) {
        case AudioState::Loading:
            state = tr::opening();
            break;
        case AudioState::Playing:
            state = tr::playing();
            break;
        case AudioState::Paused:
            state = tr::paused();
            break;
        case AudioState::Finished:
            state = tr::finished();
            break;
        default:
            break;
        }
        detail = std::wstring(state) + L"  " + durationText(a.playback.positionSeconds) + L" / " +
                 durationText(a.playback.durationSeconds);
    } else {
        name = a.loading ? tr::openingFolder()
                         : (a.transport == Transport::Video ? tr::selectVideo() : tr::selectAudio());
        detail = tr::transportHelp();
    }
    textDraw(dc, name, now, TEXT);
    RECT status{p + a.scale(34), h - a.scale(69), w - p, h - a.scale(52)};
    textDraw(dc, detail, status, MUTED);
    RECT vol{w - p - a.scale(39), h - a.scale(36), w - p, h - a.scale(12)};
    textDraw(dc,
             std::to_wstring(static_cast<int>(std::round(a.store.settings.volume * 100))) + L"%",
             vol,
             MUTED,
             DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    App* a = app;
    switch (message) {
    case WM_SETCURSOR: {
        POINT pt{};
        GetCursorPos(&pt);
        ScreenToClient(hwnd, &pt);
        RECT client{};
        GetClientRect(hwnd, &client);
        const auto box = a->pathBox(client.right);
        if (LOWORD(lParam) == HTCLIENT && PtInRect(&box, pt)) {
            SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
            return TRUE;
        }
        if (LOWORD(lParam) == HTCLIENT && (a->overFilename(pt) || a->overWave(pt))) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    }
    case WM_CAPTURECHANGED:
        a->scrubbing = false;
        break;
    case WM_MOUSEMOVE:
    case WM_LBUTTONUP:
        if (a->scrubbing) {
            a->scrubWave(GET_X_LPARAM(lParam), message == WM_LBUTTONUP);
            if (message == WM_LBUTTONUP) a->cancelScrub();
            return 0;
        }
        break;
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONDOWN: {
        // The native one-line edit occupies the middle of the painted field.
        // Include its padding in the same click and drag target.
        RECT client{};
        GetClientRect(hwnd, &client);
        const auto box = a->pathBox(client.right);
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (PtInRect(&box, pt)) {
            MapWindowPoints(hwnd, a->path, &pt, 1);
            GetClientRect(a->path, &client);
            return SendMessageW(a->path, message, wParam,
                                MAKELPARAM(std::clamp<LONG>(pt.x, 0, client.right - 1), client.bottom / 2));
        }
        a->closeLocations();
        if (GetFocus() == a->path) SetFocus(a->focusView());
        if (a->overWave({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)})) {
            SetFocus(a->focusView());
            SetCapture(hwnd);
            a->scrubbing = true;
            a->scrubWave(GET_X_LPARAM(lParam), true);
            return 0;
        }
        if (a->overFilename({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)})) {
            a->revealPlaying();
            return 0;
        }
        break;
    }
    case WM_RENAME_FILE:
        a->startRename();
        return 0;
    case WM_REORDER:
        moveColumn(a->store.settings, a->columns, int(wParam), int(lParam));
        a->setColumns();
        a->dirty();
        return 0;
    case WM_BROWSE:
        a->browse();
        return 0;
    case WM_CREATE: {
        a->window = hwnd;
        a->dpi = GetDpiForWindow(hwnd);
        a->bgBrush = CreateSolidBrush(BG);
        a->panelBrush = CreateSolidBrush(PANEL);
        BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
        DwmSetWindowAttribute(hwnd, 35, &BG, sizeof(BG)); // Windows 11 caption
        a->path = CreateWindowExW(0,
                                  L"EDIT",
                                  L"",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                  0,
                                  0,
                                  0,
                                  0,
                                  hwnd,
                                  reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_PATH)),
                                  nullptr,
                                  nullptr);
        SendMessageW(a->path, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(tr::folderPath()));
        SetWindowSubclass(a->path, EditProc, 1, 0);
        a->search = CreateWindowExW(0,
                                    L"EDIT",
                                    L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                    0,
                                    0,
                                    0,
                                    0,
                                    hwnd,
                                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_SEARCH)),
                                    nullptr,
                                    nullptr);
        SetWindowSubclass(a->search, EditProc, 1, 0);
        SendMessageW(a->search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(tr::search()));
        auto button = [&](int id, const wchar_t* name) {
            return CreateWindowW(L"BUTTON",
                                 name,
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                 0,
                                 0,
                                 0,
                                 0,
                                 hwnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                 nullptr,
                                 nullptr);
        };
        a->clearSearch = button(ID_CLEAR_SEARCH, tr::clearSearch());
        a->dateChip = button(ID_DATE_CHIP, tr::dateChip());
        a->extraSort = button(ID_EXTRA_SORT, tr::reverseSort());
        a->calendarButton = button(ID_CALENDAR, tr::filterDates());
        a->mute = button(ID_MUTE, tr::mute());
        a->nameSort = button(ID_NAME_SORT, tr::sortName());
        a->dateSort = button(ID_DATE_SORT, tr::sortDate());
        a->music = button(ID_AUDIO, tr::audio());
        a->movies = button(ID_VIDEO, tr::video());
        a->photos = button(ID_IMAGE, tr::image());
        a->notes.tab = button(Notepad::Tab, tr::notepad());
        a->notes.wrap = button(Notepad::Wrap, tr::wordWrap());
        a->notes.smaller = button(Notepad::Smaller, tr::smallerText());
        a->notes.larger = button(Notepad::Larger, tr::largerText());
        a->notes.clear = button(Notepad::Clear, tr::clear());
        a->notes.open = a->store.settings.notepadOpen;
        a->transport = a->idleTransport();
        a->gear = button(ID_SETTINGS, tr::settings());
        a->imagePopup = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", tr::previewWindow(),
                                         WS_POPUP | SS_NOTIFY, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
        SetWindowSubclass(a->imagePopup, imagePreviewProc, 1, reinterpret_cast<DWORD_PTR>(a));
        a->videoView.create(hwnd, a->player);
        a->videoView.setAlwaysOnTop(a->store.settings.previewAlwaysOnTop);
        a->videoView.sizeChanged = [a] {
            a->positionVideo();
            InvalidateRect(a->grid.window, nullptr, FALSE);
            a->dirty();
        };
        a->videoView.browser = [a] { return a->focusView(); };
        a->videoView.fileMenu = [a](POINT point) { a->videoMenu(point); };
        a->videoView.filePress = [a](HWND owner, POINT point) {
            a->updateAudio();
            if (!a->playback.path.empty()) a->startFilePress(owner, point, a->playback.path, true);
        };
        a->videoView.fileMouse = [a](HWND owner, UINT msg, WPARAM w, LPARAM l) {
            return a->fileMouse(owner, msg, w, l);
        };
        a->pinned = CreateWindowW(L"STATIC",
                                  tr::folderHeaders(),
                                  WS_CHILD | SS_NOTIFY | WS_CLIPSIBLINGS,
                                  0,
                                  0,
                                  1,
                                  1,
                                  hwnd,
                                  reinterpret_cast<HMENU>(static_cast<INT_PTR>(119)),
                                  nullptr,
                                  nullptr);
        SetWindowSubclass(a->pinned, PinnedProc, 1, 0);
        a->grid.create(hwnd, ID_GRID);
        SetWindowSubclass(a->grid.window, GridFileProc, 1, 0);
        a->grid.motionStarted = [a] {
            a->hideResolution();
            a->animations.setScrolling(true);
        };
        a->grid.scrolled = [a] {
            a->hideResolution();
            a->updatePins();
            if (a->frame)
                a->positionVideo();
        };
        a->grid.entry = [a](int row) { return a->entry(row); };
        a->grid.selected = [a] { return a->selected(); };
        a->grid.sectionEnd = [a](int row) {
            const auto* f = a->entry(row);
            return f && !f->directory && f->parent && a->sections.nodes[f->parent].end == row + 1;
        };
        a->grid.click = [a](int row, Grid::Hit hit, POINT point) { a->clickRow(row, hit, point); };
        a->grid.render = [a](HDC dc, int i, const Grid::Tile& tile) { drawTile(*a, dc, i, tile); };
        a->grid.empty = [a](HDC dc, RECT r) { paintEmpty(*a, dc, r); };
        a->list = CreateWindowW(WC_LISTVIEWW,
                                tr::mediaFiles(),
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL |
                                    LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS,
                                0,
                                0,
                                0,
                                0,
                                hwnd,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_LIST)),
                                nullptr,
                                nullptr);
        ListView_SetExtendedListViewStyle(a->list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP);
        if (HWND tip = ListView_GetToolTips(a->list))
            SendMessageW(tip, TTM_ACTIVATE, FALSE, 0);
        ListView_SetBkColor(a->list, PANEL);
        ListView_SetTextBkColor(a->list, PANEL);
        ListView_SetTextColor(a->list, TEXT);
        SetWindowTheme(a->list, L"", L"");
        SetWindowTheme(ListView_GetHeader(a->list), L"", L"");
        SetWindowSubclass(a->list, ListProc, 1, 0);
        SetWindowSubclass(ListView_GetHeader(a->list), HeaderProc, 1, 0);
        for (int i = 0; i < int(kCategoryCount); ++i) {
            std::wstring label = i ? tr::showCategory(tr::colors[i]()) : tr::toggleAllCategories();
            a->filters[i] = CreateWindowW(L"BUTTON",
                                          label.c_str(),
                                          WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                          0,
                                          0,
                                          0,
                                          0,
                                          hwnd,
                                          reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_FILTER + i)),
                                          nullptr,
                                          nullptr);
        }
        a->play = CreateWindowW(L"BUTTON",
                                tr::playPause(),
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                0,
                                0,
                                0,
                                0,
                                hwnd,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_PLAY)),
                                nullptr,
                                nullptr);
        a->volume = CreateWindowW(TRACKBAR_CLASSW,
                                  tr::volume(),
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
                                  0,
                                  0,
                                  0,
                                  0,
                                  hwnd,
                                  reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_VOLUME)),
                                  nullptr,
                                  nullptr);
        SendMessageW(a->volume, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
        SendMessageW(a->volume, TBM_SETPOS, TRUE, static_cast<int>(a->store.settings.volume * 100));
        SendMessageW(a->volume, TBM_SETPAGESIZE, 0, 5);
        SetWindowTheme(a->volume, L"", L"");
        SetWindowSubclass(a->volume, VolumeProc, 1, 0);
        for (HWND child : {a->calendarButton,
                           a->clearSearch,
                           a->dateChip,
                           a->extraSort,
                           a->play,
                           a->mute,
                           a->nameSort,
                           a->dateSort,
                           a->music,
                           a->movies,
                           a->photos,
                           a->notes.tab,
                           a->notes.wrap,
                           a->notes.smaller,
                           a->notes.larger,
                           a->notes.clear,
                           a->gear})
            SetWindowSubclass(child, ButtonProc, 1, 0);
        for (HWND child : a->filters)
            SetWindowSubclass(child, ButtonProc, 1, 0);
        a->tooltip = CreateWindowExW(WS_EX_TOPMOST,
                                     TOOLTIPS_CLASSW,
                                     nullptr,
                                     WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                     CW_USEDEFAULT,
                                     CW_USEDEFAULT,
                                     CW_USEDEFAULT,
                                     CW_USEDEFAULT,
                                     hwnd,
                                     nullptr,
                                     nullptr,
                                     nullptr);
        updateTips(*a, true);
        setFonts(*a);
        a->notes.create(hwnd, a->font, a->store.settings, a->dpi);
        a->scrollbars.attach(a->list, hwnd);
        a->scrollbars.onPaintRows([a](HDC dc, RECT view, int first, int y, int h) {
            drawScrollingRows(*a, dc, view, first, y, h);
        });
        a->scrollbars.onScroll([a] {
            if (!a->thumbnails()) {
                a->refreshFolderRows();
                a->updatePins();
                if (!a->scrollbars.scrolling()) a->layoutHeadings();
            }
        });
        a->setColumns();
        layout(*a);
        a->headerSort();
        DragAcceptFiles(hwnd, TRUE);
        a->worker = std::make_unique<FolderWorker>(hwnd);
        a->audio.setNotify([hwnd] { PostMessageW(hwnd, WM_AUDIO, 0, 0); });
        a->updateVolume();
        a->setLoop(a->store.settings.loopMedia);
        a->audioInit = std::thread([a, hwnd] {
            bool success = a->audio.initialize(a->smokeTest);
            PostMessageW(hwnd, WM_AUDIO_READY, success ? 1 : 0, 0);
        });
        a->ready = true;
        SetTimer(hwnd, TIMER_UI, 33, nullptr);
        if (!a->store.settings.lastFolder.empty()) {
            SetWindowTextW(a->path, a->store.settings.lastFolder.c_str());
            a->load(a->store.settings.lastFolder, false, true);
        }
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto m = reinterpret_cast<MINMAXINFO*>(lParam);
        m->ptMinTrackSize = {a->scale(280), a->scale(360)};
        return 0;
    }
    case WM_ACTIVATE: {
        // An enlarged video can overlap Abser's own settings or calendar.
        // Let those windows appear above it until the browser is active again.
        const HWND next = reinterpret_cast<HWND>(lParam);
        if (LOWORD(wParam) == WA_INACTIVE && next != a->popup.handle()) a->closeLocations();
        const bool toDialog = LOWORD(wParam) == WA_INACTIVE && next && GetWindow(next, GW_OWNER) == hwnd;
        if (a->ready && !a->closing)
            a->videoView.setAlwaysOnTop(a->store.settings.previewAlwaysOnTop && !toDialog);
        break;
    }
    case WM_ACTIVATEAPP:
        if (!wParam) a->hideResolution();
        if (!wParam && a->ready && !a->closing)
            a->videoView.setAlwaysOnTop(a->store.settings.previewAlwaysOnTop);
        if (a->appActive != (wParam != 0)) {
            a->appActive = wParam != 0;
            a->player.setActive(a->appActive && !IsIconic(hwnd));
            if (!a->appActive) a->inactiveSince = GetTickCount64();
            a->lastAnimationTick = 0;
            if (a->ready && !a->closing) a->animationTick();
        }
        if (!wParam) {
            a->clearFilePress();
            a->closeImage();
        }
        if (!wParam && a->ready && !a->closing && a->store.settings.pauseOnBlur) {
            // Auto-pause can freeze the pinned preview, but must not hide it.
            if (a->docked && a->videoView.enlarged() && a->store.settings.previewAlwaysOnTop)
                a->holdPausedDock = true;
            a->pause();
        }
        break;
    case WM_ENTERSIZEMOVE:
        if (a->thumbnails())
            a->grid.startResize();
        break;
    case WM_EXITSIZEMOVE:
        a->grid.endResize();
        break;
    case WM_SIZE:
        a->closeLocations();
        a->player.setActive(a->appActive && wParam != SIZE_MINIMIZED);
        if (a->list && wParam != SIZE_MINIMIZED) {
            layout(*a);
            a->dirty();
        }
        return 0;
    case WM_MOVE:
        a->closeLocations();
        if (a->ready && a->videoView.enlarged() && !IsIconic(hwnd))
            a->positionVideo();
        if (a->ready)
            a->dirty();
        return 0;
    case WM_DPICHANGED: {
        a->popup.close(false);
        a->calendar.close(false);
        a->rememberWidths();
        a->dpi = HIWORD(wParam);
        auto r = reinterpret_cast<RECT*>(lParam);
        SetWindowPos(
            hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        setFonts(*a);
        a->setColumns(true);
        layout(*a);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == Notepad::Editor) {
            if (a->notes.notify(reinterpret_cast<HWND>(lParam), HIWORD(wParam))) a->dirty();
            return 0;
        }
        if (id == ID_RENAME && HIWORD(wParam) == EN_KILLFOCUS) {
            a->finishRename(!a->closing, false);
            return 0;
        }
        if (id == ID_SEARCH && HIWORD(wParam) == EN_CHANGE && a->ready) {
            a->layoutHeadings();
            auto query = foldName(contents(a->search));
            if (query.size() < 2)
                query.clear();
            if (query != a->query) {
                a->query = std::move(query);
                a->rebuild(false, true);
            }
            return 0;
        }
        if (HIWORD(wParam) != BN_CLICKED)
            return 0;
        switch (id) {
        case Notepad::Tab:
            a->toggleNotes();
            return 0;
        case Notepad::Wrap:
            a->toggleWrap();
            SetFocus(a->notes.edit);
            return 0;
        case Notepad::Smaller:
        case Notepad::Larger: {
            auto& size = a->store.settings.noteSize;
            size = std::clamp(size + (id == Notepad::Larger ? 5 : -5), kMinNoteSize, kMaxNoteSize);
            a->notes.setFont(a->font, size, a->dpi);
            SetFocus(a->notes.edit);
            a->dirty();
            return 0;
        }
        case Notepad::Clear:
            a->notes.clearOrUndo();
            a->dirty();
            return 0;
        case ID_DATE_CHIP:
        case ID_CALENDAR:
            a->showCalendar();
            return 0;
        case ID_MUTE:
            a->store.settings.muted = !a->store.settings.muted;
            a->updateVolume();
            SetFocus(a->focusView());
            return 0;
        case ID_CLEAR_SEARCH:
            SetWindowTextW(a->search, L"");
            SetFocus(a->search);
            return 0;
        case ID_EXTRA_SORT:
            a->sortBy(a->store.settings.sortColumn);
            SetFocus(a->focusView());
            return 0;
        case ID_NAME_SORT:
        case ID_DATE_SORT:
            a->sortBy(id == ID_NAME_SORT ? SortColumn::Name : SortColumn::Modified);
            SetFocus(a->focusView());
            return 0;
        case ID_SETTINGS:
            a->showSettings();
            return 0;
        case ID_AUDIO:
        case ID_VIDEO:
        case ID_IMAGE:
            a->switchMode(id == ID_IMAGE ? MediaMode::Image : id == ID_VIDEO ? MediaMode::Video : MediaMode::Audio);
            return 0;
        case ID_PLAY:
            a->togglePlay();
            SetFocus(a->focusView());
            return 0;
        }
        if (id >= ID_FILTER && id < ID_FILTER + int(kCategoryCount)) {
            int i = id - ID_FILTER;
            a->filter.click(a->store.settings, i, GetKeyState(VK_SHIFT) < 0);
            for (auto button : a->filters)
                InvalidateRect(button, nullptr, FALSE);
            a->rebuild(false);
            a->dirty();
            SetFocus(a->focusView());
            return 0;
        }
        return 0;
    }
    case WM_HSCROLL:
        if (reinterpret_cast<HWND>(lParam) == a->volume) {
            a->store.settings.volume = static_cast<float>(SendMessageW(a->volume, TBM_GETPOS, 0, 0)) / 100.f;
            a->store.settings.muted = false;
            a->updateVolume();
            a->dirty();
            RECT changed{};
            GetClientRect(hwnd, &changed);
            changed.top = changed.bottom - a->scale(42);
            InvalidateRect(hwnd, &changed, FALSE);
        }
        return 0;
    case WM_NOTIFY: {
        auto hdr = reinterpret_cast<NMHDR*>(lParam);
        if (hdr->hwndFrom != a->list)
            return 0;
        switch (hdr->code) {
        case LVN_GETDISPINFOW: {
            auto info = reinterpret_cast<NMLVDISPINFOW*>(lParam);
            auto e = a->entry(info->item.iItem);
            int i = info->item.iSubItem;
            if (!e || i < 0 || i >= int(a->columns.size()))
                return 0;
            if (info->item.mask & LVIF_TEXT) {
                std::wstring text;
                switch (a->columns[i]) {
                case SortColumn::Name:
                    text = e->name;
                    break;
                case SortColumn::Category:
                    text = a->categoryLabels[e->category];
                    break;
                case SortColumn::Duration:
                    text = durationText(e->duration);
                    break;
                case SortColumn::Modified:
                    text = modifiedText(e->modified);
                    break;
                case SortColumn::Status:
                    if (const auto* action = a->jobs.activityLabel(e->path))
                        text = action;
                    else
                        text = e->availability == Availability::OnlineOnly ? tr::download() : tr::local();
                    break;
                default:
                    break;
                }
                lstrcpynW(info->item.pszText, text.c_str(), info->item.cchTextMax);
            }
            return 0;
        }
        case LVN_ITEMCHANGED: {
            auto change = reinterpret_cast<NMLISTVIEW*>(lParam);
            if (!a->suppressSelection && (change->uChanged & LVIF_STATE) && (change->uNewState & LVIS_SELECTED) &&
                !(change->uOldState & LVIS_SELECTED))
                a->playRow(change->iItem);
            return 0;
        }
        case LVN_COLUMNCLICK: {
            int i = reinterpret_cast<NMLISTVIEW*>(lParam)->iSubItem;
            if (i < 0 || i >= int(a->columns.size()))
                return 0;
            a->sortBy(a->columns[i]);
            return 0;
        }
        case NM_CUSTOMDRAW: {
            auto cd = reinterpret_cast<NMLVCUSTOMDRAW*>(lParam);
            switch (cd->nmcd.dwDrawStage) {
            case CDDS_PREPAINT:
                return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
            case CDDS_POSTPAINT:
                if (a->visible.empty()) {
                    RECT r{};
                    GetClientRect(a->list, &r);
                    paintEmpty(*a, cd->nmcd.hdc, r);
                }
                return CDRF_DODEFAULT;
            case CDDS_ITEMPREPAINT: {
                const int row = int(cd->nmcd.dwItemSpec);
                if (auto file = a->entry(row); file && file->directory) {
                    RECT r{}, client{};
                    GetClientRect(a->list, &client);
                    ListView_GetItemRect(a->list, row, &r, LVIR_BOUNDS);
                    r.left = 0;
                    r.right = client.right;
                    drawFolder(*a, cd->nmcd.hdc, r, row);
                    return CDRF_SKIPDEFAULT;
                }
                return CDRF_NOTIFYSUBITEMDRAW;
            }
            case CDDS_ITEMPREPAINT | CDDS_SUBITEM: {
                const int row = int(cd->nmcd.dwItemSpec), sub = cd->iSubItem;
                RECT cell{};
                ListView_GetSubItemRect(a->list, row, sub, LVIR_BOUNDS, &cell);
                if (sub == 0) cell.right = cell.left + ListView_GetColumnWidth(a->list, 0);
                drawCell(*a, cd->nmcd.hdc, row, sub, cell);
                return CDRF_SKIPDEFAULT;
            }
            }
            return CDRF_DODEFAULT;
        }
        case LVN_ODFINDITEMW: {
            auto f = reinterpret_cast<NMLVFINDITEMW*>(lParam);
            if (!f->lvfi.psz)
                return -1;
            int start = std::max(0, f->iStart);
            std::wstring prefix = f->lvfi.psz;
            for (size_t offset = 0; offset < a->visible.size(); ++offset) {
                int row = (start + static_cast<int>(offset)) % static_cast<int>(a->visible.size());
                auto e = a->entry(row);
                if (e && _wcsnicmp(e->name.c_str(), prefix.c_str(), prefix.size()) == 0)
                    return row;
            }
            return -1;
        }
        }
        return 0;
    }
    case WM_DRAWITEM:
        drawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
        return TRUE;
    case WM_CTLCOLOREDIT:
        SetTextColor(reinterpret_cast<HDC>(wParam), TEXT);
        SetBkColor(reinterpret_cast<HDC>(wParam), PANEL);
        return reinterpret_cast<LRESULT>(a->panelBrush);
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        SetTextColor(reinterpret_cast<HDC>(wParam), TEXT);
        SetBkColor(reinterpret_cast<HDC>(wParam), BG);
        return reinterpret_cast<LRESULT>(a->bgBrush);
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        bufferedPaint(dc, ps.rcPaint, [&](HDC memory) { paint(*a, memory); });
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        paint(*a, reinterpret_cast<HDC>(wParam));
        return 0;
    case WM_SCAN: {
        std::unique_ptr<ScanMessage> result(reinterpret_cast<ScanMessage*>(lParam));
        if (result->generation != a->generation)
            return 0;
        if (result->section) {
            size_t section = result->section;
            if (section >= a->sections.nodes.size())
                return 0;
            auto& n = a->sections.nodes[section];
            n.loading = false;
            n.error = result->result.error;
            n.loaded = n.error.empty();
            if (n.loaded) {
                for (auto& item : result->result.files) {
                    a->sections.attach(item, section);
                    const auto& view = a->activeView();
                    if (item.directory && view.folder == a->folder && view.expanded.count(item.path)) {
                        auto& child = a->sections.nodes[item.section];
                        child.expanded = child.loading = true;
                        a->worker->expand(item.section, item.path);
                    }
                    if (!item.directory)
                        item.category = a->store.category(item.path);
                    a->files.push_back(std::move(item));
                }
                if (a->store.settings.autoSyncFolder)
                    for (const auto& path : result->result.onlineFiles) a->jobs.download(path);
                if (!a->cloud && result->result.cloud) {
                    a->cloud = true;
                    a->setColumns();
                }
            }
            a->rebuild(true, false, true);
            return 0;
        }
        a->loading = false;
        if (!result->result.error.empty()) {
            a->notice = result->result.error;
            InvalidateRect(hwnd, nullptr, FALSE);
            InvalidateRect(a->browser(), nullptr, FALSE);
            return 0;
        }
        a->suppressSelection = true;
        ListView_SetItemState(a->list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        a->visible.clear();
        a->suppressSelection = false;
        if (a->folder != result->result.folder) {
            a->previous.clear();
            a->current.clear();
            ListView_Scroll(a->list, -GetScrollPos(a->list, SB_HORZ), 0);
        }
        a->folder = result->result.folder;
        a->viewReady = true;
        a->store.settings.remember(a->folder);
        a->store.settings.visit(a->folder);
        a->refreshLabels();
        a->updateBookmark();
        // The user may already be entering the next location while the
        // background scan finishes. Keep newer text and keyboard focus.
        if (contents(a->path) == a->addressAtScanStart) {
            SetWindowTextW(a->path, a->folder.c_str());
            SendMessageW(a->path, EM_SETSEL, a->folder.size(), a->folder.size());
        }
        a->cloud = result->result.cloud;
        a->files = std::move(result->result.files);
        a->sections = std::move(result->sections);
        for (auto& file : a->files) {
            if (!file.directory)
                file.category = a->store.category(file.path);
        }
        a->jobs.clearImages();
        if (a->store.settings.autoSyncFolder)
            for (const auto& path : result->result.onlineFiles) a->jobs.download(path);
        a->setColumns();
        a->rebuild(true, true, a->refreshAnchor.index >= 0);
        a->restoreAnchor(a->refreshAnchor);
        a->refreshAnchor = {};
        a->savedSelection.clear();
        if (!a->revealAfterScan.empty()) {
            const bool reveal = a->revealAfterScan == a->playback.path;
            a->revealAfterScan.clear();
            if (reveal && !a->notes.open) a->revealPlaying();
        }
        std::wstring title = L"Abser  ·  " + std::filesystem::path(a->folder).filename().wstring();
        SetWindowTextW(hwnd, title.c_str());
        a->dirty();
        if (!a->notes.open && !a->popup.handle() && GetFocus() != a->search && GetFocus() != a->path && GetActiveWindow() == hwnd)
            SetFocus(a->focusView());
        return 0;
    }
    case WM_DURATION: {
        std::unique_ptr<DurationMessage> result(reinterpret_cast<DurationMessage*>(lParam));
        if (result->generation != a->generation)
            return 0;
        for (const auto& value : result->values) {
            auto found = a->fileIndex.find(value.first);
            if (found != a->fileIndex.end() && value.second >= 0)
                a->setDuration(found->second, value.second);
        }
        return 0;
    }
    case WM_AUDIO:
        if (a->transport == Transport::Audio)
            a->updateAudio();
        return 0;
    case WM_QUERY_AUDIO:
        if (!a->smokeTest)
            return 0;
        if (wParam == 1)
            return a->grid.columns();
        if (wParam == 2)
            return a->grid.centerIndex();
        if (wParam == 3)
            return a->frame;
        if (wParam == 4) {
            auto row = a->entry(static_cast<int>(lParam));
            return row && a->jobs.image(row->path) != nullptr;
        }
        if (wParam == 15)
            return a->pins.empty() ? -1 : a->pins.back().row;
        if (wParam == 16)
            return a->pinnedHeight;
        if (wParam == 17)
            return a->launchedPid;
        if (wParam == 18)
            return static_cast<LRESULT>(std::lround(a->audio.snapshot().positionSeconds * 1000));
        if (wParam == 19)
            return lParam >= 0 && lParam < int(a->columns.size()) ? int(a->columns[lParam]) : -1;
        if (wParam == 23) return IsWindowVisible(a->imagePopup);
        if (wParam == 41) return a->viewportRows().first;
        if (wParam == 42) return a->viewportRows().second;
        if (wParam == 44) return a->store.settings.japanese;
        if (wParam == 47) return int(a->store.settings.showDate) | (int(a->store.settings.showResolution) << 1);
        if (wParam == 48) {
            const auto* file = a->entry(int(lParam));
            return file ? MAKELONG(file->pixels.width, file->pixels.height) : 0;
        }
        if (wParam == 49 && a->thumbnails()) {
            const auto r = a->resolutionRect(int(lParam));
            return MAKELONG((r.left + r.right) / 2, (r.top + r.bottom) / 2);
        }
        if (wParam == 50) return !a->resolutionText.empty() && IsWindowVisible(a->tooltip);
        if (wParam == 45) return static_cast<LRESULT>(a->generation);
        if (wParam == 46) return static_cast<LRESULT>(a->cacheGeneration);
        if (wParam == 43) return LRESULT(std::lround(1000 * a->scrollbars.topRow()));
        if (wParam == 24) {
            const auto* file = a->entry(int(lParam));
            return file && a->jobs.skippedReason(file->path);
        }
        if (wParam == 25) {
            const auto* file = a->entry(int(lParam));
            return file ? static_cast<LRESULT>(file->sizeBytes) : -1;
        }
        if (wParam == 31) return a->store.settings.animatedThumbnails;
        if (wParam == 34) return a->animations.extracting();
        if (wParam == 35) return a->animations.paused();
        if (wParam == 36) return a->store.settings.thumbnailDelay;
        if (wParam == 37) return a->store.settings.pauseThumbnails;
        if (wParam == 38) return a->store.settings.videoAtBottom;
        if (wParam == 39) return a->store.settings.clickToPause;
        if (wParam == 40) return a->store.settings.loopMedia;
        if (wParam == 33) {
            const auto* file = a->entry(int(lParam));
            return file && a->store.settings.animatedThumbnails &&
                   a->animations.image({file->path, file->sizeBytes, file->modified}) != nullptr;
        }
        if (wParam == 32) return a->thumbnails() && lParam >= 0 && lParam < int(a->visible.size()) ? a->grid.itemTop(int(lParam)) : -1;
        if (wParam == 30) {
            const auto* file = a->entry(int(lParam));
            return file && file->duration >= 0 ? static_cast<LRESULT>(std::lround(file->duration * 1000)) : -1;
        }
        if (wParam == 26) return static_cast<int>(a->store.settings.previewLimit);
        if (wParam == 27) return a->store.settings.autoSyncFolder;
        if (wParam == 28) return a->store.settings.pauseOnBlur;
        if (wParam == 29) return a->store.settings.savedIndex(a->folder) >= 0;
        if (wParam == 22)
            return a->store.settings.retrieveThumbnails;
        if (wParam == 20)
            return (int(a->store.settings.sortColumn) + 1) * (a->store.settings.ascending ? 1 : -1);
        if (wParam == 21)
            return a->entry(int(lParam)) ? a->entry(int(lParam))->category : -1;
        if (wParam == 14)
            return a->loading;
        if (wParam == 12)
            return a->store.settings.muted;
        if (wParam == 13)
            return a->videoView.enlarged();
        if (wParam == 8)
            return a->docked;
        if (wParam == 9)
            return static_cast<LRESULT>(std::lround(a->player.snapshot().positionSeconds * 1000));
        if (wParam == 10)
            return a->store.settings.previewMaxSize;
        if (wParam == 11 && lParam >= 0 && lParam < int(kCategoryCount)) {
            wchar_t text[512]{};
            TOOLINFOW ti{sizeof(ti)};
            ti.uFlags = TTF_IDISHWND;
            ti.hwnd = hwnd;
            ti.uId = reinterpret_cast<UINT_PTR>(a->filters[lParam]);
            ti.lpszText = text;
            SendMessageW(a->tooltip, TTM_GETTEXTW, 512, reinterpret_cast<LPARAM>(&ti));
            return text[0] && (lParam ? a->categoryLabels[lParam] == text : std::wstring(text) == tr::allCategoriesTip());
        }
        if (wParam == 5)
            return a->store.settings.categoryMask;
        if (wParam == 6) {
            auto file = a->entry(static_cast<int>(lParam));
            return file && file->availability == Availability::OnlineOnly;
        }
        if (wParam == 7)
            return !a->awaiting.empty() && !a->jobs.busy() && !a->autoPlayWhenReady;
        return static_cast<LRESULT>(a->transport == Transport::Video ? a->player.snapshot().state
                                    : a->audioStarting        ? a->playback.state
                                                              : a->audio.snapshot().state) +
               1;
    case WM_AUDIO_READY:
        if (a->audioInit.joinable())
            a->audioInit.join();
        a->audioStarting = false;
        a->audioReady = wParam != 0;
        if (a->audioReady && !a->queuedPlay.empty() && a->transport == Transport::Audio) {
            a->audio.play(a->queuedPlay);
            if (a->queuedPaused)
                a->audio.pause();
        }
        a->queuedPlay.clear();
        a->queuedPaused = false;
        a->updateAudio();
        return 0;
    case WM_TIMER:
        if (a->closing) return 0;
        if (wParam == TIMER_SAVE) {
            KillTimer(hwnd, TIMER_SAVE);
            a->save();
        } else if (wParam == TIMER_CHECK)
            a->updateBookmark();
        else if (wParam == TIMER_UI) {
            a->updateAudio();
            a->jobsTick();
            a->animationTick();
            if ((a->durationSortDirty || a->captionLayoutDirty) && !a->filePress.owner && !a->externalDrag && !a->scrolling()) {
                const bool sort = a->durationSortDirty;
                a->durationSortDirty = a->captionLayoutDirty = false;
                const auto anchor = a->captureAnchor();
                a->rebuild(sort, false, true, !sort);
                a->restoreAnchor(anchor);
            }
        }
        return 0;
    case WM_DROPFILES: {
        HDROP drop = reinterpret_cast<HDROP>(wParam);
        if (a->externalDrag) {
            DragFinish(drop);
            return 0;
        }
        wchar_t path[32768];
        if (DragQueryFileW(drop, 0, path, 32768)) {
            std::filesystem::path value(path);
            std::error_code ec;
            if (!std::filesystem::is_directory(value, ec))
                value = value.parent_path();
            SetWindowTextW(a->path, value.c_str());
            a->load(value.wstring());
        }
        DragFinish(drop);
        return 0;
    }
    case WM_CLOSE:
        if (a->closing) return 0;
        if (a->externalDrag) {
            a->closeAfterDrag = true;
            if (HWND capture = GetCapture()) PostMessageW(capture, WM_CANCELMODE, 0, 0);
            return 0;
        }
        a->closing = true;
        a->animations.cancel();
        a->jobs.requestStop();
        a->popup.close(false);
        a->calendar.close(false);
        a->save();
        a->player.stop();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY: {
        a->closing = true;
        KillTimer(hwnd, TIMER_CHECK);
        KillTimer(hwnd, TIMER_UI);
        KillTimer(hwnd, TIMER_SAVE);
        if (a->audioInit.joinable())
            a->audioInit.join();
        a->audio.setNotify({});
        a->audio.shutdown();
        a->worker.reset();
        MSG queued{};
        while (PeekMessageW(&queued, hwnd, WM_SCAN, WM_DURATION, PM_REMOVE)) {
            if (queued.message == WM_SCAN)
                delete reinterpret_cast<ScanMessage*>(queued.lParam);
            else if (queued.message == WM_DURATION)
                delete reinterpret_cast<DurationMessage*>(queued.lParam);
        }
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(OleInitialize(nullptr)))
        return 1;
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&common);
    Gdiplus::GdiplusStartupInput init;
    ULONG_PTR graphics = 0;
    if (Gdiplus::GdiplusStartup(&graphics, &init, nullptr) != Gdiplus::Ok) {
        OleUninitialize();
        return 1;
    }
    // App owns the thumbnail threads and Media Foundation state. Destroy
    // them before shutting down GDI+ and the UI thread's COM apartment.
    struct PlatformCleanup {
        ULONG_PTR graphics;
        ~PlatformCleanup() {
            Gdiplus::GdiplusShutdown(graphics);
            OleUninitialize();
        }
    } cleanup{graphics};
    App application;
    app = &application;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring startupFolder;
    if (argv && argc >= 3 && std::wstring(argv[1]) == L"--smoke-test-data") {
        application.smokeTest = true;
        application.store = MetadataStore(std::filesystem::path(argv[2]));
        if (argc >= 4)
            startupFolder = argv[3];
    } else if (argv && argc > 1)
        startupFolder = argv[1];
    bool newWindow = startupFolder == L"--new-window";
    if (newWindow)
        startupFolder.clear();
    if (argv)
        LocalFree(argv);
    std::wstring error;
    application.store.load(&error);
    if (!startupFolder.empty()) application.store.settings.notepadOpen = false;
    tr::japanese = application.store.settings.japanese;
    application.jobs.setCacheFolder(application.cacheDirectory());
    application.animations.setCacheFolder(application.cacheDirectory());
    if (!error.empty())
        application.notice = error;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"AbserWindow";
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    if (!wc.hIcon)
        wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    RegisterClassExW(&wc);
    auto& s = application.store.settings;
    UINT dpi = GetDpiForSystem();
    RECT r{
        s.windowX, s.windowY, s.windowX + MulDiv(s.windowWidth, dpi, 96), s.windowY + MulDiv(s.windowHeight, dpi, 96)};
    HMONITOR monitor = MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    int width = std::min(r.right - r.left, info.rcWork.right - info.rcWork.left),
        height = std::min(r.bottom - r.top, info.rcWork.bottom - info.rcWork.top);
    int x = std::clamp(
            static_cast<int>(r.left), static_cast<int>(info.rcWork.left), static_cast<int>(info.rcWork.right) - width),
        y = std::clamp(
            static_cast<int>(r.top), static_cast<int>(info.rcWork.top), static_cast<int>(info.rcWork.bottom) - height);
    if (newWindow) {
        const int step = MulDiv(30, dpi, 96);
        x = std::clamp<int>(
            x + width + step <= info.rcWork.right ? x + step : x - step, info.rcWork.left, info.rcWork.right - width);
        y = std::clamp<int>(y + height + step <= info.rcWork.bottom ? y + step : y - step,
                            info.rcWork.top,
                            info.rcWork.bottom - height);
    }
    HWND window = CreateWindowExW(0,
                                  wc.lpszClassName,
                                  L"Abser",
                                  WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                  x,
                                  y,
                                  width,
                                  height,
                                  nullptr,
                                  nullptr,
                                  instance,
                                  nullptr);
    if (!window) return 1;
    // An optional command-line folder opens directly without changing audio files.
    if (!startupFolder.empty())
        application.load(startupFolder);
    ShowWindow(window, show);
    UpdateWindow(window);
    SetFocus(application.focusView());
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        auto& a = application;
        // The path retains keyboard focus until Down enters the menu.
        if (a.popup.attachedTo(a.path) && a.popup.locationKey(msg)) continue;
        if (a.renameEdit && msg.hwnd == a.renameEdit) {
            if (msg.message == WM_KEYDOWN && (msg.wParam == VK_ESCAPE || msg.wParam == VK_RETURN))
                a.finishRename(msg.wParam == VK_RETURN, true);
            else if (msg.message == WM_KEYDOWN && msg.wParam == 'A' && GetKeyState(VK_CONTROL) < 0)
                SendMessageW(a.renameEdit, EM_SETSEL, 0, -1);
            else {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == 'N' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            if (!(msg.lParam & (1L << 30)))
                a.newInstance();
            continue;
        }
        if ((a.popup.handle() && (msg.hwnd == a.popup.handle() || IsChild(a.popup.handle(), msg.hwnd))) ||
            (a.calendar.handle() && (msg.hwnd == a.calendar.handle() || IsChild(a.calendar.handle(), msg.hwnd)))) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }
        if (msg.message == WM_KEYDOWN) {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            HWND focus = GetFocus();
            if (msg.wParam == VK_ESCAPE && a.filePress.owner) {
                a.clearFilePress();
                continue;
            }
            if (a.notes.open && focus != a.path) {
                if (focus == a.notes.edit && !(ctrl && (msg.wParam == 'O' || msg.wParam == 'L'))) {
                    if (msg.wParam == VK_ESCAPE) SetFocus(a.notes.tab);
                    else if (ctrl && msg.wParam == 'A') SendMessageW(focus, EM_SETSEL, 0, -1);
                    // The native EDIT can handle keyboard paste internally, bypassing WM_PASTE.
                    else if ((ctrl && msg.wParam == 'V' && GetKeyState(VK_MENU) >= 0) ||
                             (msg.wParam == VK_INSERT && GetKeyState(VK_SHIFT) < 0 && !ctrl))
                        SendMessageW(focus, WM_PASTE, 0, 0);
                    else {
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                    continue;
                }
                if (msg.wParam == VK_F5 || (ctrl && (msg.wParam == 'R' || msg.wParam == 'F'))) continue;
            }
            if (msg.wParam == VK_F5 && (ctrl || (GetKeyState(VK_SHIFT) & 0x8000))) {
                if (!(msg.lParam & (1L << 30))) a.clearFolderCache();
                continue;
            }
            if (msg.wParam == VK_F5 || (ctrl && msg.wParam == 'R')) {
                a.refreshFolder();
                continue;
            }
            if (ctrl && msg.wParam == 'D') {
                if (!(msg.lParam & (1L << 30)) && !a.folder.empty() && !a.loading &&
                    a.store.settings.savedIndex(a.folder) < 0) a.bookmarkClick();
                continue;
            }
            if (ctrl && (msg.wParam == 'O' || msg.wParam == 'L' || msg.wParam == 'F')) {
                if (msg.wParam == 'O')
                    a.browse();
                else {
                    if (msg.wParam == 'F' && a.notes.open) continue;
                    HWND edit = msg.wParam == 'L' ? a.path : a.search;
                    SetFocus(edit);
                    SendMessageW(edit, EM_SETSEL, 0, -1);
                    if (edit == a.path) a.showLocations();
                }
                continue;
            }
            if (focus == a.path || focus == a.search) {
                if (focus == a.path && msg.wParam == VK_DOWN) {
                    a.showLocations();
                    a.popup.focusFirst();
                    continue;
                }
                if (msg.wParam == VK_RETURN) {
                    if (focus == a.path) {
                        a.closeLocations();
                        a.load(contents(a.path));
                    }
                    SetFocus(a.focusView());
                    continue;
                }
                if (msg.wParam == VK_ESCAPE) {
                    if (focus == a.path && a.popup.attachedTo(a.path)) {
                        a.closeLocations();
                        continue;
                    }
                    SetWindowTextW(focus, focus == a.path ? a.folder.c_str() : L"");
                    SetFocus(a.focusView());
                    continue;
                }
                if (ctrl && msg.wParam == 'A') {
                    SendMessageW(focus, EM_SETSEL, 0, -1);
                    continue;
                }
                if (focus == a.search && (msg.wParam == VK_UP || msg.wParam == VK_DOWN)) {
                    a.navigate(msg.wParam == VK_UP ? -1 : 1);
                    continue;
                }
            } else {
                if (msg.wParam == VK_ESCAPE && !a.enlargedImage.empty()) {
                    a.closeImage();
                    continue;
                }
                const bool firstPress = !(msg.lParam & (1L << 30));
                if (!ctrl && GetKeyState(VK_MENU) >= 0 && msg.wParam == '4') {
                    if (firstPress) a.toggleNotes();
                    continue;
                }
                if (!a.notes.open && !ctrl && (msg.wParam == 'N' || msg.wParam == 'D')) {
                    if (firstPress) a.sortBy(msg.wParam == 'N' ? SortColumn::Name : SortColumn::Modified);
                    continue;
                }
                if (!ctrl && GetKeyState(VK_MENU) >= 0 && (msg.wParam >= '1' && msg.wParam <= '3')) {
                    const auto mode = static_cast<MediaMode>(msg.wParam - '1');
                    if (firstPress && (a.notes.open || a.store.settings.mode != mode)) a.switchMode(mode);
                    continue;
                }
                if (!ctrl && GetKeyState(VK_MENU) >= 0 && (msg.wParam == 'M' || msg.wParam == 'L')) {
                    if (firstPress && msg.wParam == 'M') SendMessageW(a.mute, BM_CLICK, 0, 0);
                    if (firstPress && msg.wParam == 'L') {
                        a.setLoop(!a.store.settings.loopMedia);
                        a.dirty();
                    }
                    continue;
                }
                if (a.notes.open) {
                    if (msg.wParam == VK_ESCAPE) {
                        a.toggleNotes();
                        continue;
                    }
                    if (!IsDialogMessageW(window, &msg)) {
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                    continue;
                }
                if (!ctrl && GetKeyState(VK_MENU) >= 0 && msg.wParam == 'A') {
                    if (firstPress) a.setAnimatedThumbnails(!a.store.settings.animatedThumbnails);
                    continue;
                }
                if (!ctrl && msg.wParam == 'P') {
                    if (firstPress) {
                        a.store.settings.pauseOnBlur = !a.store.settings.pauseOnBlur;
                        a.dirty();
                    }
                    continue;
                }
                if (!ctrl && GetKeyState(VK_MENU) >= 0 && msg.wParam == 'B') {
                    if (firstPress && !a.store.settings.audio()) {
                        a.setBrowsing(!a.store.settings.grid);
                        SetFocus(a.browser());
                    }
                    continue;
                }
                if (ctrl && msg.wParam == 'C') {
                    if (firstPress) {
                        const auto* file = a.entry(a.selected());
                        if (file && !file->directory) a.copyItem(file->path);
                    }
                    continue;
                }
                if (!ctrl && msg.wParam == 'C') {
                    if (firstPress)
                        a.toggleCategories();
                    continue;
                }
                if (!ctrl && (a.frame || a.store.settings.image()) &&
                    (msg.wParam == VK_OEM_PLUS || msg.wParam == VK_OEM_MINUS ||
                     msg.wParam == VK_ADD || msg.wParam == VK_SUBTRACT)) {
                    if (firstPress && a.frame)
                        a.videoView.toggle();
                    else if (firstPress && a.store.settings.image()) {
                        if (!a.enlargedImage.empty()) a.closeImage();
                        else if (const auto* f = a.entry(a.selected()); f && !f->directory) {
                            a.enlargedImage = f->path;
                            a.priority(true);
                            a.positionImage();
                        }
                    }
                    continue;
                }
                if (msg.wParam == VK_SPACE &&
                    (focus == a.browser() || focus == window || focus == a.play || focus == a.volume)) {
                    a.togglePlay();
                    continue;
                }
                if (focus == a.browser()) {
                    if (msg.wParam == VK_BACK) continue;
                    if (msg.wParam == VK_RETURN) {
                        auto item = a.entry(a.selected());
                        if (item && item->directory)
                            a.toggleFolder(a.selected());
                        continue;
                    }
                    const int step = a.thumbnails() ? a.grid.columns() : 1;
                    if (msg.wParam == VK_UP || msg.wParam == VK_DOWN) {
                        if (a.thumbnails()) {
                            int next = a.grid.verticalTarget(a.selected(), msg.wParam == VK_UP ? -1 : 1);
                            a.selectRow(next);
                            a.ensureRow(next);
                        } else
                            a.navigate(msg.wParam == VK_UP ? -step : step);
                        continue;
                    }
                    if (a.thumbnails()) {
                        if (msg.wParam == VK_LEFT || msg.wParam == VK_RIGHT) {
                            a.navigate(msg.wParam == VK_LEFT ? -1 : 1);
                            continue;
                        }
                        if (msg.wParam == VK_HOME || msg.wParam == VK_END) {
                            int row = msg.wParam == VK_HOME ? 0 : int(a.visible.size()) - 1;
                            a.selectRow(row);
                            a.ensureRow(row);
                            continue;
                        }
                        if (msg.wParam == VK_PRIOR || msg.wParam == VK_NEXT) {
                            auto range = a.grid.range();
                            int page = std::max(step, range.second - range.first - step);
                            a.navigate(msg.wParam == VK_PRIOR ? -page : page);
                            continue;
                        }
                    }
                    if (msg.wParam == VK_ESCAPE) {
                        a.stop();
                        continue;
                    }
                }
            }
        }
        if (!IsDialogMessageW(window, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (application.rowImages)
        ImageList_Destroy(application.rowImages);
    if (application.font)
        DeleteObject(application.font);
    if (application.smallFont)
        DeleteObject(application.smallFont);
    if (application.bgBrush)
        DeleteObject(application.bgBrush);
    if (application.panelBrush)
        DeleteObject(application.panelBrush);
    return static_cast<int>(msg.wParam);
}
