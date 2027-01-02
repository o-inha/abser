#include "localization.h"
#include "catalog.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <codecvt>
#include <cstdlib>
#include <cwctype>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <sstream>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include "cloud.h"
#endif

namespace abser {
size_t noteLength(std::wstring_view text) {
    size_t count = 0;
    wchar_t previous = 0;
    for (wchar_t c : text) {
        const bool crlf = previous == L'\r' && c == L'\n';
        const bool pair = previous >= 0xd800 && previous <= 0xdbff && c >= 0xdc00 && c <= 0xdfff;
        if (!crlf && !pair) ++count;
        previous = c;
    }
    return count;
}

namespace {

std::string utf8(const std::wstring& value) {
#ifdef _WIN32
    if (value.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
                                     static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (!n) throw std::runtime_error("Invalid Unicode path");
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
                        static_cast<int>(value.size()), out.data(), n, nullptr, nullptr);
    return out;
#else
    return std::wstring_convert<std::codecvt_utf8<wchar_t>>{}.to_bytes(value);
#endif
}

std::wstring wide(const std::string& value) {
#ifdef _WIN32
    if (value.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                     static_cast<int>(value.size()), nullptr, 0);
    if (!n) throw std::runtime_error("Invalid UTF-8 metadata");
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                       static_cast<int>(value.size()), out.data(), n);
    return out;
#else
    return std::wstring_convert<std::codecvt_utf8<wchar_t>>{}.from_bytes(value);
#endif
}

std::filesystem::path pathFromWide(const std::wstring& value) {
#ifdef _WIN32
    return std::filesystem::path(value);
#else
    return std::filesystem::u8path(utf8(value));
#endif
}

std::wstring pathToWide(const std::filesystem::path& value) {
#ifdef _WIN32
    return value.wstring();
#else
    return wide(value.u8string());
#endif
}

std::wstring lowercase(std::wstring value) {
#ifdef _WIN32
    if (!value.empty()) {
        const int size = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
                                      value.data(), static_cast<int>(value.size()), nullptr, 0,
                                      nullptr, nullptr, 0);
        if (size > 0) {
            std::wstring lower(size, L'\0');
            LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, value.data(),
                          static_cast<int>(value.size()), lower.data(), size, nullptr, nullptr, 0);
            return lower;
        }
    }
#endif
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(std::towlower(c));
    });
    return value;
}

std::wstring trim(std::wstring value) {
    auto first = value.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return {};
    return value.substr(first, value.find_last_not_of(L" \t\r\n") - first + 1);
}

std::wstring expandEnvironment(std::wstring input) {
#ifdef _WIN32
    const DWORD size = ExpandEnvironmentStringsW(input.c_str(), nullptr, 0);
    if (size && size < 1024 * 1024) {
        std::wstring expanded(size, L'\0');
        if (ExpandEnvironmentStringsW(input.c_str(), expanded.data(), size)) {
            expanded.resize(size - 1);
            return expanded;
        }
    }
#else
    size_t start = 0;
    while ((start = input.find(L'%', start)) != std::wstring::npos) {
        const size_t end = input.find(L'%', start + 1);
        if (end == std::wstring::npos) break;
        const std::string name = utf8(input.substr(start + 1, end - start - 1));
        if (const char* value = std::getenv(name.c_str())) {
            const std::wstring replacement = wide(value);
            input.replace(start, end - start + 1, replacement);
            start += replacement.size();
        } else start = end + 1;
    }
#endif
    return input;
}

std::wstring categoryKey(const std::wstring& path) {
    std::wstring normalized = normalizeDirectoryInput(path);
#ifdef _WIN32
    // Extended-length and ordinary spellings name the same file.
    if (normalized.compare(0, 8, L"\\\\?\\UNC\\") == 0)
        normalized = L"\\\\" + normalized.substr(8);
    else if (normalized.compare(0, 4, L"\\\\?\\") == 0)
        normalized.erase(0, 4);
    return lowercase(std::move(normalized));
#else
    return normalized;
#endif
}

std::filesystem::path defaultMetadataFile() {
#ifdef _WIN32
    PWSTR local = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &local))) {
        std::filesystem::path result = std::filesystem::path(local) / L"Abser" / L"metadata.txt";
        CoTaskMemFree(local);
        return result;
    }
    throw std::runtime_error("Windows could not locate Local AppData");
#else
    if (const char* config = std::getenv("XDG_CONFIG_HOME"))
        return std::filesystem::u8path(config) / "Abser" / "metadata.txt";
    if (const char* home = std::getenv("HOME"))
        return std::filesystem::u8path(home) / ".config" / "Abser" / "metadata.txt";
    return std::filesystem::temp_directory_path() / "Abser" / "metadata.txt";
#endif
}

void setError(std::wstring* error, const wchar_t* value) {
    if (error) *error = value;
}

bool onlyWhitespace(std::istringstream& line) {
    line >> std::ws;
    return line.eof();
}

template<class T> bool readNumber(std::istringstream& line, T& value) {
    T result{};
    if (!(line >> result) || !onlyWhitespace(line)) return false;
    value = result;
    return true;
}

constexpr std::pair<const char*, bool Settings::*> toggles[] = {
                                                                {"japanese", &Settings::japanese},
                                                                {"wordWrap", &Settings::wordWrap},
                                                                {"showFolders", &Settings::showFolders},
                                                                {"separatePaths", &Settings::separatePaths},
                                                                {"muted", &Settings::muted},
                                                                {"alignNameRight", &Settings::alignNameRight},
                                                                {"alignDateRight", &Settings::alignDateRight},
                                                                {"pauseOnBlur", &Settings::pauseOnBlur},
                                                                {"grid", &Settings::grid},
                                                                {"autoSyncFolder", &Settings::autoSyncFolder},
                                                                {"retrieveThumbnails", &Settings::retrieveThumbnails},
                                                                {"animatedThumbnails", &Settings::animatedThumbnails},
                                                                {"pauseThumbnails", &Settings::pauseThumbnails},
                                                                {"previewAlwaysOnTop", &Settings::previewAlwaysOnTop},
                                                                {"videoAtBottom", &Settings::videoAtBottom},
                                                                {"clickToPause", &Settings::clickToPause},
                                                                {"loopMedia", &Settings::loopMedia},
                                                                {"showDate", &Settings::showDate},
                                                                {"showResolution", &Settings::showResolution},
                                                                {"truncate", &Settings::truncate}};

void readSetting(std::istringstream& line, Settings& settings) {
    std::string name;
    if (!(line >> name)) return;
    int n = 0;
    if (name == "browserView") {
        std::string folder, selected, anchor;
        int index, offset, tiles, horizontal;
        if ((line >> n >> std::quoted(folder) >> std::quoted(selected) >> std::quoted(anchor) >>
             index >> offset >> tiles >> horizontal) && onlyWhitespace(line) && n >= 0 &&
            n < int(settings.views.size()) && !folder.empty() && index >= -1 && offset >= -100000 &&
            offset <= 100000 && (tiles == 0 || tiles == 1) && horizontal >= 0 && horizontal <= 1000000)
            settings.views[n] = {wide(folder), wide(selected), {wide(anchor), index, offset, tiles != 0, horizontal}, {}};
    } else if (name == "expanded") {
        std::string path;
        if ((line >> n >> std::quoted(path)) && onlyWhitespace(line) && n >= 0 &&
            n < int(settings.views.size()) && !settings.views[n].folder.empty() && !path.empty())
            settings.views[n].expanded.insert(wide(path));
    } else if (name == "notepadOpen") {
        if (readNumber(line, n) && (n == 0 || n == 1)) settings.notepadOpen = n != 0;
    } else if (name == "noteSize") {
        if (readNumber(line, n)) settings.noteSize = std::clamp(n, kMinNoteSize, kMaxNoteSize);
    } else if (name == "noteView") {
        NoteView v;
        if ((line >> v.firstChar >> v.left >> v.start >> v.end) && onlyWhitespace(line) &&
            v.firstChar >= 0 && v.firstChar <= kMaxNoteUnits && v.left >= 0 && v.left <= 10000000 &&
            v.start >= 0 && v.start <= v.end && v.end <= kMaxNoteUnits)
            settings.noteView = v;
    } else if (name == "note") {
        // One quoted value per hard line. Note text cannot introduce metadata records.
        std::string part;
        std::wstring note;
        bool first = true;
        while (line >> std::quoted(part)) {
            if (!first) note += L"\r\n";
            first = false;
            note += wide(part);
            if (note.size() > kMaxNoteUnits) return;
        }
        if (line.eof() && noteFits(note) && note.find(L'\0') == note.npos) settings.note = std::move(note);
    } else if (name == "saved" || name == "recent") {
        std::string p;
        if ((line >> std::quoted(p)) && onlyWhitespace(line) && !p.empty()) {
            auto& paths = name == "saved" ? settings.saved : settings.recent;
            if (name == "saved" || paths.size() < 10) paths.push_back(wide(p));
        }
    } else if (name == "columnOrder") {
        auto order = settings.columnOrder;
        unsigned mask = 0;
        for (auto& col : order) {
            if (!(line >> n) || n < 0 || n >= int(order.size()) || (mask & (1u << n))) return;
            mask |= 1u << n;
            col = static_cast<SortColumn>(n);
        }
        if (onlyWhitespace(line)) settings.columnOrder = order;
    } else if (name == "columns") {
        if (readNumber(line, n) && n >= 0 && n <= 127)
            settings.columns = (n & 63) | 2;
    } else if (name == "mode" || name == "video") {
        // Releases before 0.7 stored the selected mode as a video flag.
        if (readNumber(line, n) && n >= 0 && n <= (name == "mode" ? 2 : 1))
            settings.mode = static_cast<MediaMode>(n);
    } else if (name == "audioFolder" || name == "videoFolder" || name == "imageFolder") {
        std::string path;
        if ((line >> std::quoted(path)) && onlyWhitespace(line))
            (name == "imageFolder"   ? settings.imageFolder
             : name == "audioFolder" ? settings.audioFolder
                                     : settings.videoFolder) = wide(path);
    } else if (name == "perRow") {
        if (readNumber(line, n) && n >= 0 && n <= 3) settings.perRow = n == 1 ? 0 : n;
    } else if (name == "thumbnailDelay") {
        if (readNumber(line, n)) settings.thumbnailDelay = std::clamp(n, 0, kMaxThumbnailDelay);
    } else if (name == "previewMaxSize" || name == "videoMaxHeight") {
        if (readNumber(line, n)) settings.previewMaxSize = std::clamp(n, kMinVideoHeight, kMaxVideoHeight);
    } else if (name == "previewLimit") {
        if (readNumber(line, n) && n >= 0 && n <= 2) settings.previewLimit = static_cast<PreviewLimit>(n);
    } else if (name == "videoSize") {
        int height;
        if ((line >> n >> height) && onlyWhitespace(line) && (n == 0 || n == 1) &&
            height >= 0 && height <= 32768)
            settings.videoSize = {n != 0, height};
    } else if (name == "lastColor") {
        if (readNumber(line, n) && n >= -1 && n <= 10) settings.lastColor = n;
    } else if (name == "volume") {
        float v = 0;
        if (readNumber(line, v) && std::isfinite(v) && v >= 0 && v <= 1) settings.volume = v;
    } else if (name == "folder") {
        std::string p;
        if ((line >> std::quoted(p)) && onlyWhitespace(line)) settings.lastFolder = wide(p);
    } else if (name == "x") {
        if (readNumber(line, n) && n >= -100000 && n <= 100000) settings.windowX = n;
    } else if (name == "y") {
        if (readNumber(line, n) && n >= -100000 && n <= 100000) settings.windowY = n;
    } else if (name == "width") {
        if (readNumber(line, n) && n >= 280 && n <= 16384) settings.windowWidth = n;
    } else if (name == "height") {
        if (readNumber(line, n) && n >= 200 && n <= 16384) settings.windowHeight = n;
    } else if (name == "sort") {
        if (readNumber(line, n) && n >= 0 && n <= 5)
            settings.sortColumn = static_cast<SortColumn>(n);
    } else if (name == "ascending") {
        if (readNumber(line, n) && (n == 0 || n == 1)) settings.ascending = n != 0;
    } else if (name == "mask") {
        // Old masks also stored an independent "unassigned" bit at position zero.
        if (readNumber(line, n) && n >= 0 && n <= (kAllCategories | 1))
            settings.categoryMask = static_cast<uint16_t>(n & kAllCategories);
    } else if (name.size() == 4 && name.compare(0, 3, "col") == 0 && name[3] >= '0' && name[3] <= '5') {
        if (readNumber(line, n) && n >= 16 && n <= 16384) settings.columnWidths[name[3] - '0'] = n;
    } else {
        for (auto [key, field] : toggles)
            if (name == key && readNumber(line, n) && (n == 0 || n == 1)) settings.*field = n != 0;
    }
}

} // namespace

MetadataStore::MetadataStore() : file_(defaultMetadataFile()) {}
MetadataStore::MetadataStore(std::filesystem::path file) : file_(std::move(file)) {}

bool MetadataStore::load(std::wstring* error) {
    if (error) error->clear();
    std::error_code ec;
    if (!std::filesystem::exists(file_, ec)) {
        if (!ec) return true;
        setError(error, tr::readCategories());
        return false;
    }
    if (std::filesystem::file_size(file_, ec) > 64 * 1024 * 1024 || ec) {
        setError(error, tr::readCategoryFile());
        return false;
    }
    std::ifstream input(file_, std::ios::binary);
    std::string header;
    if (!input || !std::getline(input, header) || (header != "ABSER 1" && header != "ABSER 1\r")) {
        setError(error, tr::categoryFormat());
        return false;
    }
    Settings loadedSettings;
    std::map<std::wstring, CategoryLabels> loadedLabels;
    std::unordered_map<std::wstring, int> loadedCategories;
    std::string raw;
    while (std::getline(input, raw)) {
        if (raw.size() > 1024 * 1024) continue;
        std::istringstream line(raw);
        line.imbue(std::locale::classic());
        char type = '\0';
        if (!(line >> type)) continue;
        try {
            if (type == 'S') readSetting(line, loadedSettings);
            else if (type == 'L') {
                unsigned category;
                std::string path, label;
                if ((line >> category >> std::quoted(path) >> std::quoted(label)) && onlyWhitespace(line) &&
                    category > 0 && category < kCategoryCount && !path.empty() && !label.empty()) {
                    const auto key = categoryKey(wide(path));
                    auto name = trim(wide(label));
                    if (!key.empty() && !name.empty() && name.size() <= 128 && name.find_first_of(L"\r\n") == name.npos)
                        loadedLabels[key][category] = std::move(name);
                }
            } else if (type == 'C') {
                int category = 0;
                std::string path;
                if ((line >> category >> std::quoted(path)) && onlyWhitespace(line) &&
                    category > 0 && category < static_cast<int>(kCategoryCount) && !path.empty()) {
                    const std::wstring key = categoryKey(wide(path));
                    if (!key.empty()) loadedCategories[key] = category;
                }
            }
        } catch (const std::exception&) {
            // One malformed UTF-8 record does not discard other assignments.
        }
    }
    if (input.bad()) {
        setError(error, tr::finishRead());
        return false;
    }
    // Pre-0.5 metadata did not have mode-specific locations.
    if (loadedSettings.audioFolder.empty() && loadedSettings.videoFolder.empty() &&
        loadedSettings.imageFolder.empty()) {
        loadedSettings.remember(loadedSettings.lastFolder);
    }
    settings = std::move(loadedSettings);
    previous_ = settings;
    categoryEdits_.clear();
    labelEdits_.clear();
    categories_ = std::move(loadedCategories);
    labels_ = std::move(loadedLabels);
    return true;
}

bool MetadataStore::save(std::wstring* error) {
#ifdef _WIN32
    // Saving is debounced. Serialize only the read/merge/replace transaction,
    // never folder scans, thumbnail generation or playback.
    struct WriteLock {
        HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\Abser.Metadata.Write");
        DWORD status = mutex ? WaitForSingleObject(mutex, 2000) : WAIT_FAILED;
        bool acquired() const { return status == WAIT_OBJECT_0 || status == WAIT_ABANDONED; }
        ~WriteLock() {
            if (acquired())
                ReleaseMutex(mutex);
            if (mutex)
                CloseHandle(mutex);
        }
    } lock;
    if (!lock.acquired()) {
        setError(error, tr::busySettings());
        return false;
    }
#endif
    MetadataStore latest(file_);
    if (!latest.load(error))
        return false;
    for (const auto& [key, category] : categoryEdits_)
        latest.setCategory(key, category);
    for (const auto& [key, label] : labelEdits_)
        latest.setLabel(key.first, key.second, label);

    // Keep this window's view independent. Only commit preferences it edited.
    auto& out = latest.settings;
    auto update = [&](auto field) {
        if (settings.*field != previous_.*field)
            out.*field = settings.*field;
    };
    for (const auto& item : toggles)
        update(item.second);
    // A window that did not touch a tab must not overwrite another window's view.
    for (size_t i = 0; i < settings.views.size(); ++i)
        if (settings.views[i] != previous_.views[i]) out.views[i] = settings.views[i];
    out.notepadOpen = settings.notepadOpen;
    update(&Settings::noteSize);
    if (settings.note != previous_.note || (settings.note == out.note && settings.noteView != previous_.noteView))
        out.noteView = settings.noteView;
    update(&Settings::note);
    update(&Settings::volume);
    update(&Settings::columnWidths);
    update(&Settings::columnOrder);
    update(&Settings::columns);
    update(&Settings::perRow);
    update(&Settings::lastColor);
    update(&Settings::previewMaxSize);
    update(&Settings::thumbnailDelay);
    update(&Settings::previewLimit);
    update(&Settings::videoSize);
    update(&Settings::sortColumn);
    update(&Settings::ascending);
    update(&Settings::categoryMask);
    update(&Settings::audioFolder);
    update(&Settings::videoFolder);
    update(&Settings::imageFolder);
    // The last window saved determines what a new window opens.
    out.mode = settings.mode;
    out.lastFolder = settings.lastFolder;
    out.windowX = settings.windowX;
    out.windowY = settings.windowY;
    out.windowWidth = settings.windowWidth;
    out.windowHeight = settings.windowHeight;
    if (settings.saved != previous_.saved) {
        // Merge additions and removals first. A window that only adds a
        // bookmark must not undo an order saved by another window.
        std::vector<std::wstring> withoutMoves;
        for (const auto& p : previous_.saved) {
            if (settings.savedIndex(p) >= 0) withoutMoves.push_back(p);
            else {
                const int pos = out.savedIndex(p);
                if (pos >= 0) out.saved.erase(out.saved.begin() + pos);
            }
        }
        for (const auto& p : settings.saved) {
            if (previous_.savedIndex(p) >= 0) continue;
            withoutMoves.push_back(p);
            out.addSaved(p);
        }
        if (withoutMoves != settings.saved) {
            // Only reorder shared entries. Leave other windows' additions in
            // place and never restore folders they have since removed.
            std::vector<std::wstring> ordered;
            for (const auto& p : settings.saved)
                if (out.savedIndex(p) >= 0) ordered.push_back(p);
            size_t i = 0;
            for (auto& p : out.saved)
                if (i < ordered.size() && settings.savedIndex(p) >= 0) p = ordered[i++];
        }
    }
    if (settings.recent != previous_.recent) {
        const auto& recent = settings.recent;
        const auto& old = previous_.recent;
        for (const auto& p : old)
            if (std::find(recent.begin(), recent.end(), p) == recent.end())
                out.recent.erase(std::remove(out.recent.begin(), out.recent.end(), p), out.recent.end());
        // Replay only this window's newly visited prefix in chronological order.
        auto end = recent.end(), it = old.end();
        while (end != recent.begin()) {
            auto found = std::find(std::make_reverse_iterator(it), old.rend(), *(end - 1));
            if (found == old.rend())
                break;
            it = found.base() - 1;
            --end;
        }
        while (end != recent.begin())
            out.visit(*--end);
    }
    if (!latest.writeFile(error))
        return false;
    categories_ = std::move(latest.categories_);
    labels_ = std::move(latest.labels_);
    previous_ = settings;
    categoryEdits_.clear();
    labelEdits_.clear();
    return true;
}

bool MetadataStore::writeFile(std::wstring* error) const {
    if (error) error->clear();
    std::filesystem::path temporary;
    try {
        std::error_code ec;
        if (!file_.parent_path().empty()) std::filesystem::create_directories(file_.parent_path(), ec);
        if (ec) throw std::system_error(ec);
        temporary = file_;
        const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        temporary += ".tmp-" + std::to_string(nonce);
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.imbue(std::locale::classic());
        if (!out) throw std::runtime_error("Cannot create metadata temporary file");
        out << "ABSER 1\n"
            << "S mode " << static_cast<int>(settings.mode) << '\n'
            << "S imageFolder " << std::quoted(utf8(settings.imageFolder)) << '\n'
            << "S audioFolder " << std::quoted(utf8(settings.audioFolder)) << '\n'
            << "S videoFolder " << std::quoted(utf8(settings.videoFolder)) << '\n'
            << "S volume " << std::setprecision(9) << settings.volume << '\n'
            << "S folder " << std::quoted(utf8(settings.lastFolder)) << '\n'
            << "S x " << settings.windowX << '\n'
            << "S y " << settings.windowY << '\n'
            << "S width " << settings.windowWidth << '\n'
            << "S height " << settings.windowHeight << '\n'
            << "S sort " << static_cast<int>(settings.sortColumn) << '\n'
            << "S ascending " << static_cast<int>(settings.ascending) << '\n'
            << "S mask " << settings.categoryMask << '\n';
        for (size_t i = 0; i < settings.columnWidths.size(); ++i)
            out << "S col" << i << ' ' << settings.columnWidths[i] << '\n';
        out << "S columnOrder";
        for (auto col : settings.columnOrder) out << ' ' << static_cast<int>(col);
        out << '\n';
        out << "S columns " << settings.columns << '\n'
            << "S perRow " << settings.perRow << '\n'
            << "S previewLimit " << static_cast<int>(settings.previewLimit) << '\n'
            << "S previewMaxSize " << settings.previewMaxSize << '\n'
            << "S thumbnailDelay " << settings.thumbnailDelay << '\n'
            << "S videoSize " << settings.videoSize.enlarged << ' ' << settings.videoSize.height << '\n'
            << "S lastColor " << settings.lastColor << '\n';
        for (auto [key, field] : toggles) out << "S " << key << ' ' << settings.*field << '\n';
        for (size_t i = 0; i < settings.views.size(); ++i) {
            const auto& view = settings.views[i];
            if (view.folder.empty()) continue;
            const auto& a = view.anchor;
            out << "S browserView " << i << ' ' << std::quoted(utf8(view.folder)) << ' '
                << std::quoted(utf8(view.selected)) << ' ' << std::quoted(utf8(a.path)) << ' '
                << a.index << ' ' << a.offset << ' ' << a.tiles << ' ' << a.horizontal << '\n';
            for (const auto& path : view.expanded)
                out << "S expanded " << i << ' ' << std::quoted(utf8(path)) << '\n';
        }
        const auto& v = settings.noteView;
        out << "S notepadOpen " << settings.notepadOpen << '\n'
            << "S noteSize " << settings.noteSize << '\n'
            << "S noteView " << v.firstChar << ' ' << v.left << ' ' << v.start << ' ' << v.end << '\n';
        if (!settings.note.empty()) {
            out << "S note";
            const auto body = utf8(settings.note);
            size_t start = 0;
            for (;;) {
                const auto end = body.find_first_of("\r\n", start);
                out << ' ' << std::quoted(body.substr(start, end - start));
                if (end == body.npos) break;
                start = end + 1;
                if (body[end] == '\r' && start < body.size() && body[start] == '\n') ++start;
            }
            out << '\n';
        }
        for (const auto& path : settings.saved) out << "S saved " << std::quoted(utf8(path)) << '\n';
        for (const auto& path : settings.recent) out << "S recent " << std::quoted(utf8(path)) << '\n';
        for (const auto& [folder, labels] : labels_)
            for (size_t i = 0; i < labels.size(); ++i)
                if (!labels[i].empty())
                    out << "L " << i << ' ' << std::quoted(utf8(folder)) << ' ' << std::quoted(utf8(labels[i])) << '\n';
        // Stable ordering makes the human-readable store easy to inspect or back up.
        std::vector<std::pair<std::wstring, int>> records(categories_.begin(), categories_.end());
        std::sort(records.begin(), records.end());
        for (const auto& record : records)
            out << "C " << record.second << ' ' << std::quoted(utf8(record.first)) << '\n';
        out.flush();
        if (!out) throw std::runtime_error("Cannot write metadata");
        out.close();
        if (!out) throw std::runtime_error("Cannot close metadata");
#ifdef _WIN32
        if (!MoveFileExW(temporary.c_str(), file_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Cannot replace metadata");
#else
        std::filesystem::rename(temporary, file_);
#endif
        return true;
    } catch (const std::exception&) {
        std::error_code ec;
        if (!temporary.empty()) std::filesystem::remove(temporary, ec);
        setError(error, tr::saveCategories());
        return false;
    }
}

int MetadataStore::category(const std::wstring& path) const {
    const auto found = categories_.find(categoryKey(path));
    return found == categories_.end() ? 0 : found->second;
}

void MetadataStore::setCategory(const std::wstring& path, int category) {
    if (category < 0 || category >= static_cast<int>(kCategoryCount) || path.empty()) return;
    const std::wstring key = categoryKey(path);
    if (key.empty()) return;
    categoryEdits_[key] = category;
    if (category == 0) categories_.erase(key);
    else categories_[key] = category;
}

CategoryLabels MetadataStore::labelsFor(const std::wstring& folder) const {
    auto found = labels_.find(categoryKey(folder));
    return found == labels_.end() ? CategoryLabels{} : found->second;
}

void MetadataStore::setLabel(const std::wstring& folder, int category, const std::wstring& name) {
    if (category <= 0 || category >= int(kCategoryCount)) return;
    auto key = categoryKey(folder);
    if (key.empty()) return;
    std::wstring value = trim(name);
    if (value.size() > 128 || value.find_first_of(L"\r\n") != value.npos) return;
    labelEdits_[{key, category}] = value;
    auto& labels = labels_[key];
    labels[category] = std::move(value);
    if (std::all_of(labels.begin(), labels.end(), [](const auto& label){return label.empty();}))
        labels_.erase(key);
}

std::wstring normalizeDirectoryInput(const std::wstring& input) {
    std::wstring clean = trim(input);
    if (clean.size() >= 2 && clean.front() == L'"' && clean.back() == L'"')
        clean = clean.substr(1, clean.size() - 2);
    if (clean.empty() || clean.find(L'\0') != std::wstring::npos) return {};
    clean = expandEnvironment(std::move(clean));
    try {
#ifdef _WIN32
        const DWORD size = GetFullPathNameW(clean.c_str(), 0, nullptr, nullptr);
        if (!size || size > 32768) return {};
        std::wstring full(size, L'\0');
        const DWORD written = GetFullPathNameW(clean.c_str(), size, full.data(), nullptr);
        if (!written || written >= size) return {};
        full.resize(written);
        auto p = pathFromWide(full).lexically_normal();
#else
        auto p = std::filesystem::absolute(pathFromWide(clean)).lexically_normal();
#endif
        if (p != p.root_path() && p.filename().empty()) p = p.parent_path();
        return pathToWide(p);
    } catch (const std::exception&) { return {}; }
}

std::wstring foldName(const std::wstring& value) { return lowercase(value); }

void Settings::visit(const std::wstring& folder) {
    if (folder.empty()) return;
    auto key = lowercase(folder);
    recent.erase(std::remove_if(recent.begin(), recent.end(), [&](const auto& p) {
        return lowercase(p) == key;
    }),recent.end());
    recent.insert(recent.begin(), folder);
    if (recent.size() > 10) recent.resize(10);
}

int Settings::savedIndex(const std::wstring& folder) const {
    auto key = lowercase(folder);
    for (size_t i=0; i<saved.size(); ++i)
        if (lowercase(saved[i]) == key) return static_cast<int>(i);
    return -1;
}

bool Settings::addSaved(const std::wstring& folder) {
    if (folder.empty() || savedIndex(folder) >= 0) return false;
    saved.push_back(folder);
    return true;
}

bool Settings::moveSaved(const std::wstring& folder, int target) {
    const int from = savedIndex(folder);
    if (from < 0 || target < 0 || target >= int(saved.size()) || from == target) return false;
    auto first = saved.begin() + from, last = saved.begin() + target;
    if (from < target) std::rotate(first, first + 1, last + 1);
    else std::rotate(last, first, first + 1);
    return true;
}

bool isImageFile(const std::wstring& filename) {
    auto dot = filename.find_last_of(L'.');
    if (dot == std::wstring::npos)
        return false;
    const auto ext = lowercase(filename.substr(dot));
    for (auto known : {L".jpg",  L".jpeg", L".jfif", L".jpe",  L".png",  L".bmp", L".gif", L".tif",
                       L".tiff", L".webp", L".heic", L".heif", L".avif", L".ico", L".jxr", L".dng",
                       L".cr2",  L".cr3",  L".nef",  L".arw",  L".orf",  L".raf", L".rw2", L".svg"})
        if (ext == known)
            return true;
    return false;
}
bool isVideoFile(const std::wstring& filename) {
    const auto dot = filename.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    const auto ext = lowercase(filename.substr(dot));
    for (auto suffix : {L".mp4", L".m4v", L".mov", L".wmv", L".asf", L".avi",
                        L".mkv", L".webm", L".mpg", L".mpeg", L".3gp", L".3g2",
                        L".m2ts", L".mts", L".ts", L".m2v"})
        if (ext == suffix) return true;
    return false;
}

bool isAudioFile(const std::wstring& filename) {
    const size_t dot = filename.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    const auto ext = lowercase(filename.substr(dot));
    return ext == L".wav" || ext == L".wave" || ext == L".mp3" ||
           ext == L".flac" || ext == L".ogg" || ext == L".aif" ||
           ext == L".aiff" || ext == L".aifc";
}

ScanResult scanDirectory(const std::wstring& input, const MetadataStore& metadata, MediaMode mode,
                         const std::function<bool()>& cancelled) {
    const auto accepts = mode == MediaMode::Image ? isImageFile : mode == MediaMode::Video ? isVideoFile : isAudioFile;
    ScanResult result;
    result.folder = normalizeDirectoryInput(input);
    if (result.folder.empty()) {
        result.error = tr::enterPath();
        return result;
    }
    try {
        const auto& settings = metadata.settings;
        // A folder becomes a scan request only when the user opens it.
        if (cancelled && cancelled()) return {};
        const auto dir = pathFromWide(result.folder);
#ifdef _WIN32
        auto nativeFolder = dir.wstring();
        if (nativeFolder.compare(0, 4, L"\\\\?\\") != 0)
            nativeFolder = nativeFolder.rfind(L"\\\\", 0) == 0 ? L"\\\\?\\UNC\\" + nativeFolder.substr(2)
                                                               : L"\\\\?\\" + nativeFolder;
        const DWORD attributes = GetFileAttributesW(nativeFolder.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            result.error = tr::missingFolder();
            return result;
        }
        bool synced = cloudAttributes(attributes, 0) || isSyncRootPath(dir.wstring());
        if (nativeFolder.back() != L'\\')
            nativeFolder += L'\\';
        WIN32_FIND_DATAW found{};
        HANDLE search = FindFirstFileExW((nativeFolder + L"*").c_str(),
                                         FindExInfoBasic,
                                         &found,
                                         FindExSearchNameMatch,
                                         nullptr,
                                         FIND_FIRST_EX_LARGE_FETCH);
        if (search == INVALID_HANDLE_VALUE) {
            if (GetLastError() != ERROR_FILE_NOT_FOUND)
                result.error = tr::readFolder();
            return result;
        }
        struct CloseSearch {
            HANDLE h;
            ~CloseSearch() { FindClose(h); }
        } guard{search};
        size_t start = result.files.size();
        do {
            if (cancelled && cancelled())
                return {};
            const bool folder = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (folder && (!wcscmp(found.cFileName, L".") || !wcscmp(found.cFileName, L"..")))
                continue;
            if (!folder && settings.autoSyncFolder && recallRequired(found.dwFileAttributes)) {
                result.onlineFiles.push_back((dir / found.cFileName).wstring());
                synced = true;
            }
            if (folder ? !settings.showFolders : !accepts(found.cFileName))
                continue;
            FileEntry entry;
            entry.directory = folder;
            entry.name = found.cFileName;
            entry.sizeBytes = (uint64_t(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
            if (!folder && cloudAttributes(found.dwFileAttributes, found.dwReserved0))
                synced = true;
            if (!folder && recallRequired(found.dwFileAttributes))
                entry.availability = Availability::OnlineOnly;
            entry.path = (dir / entry.name).wstring();
            auto seconds = [](FILETIME ft) {
                auto ticks = (uint64_t(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
                return int64_t(ticks / 10000000) - 11644473600LL;
            };
            entry.modified = seconds(found.ftLastWriteTime);
            entry.created = seconds(found.ftCreationTime);
            entry.searchName = lowercase(entry.name);
            if (!folder)
                entry.category = metadata.category(entry.path);
            result.files.push_back(std::move(entry));
        } while (FindNextFileW(search, &found));
        if (GetLastError() != ERROR_NO_MORE_FILES)
            result.error = tr::readFiles();
        if (synced) {
            result.cloud = true;
            for (size_t i = start; i < result.files.size(); ++i) {
                auto& f = result.files[i];
                if (!f.directory && f.availability == Availability::Local)
                    f.availability = Availability::Synced;
            }
        }
#else
        std::error_code ec;
        std::filesystem::directory_iterator it(dir, ec), end;
        if (ec) {
            result.error = tr::readFolder();
            return result;
        }
        for (; it != end; it.increment(ec)) {
            if (cancelled && cancelled())
                return {};
            if (ec)
                break;
            const auto& file = *it;
            bool folder = file.is_directory(ec);
            auto name = pathToWide(file.path().filename());
            if (folder ? !settings.showFolders : (!accepts(name) || !file.is_regular_file(ec)))
                continue;
            FileEntry entry;
            entry.directory = folder;
            entry.name = name;
            entry.path = pathToWide(file.path());
            if (!folder) entry.sizeBytes = file.file_size(ec);
            entry.searchName = lowercase(name);
            if (!folder)
                entry.category = metadata.category(entry.path);
            const auto modified = file.last_write_time(ec);
            if (!ec) {
                const auto systemTime = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                    modified - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
                entry.modified =
                    std::chrono::duration_cast<std::chrono::seconds>(systemTime.time_since_epoch()).count();
            }
            result.files.push_back(std::move(entry));
        }
#endif
        sortFiles(result.files, metadata.settings.sortColumn, metadata.settings.ascending);
    } catch (const std::exception&) { result.error = tr::readFolder(); }
    return result;
}

int naturalCompare(const std::wstring& left, const std::wstring& right) {
    // Compare numeric runs as decimal strings rather than converting them to a
    // fixed-width integer. Sample filenames can contain arbitrarily long IDs.
    const auto digit = [](wchar_t c) { return c >= L'0' && c <= L'9'; };
    size_t i = 0, j = 0;
    while (i < left.size() && j < right.size()) {
        if (digit(left[i]) && digit(right[j])) {
            size_t endLeft = i, endRight = j;
            while (endLeft < left.size() && digit(left[endLeft])) ++endLeft;
            while (endRight < right.size() && digit(right[endRight])) ++endRight;
            size_t digitsLeft = i, digitsRight = j;
            while (digitsLeft + 1 < endLeft && left[digitsLeft] == L'0') ++digitsLeft;
            while (digitsRight + 1 < endRight && right[digitsRight] == L'0') ++digitsRight;
            const size_t lengthLeft = endLeft - digitsLeft, lengthRight = endRight - digitsRight;
            if (lengthLeft != lengthRight) return lengthLeft < lengthRight ? -1 : 1;
            const int numeric = left.compare(digitsLeft, lengthLeft, right, digitsRight, lengthRight);
            if (numeric) return numeric < 0 ? -1 : 1;
            i = endLeft; j = endRight;
        } else {
#ifdef _WIN32
            // Keep Windows' Unicode case-insensitive text comparison, while
            // handling numbers ourselves so very long numeric runs cannot wrap.
            size_t length = 0;
            while (i + length < left.size() && j + length < right.size() &&
                   !digit(left[i + length]) && !digit(right[j + length])) ++length;
            if (length == 0) length = 1; // Only one side starts with a digit.
            const int compare = CompareStringOrdinal(left.data() + i, static_cast<int>(length),
                right.data() + j, static_cast<int>(length), TRUE);
            if (compare == CSTR_LESS_THAN) return -1;
            if (compare == CSTR_GREATER_THAN) return 1;
            i += length; j += length;
#else
            const wchar_t a = static_cast<wchar_t>(std::towlower(left[i++]));
            const wchar_t b = static_cast<wchar_t>(std::towlower(right[j++]));
            if (a != b) return a < b ? -1 : 1;
#endif
        }
    }
    if (i == left.size() && j == right.size()) return 0;
    return i == left.size() ? -1 : 1;
}

void sortFiles(std::vector<FileEntry>& files, SortColumn column, bool ascending) {
    std::stable_sort(files.begin(), files.end(), [=](const FileEntry& a, const FileEntry& b) {
        if (a.directory != b.directory)
            return a.directory;
        int compare = 0;
        switch (column) {
        case SortColumn::Category:
            compare = (a.category > b.category) - (a.category < b.category);
            break;
        case SortColumn::Duration:
            // Unknown durations always remain after known durations, in either direction.
            if ((a.duration < 0) != (b.duration < 0))
                return a.duration >= 0;
            compare = (a.duration > b.duration) - (a.duration < b.duration);
            break;
        case SortColumn::Modified:
            compare = (a.modified > b.modified) - (a.modified < b.modified);
            break;
        case SortColumn::Status:
            compare = static_cast<int>(a.availability) - static_cast<int>(b.availability);
            break;
        case SortColumn::Preview:
        case SortColumn::Name:
            compare = naturalCompare(a.name, b.name);
            break;
        }
        if (compare)
            return ascending ? compare < 0 : compare > 0;
        const int nameOrder = naturalCompare(a.name, b.name);
        if (nameOrder)
            return ascending ? nameOrder < 0 : nameOrder > 0;
        return ascending ? a.path < b.path : a.path > b.path;
    });
}

std::vector<FileEntry> filterFiles(const std::vector<FileEntry>& files, uint16_t categoryMask) {
    std::vector<FileEntry> filtered;
    filtered.reserve(files.size());
    for (const auto& file : files)
        if (file.directory || categoryVisible(file.category, categoryMask)) filtered.push_back(file);
    return filtered;
}

} // namespace abser
