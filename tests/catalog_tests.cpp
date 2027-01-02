#include "catalog.h"
#include "browser.h"
#include "thumbnail_queue.h"
#include "video_loop.h"
#include "sections.h"
#include "dates.h"
#ifdef _WIN32
#include "cloud.h"
#endif
#include <cwctype>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace abser;

namespace {
void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

std::wstring asWide(const fs::path& value) {
#ifdef _WIN32
    return value.wstring();
#else
    // All test fixture directory paths are ASCII; Unicode names are kept separately.
    const std::string s = value.string();
    return std::wstring(s.begin(), s.end());
#endif
}

void writeText(const fs::path& file, const std::string& contents) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << contents;
    if (!out)
        throw std::runtime_error("Could not create fixture");
}

struct Fixture {
    fs::path root =
        fs::temp_directory_path() /
        ("abser-catalog-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Fixture() { fs::create_directories(root); }
    ~Fixture() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

void testEnumerationAndInput(const fs::path& root) {
    fs::path audio = root / "audio files";
    fs::create_directories(audio / "nested");
    writeText(audio / "take10.WAV", "not actually audio");
    writeText(audio / "take2.mp3", "not actually audio");
    writeText(audio / "take1.flac", "not actually audio");
    writeText(audio / "clip.OGG", "not actually audio");
    writeText(audio / "readme.txt", "ignore");
    writeText(audio / "nested" / "hidden.wav", "ignore");
    fs::create_directory(audio / "directory.wav");
    MetadataStore metadata(root / "state" / "metadata.txt");
    const std::wstring normalized = normalizeDirectoryInput(L"  \"" + asWide(audio / "nested" / "..") + L"\" \r\n");
    require(normalized == normalizeDirectoryInput(asWide(audio)), "Quoted path normalization failed");
    auto result = scanDirectory(L"\"" + asWide(audio) + L"\"", metadata);
    require(result.error.empty(), "Valid directory scan failed");
    require(result.files.size() == 4, "Scan included directories, unsupported files or nested files");
    require(result.files[0].name == L"clip.OGG" && result.files[2].name == L"take2.mp3" &&
                result.files[3].name == L"take10.WAV",
            "Scan natural order incorrect");
    for (const auto& file : result.files) {
        require(file.duration == -1.0, "Directory scan must not decode audio");
        require(file.modified > 0, "File modification date missing");
    }
    require(!fs::exists(audio / "metadata.txt"), "Category file leaked into audio directory");
    require(!scanDirectory(asWide(audio / "missing"), metadata).error.empty(),
            "Missing directory should report an error");
    require(!scanDirectory(asWide(audio / "readme.txt"), metadata).error.empty(),
            "File path should not be a directory");
    require(!scanDirectory(L"", metadata).error.empty(), "Empty input should report an error");
    require(isAudioFile(L"audio.WAVE") && !isAudioFile(L"audio.wav.exe"), "Extension filter is incorrect");
    require(isAudioFile(L"audio.AIF") && isAudioFile(L"audio.AIFF") && isAudioFile(L"audio.AIFC"),
            "AIFF extension filter is incomplete");
#ifdef _WIN32
    _wputenv_s(L"ABSER_TEST_DIRECTORY", asWide(audio).c_str());
#else
    setenv("ABSER_TEST_DIRECTORY", audio.string().c_str(), 1);
#endif
    require(normalizeDirectoryInput(L"%ABSER_TEST_DIRECTORY%") == normalizeDirectoryInput(asWide(audio)),
            "Environment variable expansion failed");
}

void testMetadataRoundtrip(const fs::path& root) {
    const fs::path state = root / "state" / "metadata.txt";
    MetadataStore metadata(state);
    require(metadata.load(), "Missing metadata should be a successful empty load");
    require(!fs::exists(state), "Load must not create metadata directories or files");
    const std::wstring file = asWide(root) + L"/日本語/ääni \"take\".wav";
    const std::wstring other = asWide(root) + L"/other.wav";
    metadata.setCategory(file, 10);
    metadata.setCategory(other, 3);
    metadata.setCategory(other, 0);
    metadata.setCategory(file, -1);
    metadata.setCategory(file, 11);
    require(metadata.category(file) == 10 && metadata.category(other) == 0, "Category assignment/clearing failed");
    moveColumn(metadata.settings, visibleColumns(metadata.settings, false), 3, 0);
    auto reordered = visibleColumns(metadata.settings, false);
    require(reordered.front() == SortColumn::Modified && reordered[1] == SortColumn::Category &&
            reordered.back() == SortColumn::Duration, "Moving the last heading to the start failed");
    auto cloud = visibleColumns(metadata.settings, true);
    require(cloud[2] == SortColumn::Status, "Hidden status column lost its position");
    require(metadata.settings.wordWrap && metadata.settings.note.empty(), "Unexpected notepad defaults");
    metadata.settings.note = L"\r\n日本語 ää 😀\r\n\r\nS volume 1\r\nC:\\cut\\\"  \r\n";
    metadata.settings.wordWrap = false;
    metadata.settings.noteSize = 21;
    metadata.settings.notepadOpen = true;
    metadata.settings.noteView = {5, 37, 8, 12};
    metadata.settings.views[0] = {L"D:\\音声", L"D:\\音声\\A.wav",
                                  {L"D:\\音声\\B.wav", 26, 0, false, 96}, {L"D:\\音声\\Folder"}};
    metadata.settings.views[1] = {L"D:\\Video", L"",
                                  {L"D:\\Video\\字幕\\A.mp4", 14, -153, true}, {L"D:\\Video\\字幕"}};
    metadata.settings.volume = 0.37f;
    metadata.settings.windowX = -600;
    metadata.settings.windowWidth = 320;
    metadata.settings.columnWidths = {{34, 220, 60, 115, 56, 46}};
    metadata.settings.lastFolder = asWide(root) + L"/日本語/äänet";
    metadata.settings.sortColumn = SortColumn::Modified;
    metadata.settings.ascending = false;
    metadata.settings.categoryMask = 1u << 10;
    std::wstring error;
    require(metadata.save(&error) && error.empty(), "Metadata save failed");
    MetadataStore loaded(state);
    require(loaded.load(&error) && error.empty(), "Metadata reload failed");
    require(loaded.category(file) == 10 && loaded.category(other) == 0,
            "Unicode/quoted category path did not roundtrip");
    require(std::fabs(loaded.settings.volume - 0.37f) < 0.00001f && loaded.settings.windowX == -600 &&
                loaded.settings.windowWidth == 320,
            "Window or volume settings did not roundtrip");
    require(loaded.settings.noteSize == 21 && loaded.settings.notepadOpen &&
            !(loaded.settings.noteView != metadata.settings.noteView), "Note size, tab or position was lost");
    for (size_t i = 0; i < metadata.settings.views.size(); ++i)
        require(!(metadata.settings.views[i] != loaded.settings.views[i]), "Browser view did not round-trip");
    require(!loaded.settings.wordWrap && loaded.settings.note == metadata.settings.note,
            "Unicode notes, quotes or hard line breaks failed to round-trip");
    require(loaded.settings.columnOrder == metadata.settings.columnOrder &&
                loaded.settings.columnWidths == metadata.settings.columnWidths &&
                loaded.settings.lastFolder == metadata.settings.lastFolder &&
                loaded.settings.categoryMask == metadata.settings.categoryMask &&
                loaded.settings.sortColumn == SortColumn::Modified && !loaded.settings.ascending,
            "Filter/column/folder settings did not roundtrip");
    loaded.setCategory(file, 2);
    require(loaded.save(), "Atomic metadata replacement failed");
    MetadataStore replaced(state);
    require(replaced.load() && replaced.category(file) == 2, "Replacement did not contain latest assignment");
    for (const auto& item : fs::directory_iterator(state.parent_path()))
        require(item.path().filename() == "metadata.txt", "Temporary save file was left behind");
#ifdef _WIN32
    std::wstring uppercase = file;
    uppercase[0] = static_cast<wchar_t>(std::towupper(uppercase[0]));
    require(loaded.category(uppercase) == 2, "Windows category paths should be case insensitive");
#endif
}

void testResolution() {
    require(PixelSize{}.label().empty() && PixelSize{1920, 0}.exact().empty(), "Unknown resolution");
    require(PixelSize{1280,720}.label() == L"720p" && PixelSize{1080,1920}.label() == L"1080p" &&
            PixelSize{2048,1080}.label() == L"2K" && PixelSize{2560,1440}.label() == L"1440p" &&
            PixelSize{3840,2160}.label() == L"4K" && PixelSize{2160,4096}.label() == L"4K" &&
            PixelSize{7680,4320}.label() == L"8K", "Standard video sizes");
    require(PixelSize{960,960}.label() == L"~720p" && PixelSize{2160,3800}.label() == L"~4K" &&
            PixelSize{2160,3800}.exact() == L"2160 × 3800", "Crop scale and orientation");
}

void testNoteLimit(const fs::path& root) {
    std::wstring sample;
    for (int i = 0; i < 462; ++i) sample += std::wstring(20, L'x') + L"\r\n";
    sample += std::wstring(18, L'y');
    require(sample.size() == 10182 && noteLength(sample) == 9720 && noteFits(sample),
            "Windows line breaks inflated the 463-line note");
    require(noteLength(L"a\nb\rc\r\nd😀") == 8, "Unexpected Unicode note length");
    const wchar_t pair[] = {wchar_t(0xd83d), wchar_t(0xde00), 0};
    require(noteLength(pair) == 1, "A UTF-16 pair counted twice");
    MetadataStore store(root / "large-note.txt");
    auto& note = store.settings.note;
    for (int i = 0; i < 1000; ++i) note += std::wstring(98, L'文') + L"😀\r\n";
    require(noteLength(note) == 100000 && noteFits(note) && !noteFits(note + L"x"),
            "Note limit did not use logical characters");
    const int end = int(note.size());
    store.settings.noteView = {end - 102, 0, end - 2, end};
    require(store.save(), "Large note did not save");
    MetadataStore restored(root / "large-note.txt");
    require(restored.load() && restored.settings.note == note &&
            !(restored.settings.noteView != store.settings.noteView), "Large note or selection lost on restart");
    writeText(root / "oversize-note.txt", "ABSER 1\nS note \"" + std::string(100001, 'x') + "\"\n");
    MetadataStore oversized(root / "oversize-note.txt");
    require(oversized.load() && oversized.settings.note.empty(), "Oversize metadata was accepted");
}

void testMultipleWindows(const fs::path& root) {
    const auto path = root / "shared.txt";
    MetadataStore first(path), second(path), verify(path);
    first.settings.saved = {L"remove"};
    first.settings.visit(L"initial");
    first.setCategory(L"old", 9);
    first.setLabel(L"shared", 1, L"old");
    require(first.save() && second.load(), "Cannot open a shared store");
    first.settings.saved = {L"first"};
    first.settings.visit(L"first");
    first.settings.imageFolder = L"pictures";
    first.settings.views[2].folder = L"pictures";
    first.settings.views[2].expanded.insert(L"album");
    first.settings.videoSize = {true, 271};
    first.settings.grid = false;
    first.setCategory(L"old", 0);
    first.setCategory(L"photo.jpg", 5);
    first.setLabel(L"shared", 1, L"");
    require(first.save(), "First window could not save");
    second.settings.saved.push_back(L"second");
    second.settings.visit(L"second");
    second.settings.audioFolder = L"music";
    second.settings.views[0].folder = L"music";
    second.settings.views[0].anchor = {L"loop.wav", 16};
    second.settings.volume = 0.4f;
    second.setCategory(L"sample.wav", 6);
    second.setLabel(L"shared", 2, L"keep");
    require(second.save() && first.save() && verify.load(), "Could not merge window edits");
    const auto& s = verify.settings;
    require(s.views[0].anchor.index == 16 && s.views[2].expanded.count(L"album"),
            "Saving a different tab erased a concurrent view");
    require(s.videoSize.enlarged && s.videoSize.height == 271, "An idle window overwrote the player size");
    require(s.saved == std::vector<std::wstring>{L"first", L"second"} &&
                s.recent == std::vector<std::wstring>{L"second", L"first", L"initial"} &&
                s.imageFolder == L"pictures" && s.audioFolder == L"music" && !s.grid && s.volume == 0.4f,
            "Concurrent location or preference edits lost");
    auto labels = verify.labelsFor(L"shared");
    require(!verify.category(L"old") && verify.category(L"photo.jpg") == 5 && verify.category(L"sample.wav") == 6 &&
                labels[1].empty() && labels[2] == L"keep",
            "Concurrent tag or label edits lost");
}

void testSavedLocations(const fs::path& root) {
    const auto path = root / "saved.txt";
    MetadataStore first(path), other(path), reopened(path);
    auto& s = first.settings;
    s.saved = {L"A", L"B", L"C"};
    s.recent = {L"New", L"B"};
    require(first.save(), "Cannot initialize bookmarks");
    require(s.addSaved(s.recent[0]) && !s.addSaved(L"new") && !s.addSaved(L"") &&
                s.saved.back() == L"New" && s.recent == std::vector<std::wstring>{L"New", L"B"},
            "Starring a recent folder duplicated it or changed the history");
    require(s.moveSaved(L"New", 1) && s.moveSaved(L"A", 3) && !s.moveSaved(L"B", -1) &&
                !s.moveSaved(L"B", 4) && !s.moveSaved(L"missing", 0) && !s.moveSaved(L"C", 2),
            "Wrong saved folder move bounds");
    require(first.save() && other.load() && other.settings.saved == std::vector<std::wstring>{L"New", L"B", L"C", L"A"},
            "Star and reorder in the same save did not persist");
    require(s.moveSaved(L"new", 3) && first.save() && other.settings.addSaved(L"D") && other.save(),
            "Concurrent add and reorder failed");
    require(reopened.load() && reopened.settings.saved == std::vector<std::wstring>{L"B", L"C", L"A", L"New", L"D"},
            "A stale window adding a folder overwrote the new order");
    reopened.settings.saved.erase(reopened.settings.saved.begin() + 1);
    require(reopened.save() && s.moveSaved(L"New", 0) && first.save() && reopened.load() &&
                reopened.settings.saved == std::vector<std::wstring>{L"New", L"B", L"A", L"D"},
            "Reordering lost an external addition or restored a deleted folder");
}

void testDamagedMetadata(const fs::path& root) {
    fs::path state = root / "damaged.txt";
    const std::wstring file = asWide(root / "valid.wav");
    MetadataStore metadata(state);
    metadata.setCategory(file, 4);
    require(metadata.save(), "Initial damaged-store fixture save failed");
    {
        std::ofstream append(state, std::ios::binary | std::ios::app);
        append << "S volume 8\nS width -1\nS mask 65000\nC 99 \"invalid.wav\"\n"
               << "S col1 nonsense\nC 4 \"\xff\"\nS sort -3\nS folder \"\xff\"\n";
    }
    MetadataStore loaded(state);
    require(loaded.load() && loaded.category(file) == 4, "Bad rows discarded valid metadata");
    require(loaded.settings.volume == 0.8f && loaded.settings.windowWidth == 380 &&
                loaded.settings.categoryMask == kAllCategories && loaded.settings.sortColumn == SortColumn::Name,
            "Out-of-range settings were accepted");
    for (int old : {0, 1, 2, 3, 5, 2046, 2047}) {
        std::ofstream append(state, std::ios::binary | std::ios::app);
        append << "S mask " << old << "\nL 0 \"folder\" \"old unassigned label\"\n";
        append.close();
        require(loaded.load() && loaded.settings.categoryMask == (old & 2046) && loaded.labelsFor(L"folder")[0].empty(),
                "Obsolete bit or label corrupted existing colour selections");
    }
    writeText(state, "INVALID FILE\nC 3 \"valid.wav\"\n");
    std::wstring error;
    require(!loaded.load(&error) && !error.empty() && loaded.category(file) == 4,
            "Bad file format should preserve current in-memory metadata and report an error");
    fs::path blocked = root / "not-a-directory";
    writeText(blocked, "blocked");
    MetadataStore unwritable(blocked / "metadata.txt");
    require(!unwritable.save(&error) && !error.empty(), "Failed save should report an error");
}

void testThumbnailQueue() {
    ThumbnailQueue queue;
    std::vector<FileEntry> files(8);
    for (size_t i = 0; i < files.size(); ++i) {
        files[i].sizeBytes = 10 - i;
        files[i].availability = Availability::OnlineOnly;
    }
    files[5].directory = true;
    files[6].availability = Availability::Synced;
    const std::vector<size_t> rows{0, 3, 5, 6, 2, 1, 4, 7};
    auto eligible = [](const FileEntry&) { return true; };
    require(!queue.settled(0, 5, 0, false, 100) && queue.settled(0, 5, 0, false, 600), "Initial viewport timing");
    const auto* active = queue.next(files, rows, eligible);
    require(active == &files[3], "Smallest eligible visible file must go first");
    // Active work remains owned by the worker while the pending view changes.
    require(!queue.settled(2, 7, 85, true, 620) && !queue.settled(5, 8, 151, true, 920) &&
            !queue.settled(5, 8, 157, false, 940) && !queue.settled(5, 8, 157, false, 1439),
            "Motion within the same row must restart the 500 ms delay");
    require(queue.settled(5, 8, 157, false, 1440) && queue.next(files, rows, eligible) == &files[7],
            "Old viewport still influenced the next retrieval");
    require(queue.next(files, rows, [&](const auto& f) { return &f != &files[7]; }) == &files[4],
            "Next file in size order was missed");
    require(!queue.next(files, rows, [](const auto&) { return false; }) &&
            !queue.settled(5, 8, 157, false, 2000), "Empty viewport kept polling");
    queue.refresh();
    require(queue.settled(5, 8, 157, false, 2100), "Changed filters did not refresh the viewport");

    // Only the flattened, filtered list participates. The smallest file
    // overall is outside it. One visible file is already on disk.
    files.push_back({});
    files.back().availability = Availability::OnlineOnly;
    std::vector<bool> done(files.size());
    done[2] = true;
    auto take = [&]() {
        auto* next = queue.next(files, rows, [&](const auto& f) { return !done[&f - files.data()]; }, true);
        if (!next) return -1;
        const int index = int(next - files.data());
        done[index] = true;
        return index;
    };
    queue.refresh();
    require(!queue.settled(0, 5, 0, true, 2200) && queue.settled(0, 5, 0, false, 2700), "Reset viewport");
    require(take() == 6 && take() == 3 && take() == 0, "Visible videos must precede smaller background files");
    require(take() == 7, "Did not continue with the smallest remaining video");
    require(!queue.settled(5, 6, 300, true, 2750) && !queue.settled(5, 6, 300, false, 3249) &&
            queue.settled(5, 6, 300, false, 3250) && take() == 1, "New viewport did not interrupt background order");
    require(take() == 4 && take() == -1 && !done[5] && !done[8], "Repeated, hidden or directory work");
}

void testSortingAndFiltering() {
    std::vector<FileEntry> files{{L"a/take10.wav", L"take10.wav", 2, 1.5, 500},
                                 {L"a/take2.wav", L"take2.wav", 0, 5.0, 100},
                                 {L"a/take1.wav", L"take1.wav", 10, -1.0, 200},
                                 {L"a/take3.wav", L"take3.wav", 2, 1.5, 300}};
    sortFiles(files, SortColumn::Name, true);
    require(files[0].name == L"take1.wav" && files[1].name == L"take2.wav" && files[3].name == L"take10.wav",
            "Natural ascending name order failed");
    sortFiles(files, SortColumn::Name, false);
    require(files[0].name == L"take10.wav" && files[3].name == L"take1.wav", "Reverse name sort failed");
    sortFiles(files, SortColumn::Category, true);
    require(files[0].category == 0 && files[3].category == 10, "Category sort failed");
    sortFiles(files, SortColumn::Duration, true);
    require(files[0].name == L"take3.wav" && files[2].duration == 5.0 && files[3].duration < 0,
            "Duration sort/tie handling failed");
    sortFiles(files, SortColumn::Duration, false);
    require(files[0].duration == 5.0 && files.back().duration < 0, "Unknown durations should stay last when reversed");
    sortFiles(files, SortColumn::Modified, false);
    require(files.front().modified == 500 && files.back().modified == 100, "Date sort failed");
    const auto filtered = filterFiles(files, (1u << 2) | (1u << 10));
    require(filtered.size() == 3 && filtered[0].category == 2 && filtered[1].category == 2 &&
            filtered[2].category == 10, "Partial selection included an uncategorized file or changed order");
    const auto untagged = filterFiles(files, 0);
    require(untagged.size() == 1 && untagged.front().category == 0 &&
            filterFiles(files, kAllCategories).size() == files.size(), "All/none filtering failed");

    // Every combination of the ten actual colours, including both extremes.
    Settings settings;
    for (unsigned selected = 0; selected < 1024; ++selected) {
        settings.categoryMask = static_cast<uint16_t>(selected << 1);
        for (int color = 0; color <= 10; ++color) {
            FileEntry file;
            file.category = color;
            const bool show = color ? (selected & (1u << (color - 1))) != 0 : selected == 0 || selected == 1023;
            require(matches(file, settings, L"") == show, "Unexpected category visibility");
        }
        CategoryFilter filter;
        for (int color = 1; color <= 10; ++color) {
            const auto prior = settings.categoryMask;
            filter.click(settings, color, true);
            require(settings.categoryMask == (prior ^ (1u << color)), "Shift changed another colour");
            filter.click(settings, color, true);
            require(settings.categoryMask == prior, "Repeated Shift did not restore the selection");
        }
    }
    require(naturalCompare(L"take99999999999999999999999", L"take100000000000000000000000") < 0,
            "Natural sorting overflowed a long number");
    require(naturalCompare(L"take99999999999999999999998", L"take99999999999999999999999") < 0,
            "Equal-length long numeric IDs were compared incorrectly");
    require(naturalCompare(L"take00000000000000000000002b2", L"TAKE2b3") < 0 &&
                naturalCompare(L"TAKE02", L"take2") == 0,
            "Leading zeroes or case-insensitive natural sorting failed");
    require(naturalCompare(L"take!2", L"take1") < 0 && naturalCompare(L"take_2", L"take1") > 0,
            "Punctuation adjacent to numeric runs sorted incorrectly");
#ifdef _WIN32
    require(naturalCompare(L"ÄÄNI2", L"ääni10") < 0 && naturalCompare(L"ÄÄNI", L"ääni") == 0,
            "Windows Unicode case-insensitive text comparison failed");
#endif
}
void testFoldersAndDates(const fs::path& root) {
    const auto dir = root / "tree";
    fs::create_directories(dir / "Alpha" / "inside");
    fs::create_directories(dir / "Zulu");
    writeText(dir / "track.wav", "x");
    writeText(dir / "Alpha" / "inside" / "song.wav", "x");
    writeText(dir / "Alpha" / "inside" / "clip.mp4", "x");
    MetadataStore db(root / "folders.txt");
    auto& s = db.settings;
    require(!s.showFolders && s.separatePaths, "Wrong folder defaults");
    s.showFolders = true;
    s.ascending = false;
    auto result = scanDirectory(asWide(dir), db);
    require(result.files.size() == 3 && result.files[0].name == L"Zulu" && result.files[1].directory &&
                !result.files[2].directory,
            "Folders-first descending sort failed");
    auto& files=result.files;
    FolderSections sections;
    for(auto& f:files)sections.attach(f,0);
    std::vector<size_t> view;
    auto refresh=[&]{
        sortFiles(files,SortColumn::Name,false);
        sections.index(files);
        sections.flatten(files,view,[](const FileEntry&){return true;});
    };
    auto expand=[&](int row){
        auto id=files[view[row]].section;
        sections.nodes[id].expanded=true;
        auto found=scanDirectory(files[view[row]].path,db);
        for(auto& child:found.files){
            sections.attach(child,id);
            files.push_back(std::move(child));
        }
        refresh();
    };
    refresh();
    expand(1);
    require(view.size()==4 && files[view[2]].name==L"inside","Folder children were not grouped");
    expand(2);
    require(view.size()==5 && files[view[3]].name==L"song.wav" && files[view[4]].name==L"track.wav","Nested folder order failed");
    auto pinsAt=[&](int offset){
        return sections.pins(files,view,20,200,[&](int y){return (y+offset)/20;},[&](int i){return i*20-offset;});
    };
    auto pins=pinsAt(47);
    require(pins.size()==2 && pins[0].row==1 && pins[1].row==2 && pins[1].height==13,"Nested heading push-off failed");
    pins=pinsAt(70);
    require(pins.size()==1 && pins[0].height==10 && pins[0].offset==-10,"Heading escaped the section end");
    require(pinsAt(80).empty(),"Heading obscured root files");
    auto id=files[view[1]].section;
    sections.nodes[id].expanded=false;
    refresh();
    require(view.size()==3 && files[view[2]].name==L"track.wav","Collapsed folder leaked children");
    sections.nodes[id].expanded=true;
    refresh();
    require(view.size()==5,"Nested state did not survive a collapse");
    sections.flatten(files,view,[](const auto& f){return f.name==L"song.wav";});
    require(view.size()==3 && files[view[0]].name==L"Alpha","Search lost ancestor headings");
    require(scanDirectory(asWide(dir), db, MediaMode::Audio, [] { return true; }).files.empty(),
            "Scan cancellation failed");
    s.remember(asWide(dir));
    s.mode = MediaMode::Video;
    s.remember(asWide(dir / "Alpha"));
    s.muted = true;
    MetadataStore saved(db.dataFile());
    require(db.save() && saved.load() && saved.settings.pathFor(MediaMode::Audio) == asWide(dir) &&
                saved.settings.pathFor(MediaMode::Video) == asWide(dir / "Alpha") && saved.settings.showFolders &&
                saved.settings.muted,
            "Mode state persistence failed");
    s.separatePaths = false;
    s.remember(L"shared");
    require(s.pathFor(MediaMode::Audio) == L"shared" && s.pathFor(MediaMode::Video) == L"shared",
            "Shared folder failed");
    auto a = filenameStamp(L"2024-04-28 13.41.03.mp4"), b = filenameStamp(L"VID_20260417_183312.mp4");
    require(a.day == 20240428 && a.minute == 821 && b.day == 20260417 && b.minute == 1113,
            "Camera timestamp formats failed");
    require(!filenameStamp(L"20230229_120000.mp4").day && validDay(20240229) && parseClock(L"24:00") == -2,
            "Invalid date handling failed");
    DateFilter dates;
    dates.from = 1200;
    require(!dates.accepts(b) && dates.accepts({20250101, 1200}), "Time-only filtering failed");
    dates.to = 120;
    dates.first = 20240101;
    dates.last = 20250101;
    require(dates.accepts({20240101, 60}) && dates.accepts({20250101, 1210}) && !dates.accepts({20260101, 1210}) &&
                !dates.accepts(a),
            "Overnight/daily date range failed");
}
void testImages(const fs::path& root) {
    const auto dir = root / "photos";
    fs::create_directories(dir);
    for (auto name : {"cat.jpg",
                      "2.PNG",
                      "3.BmP",
                      "pic.HEIC",
                      "pic.webp",
                      "1.avif",
                      "5.gif",
                      "song.wav",
                      "movie.mp4",
                      "fake.png.txt"})
        writeText(dir / name, "test");
    MetadataStore data(root / "photos.txt");
    auto& s = data.settings;
    s.mode = MediaMode::Image;
    s.remember(asWide(dir));
    auto scan = scanDirectory(asWide(dir), data, s.mode);
    require(scan.files.size() == 7, "Image enumeration mixed file types");
    s.mode = MediaMode::Video;
    s.remember(L"video");
    s.mode = MediaMode::Audio;
    s.remember(L"audio");
    s.mode = MediaMode::Image;
    s.remember(asWide(dir));
    s.grid = false;
    auto cols = visibleColumns(s, false);
    require(cols.size() == 4 && cols[1] == SortColumn::Preview && cols.back() == SortColumn::Modified,
            "Image Details columns incorrect");
    MetadataStore saved(data.dataFile());
    require(data.save() && saved.load() && saved.settings.image() &&
                saved.settings.pathFor(MediaMode::Image) == asWide(dir) &&
                saved.settings.pathFor(MediaMode::Audio) == L"audio" &&
                saved.settings.pathFor(MediaMode::Video) == L"video",
            "Image mode or paths lost");
    writeText(root / "legacy06.txt", "ABSER 1\nS video 1\n");
    MetadataStore old(root / "legacy06.txt");
    require(old.load() && old.settings.video(), "Legacy video setting did not migrate");
}
void testBrowser(const fs::path& root) {
    BackgroundVideoLoops background;
    background.reset(5000);
    for (unsigned i = 0; i < 50; ++i)
        require(background.allowReplay(1, 5000 + (i + 1) * 1000), "Stopped before 50 background repeats");
    require(!background.allowReplay(1, 56000), "Allowed a 51st background repeat");
    background.reset(70000);
    require(background.allowReplay(900, 970000), "Skipped the protected first replay");
    require(!background.allowReplay(900, 1870000), "Time limit failed at a natural end");
    background.reset(0);
    require(background.allowReplay(20, 20000) && background.allowReplay(20, 899999) &&
            !background.allowReplay(20, 900000), "Incorrect 15-minute boundary");
    for (unsigned i = 0; i < 60; ++i)
        require(background.allowReplay(900.1, 1000000ull * (i + 1)), "Long videos must be exempt");
    const auto dir = root / "video";
    fs::create_directories(dir);
    for (auto name : {"clip2.MP4", "clip10.mov", "clip.wav", "skip.mp4.txt"})
        writeText(dir / name, "dummy");
    MetadataStore data(root / "browser.txt");
    auto& s = data.settings;
    auto scan = scanDirectory(asWide(dir), data, MediaMode::Video);
    require(scan.files.size() == 2 && scan.files[0].name == L"clip2.MP4" && scan.files[1].name == L"clip10.mov",
            "Video enumeration failed");
    require(s.pauseOnBlur && !s.autoSyncFolder && !s.retrieveThumbnails && s.animatedThumbnails && s.previewLimit == PreviewLimit::LongestSide && s.grid && s.truncate && s.showDate && s.showResolution &&
                !s.perRow && s.previewMaxSize == 320 && s.pauseThumbnails && !s.thumbnailDelay &&
                !s.previewAlwaysOnTop && !s.videoAtBottom && !s.clickToPause && !s.loopMedia && !s.japanese,
            "View defaults changed");
    require(previewHeightLimit(320, 16. / 9, PreviewLimit::LongestSide) == 180 &&
            previewHeightLimit(320, 3. / 4, PreviewLimit::LongestSide) == 320 &&
            previewHeightLimit(320, 16. / 9, PreviewLimit::Height) == 320 &&
            previewHeightLimit(320, 3. / 4, PreviewLimit::Width) == 426, "Preview dimension limit incorrect");
#ifdef _WIN32
    auto offline = dir / "clip.wav";
    require(SetFileAttributesW(offline.c_str(), FILE_ATTRIBUTE_OFFLINE), "Could not mark mixed-media fixture offline");
    s.autoSyncFolder = true;
    auto all = scanDirectory(asWide(dir), data, MediaMode::Video);
    require(all.files.size() == 2 && all.onlineFiles.size() == 1 && all.onlineFiles.front() == asWide(offline),
            "Auto-sync did not include online-only files outside the selected mode");
    s.autoSyncFolder = false;
    require(scanDirectory(asWide(dir), data, MediaMode::Video).onlineFiles.empty(), "Auto-sync must be opt-in");
    SetFileAttributesW(offline.c_str(), FILE_ATTRIBUTE_NORMAL);
#endif
    require(matches(scan.files[0], s, L"z") && matches(scan.files[0], s, foldName(L"P2")) &&
                !matches(scan.files[1], s, L"p2"),
            "Search failed");
    CategoryFilter filter;
    s.categoryMask = 6;
    filter.click(s, 3, false);
    require(s.categoryMask == 8, "Plain click did not isolate the colour");
    filter.click(s, 5, false);
    require(s.categoryMask == 32, "Changing solo failed");
    filter.click(s, 5, false);
    require(s.categoryMask == 6, "Unsolo did not restore exact mask");
    filter.click(s, 0, false);
    require(s.categoryMask == kAllCategories && matches(scan.files[0], s, L""), "Partial to all failed");
    filter.click(s, 0, false);
    require(!s.categoryMask && matches(scan.files[0], s, L""), "Clearing all must keep untagged files");
    filter.click(s, 4, false);
    filter.click(s, 4, false);
    require(!s.categoryMask, "Second click did not restore the untagged view");
    filter.click(s, 4, false);
    filter.click(s, 3, true);
    require(s.categoryMask == 24 && filter.solo == -1, "Shift did not extend the isolated set");
    filter.click(s, 3, true);
    filter.click(s, 4, false);
    require(s.categoryMask == kAllCategories, "Selecting the only checked colour left the view stuck");
    filter.click(s, 4, false);
    filter.click(s, 0, false);
    require(s.categoryMask == kAllCategories && filter.solo == -1, "Select all kept a stale solo state");
    filter.click(s, 1, true);
    require(!matches(scan.files[0], s, L""), "Uncategorized files must be hidden in partial selections");
    require(visibleColumns(s, false).size() == 4 && visibleColumns(s, true).size() == 5, "Unexpected audio columns");
    s.columns &= ~1u;
    require(matches(scan.files[0], s, L""), "Hidden categories still filter files");
    s.mode = MediaMode::Video;
    s.grid = false;
    s.previewLimit = PreviewLimit::Width;
    s.autoSyncFolder = true;
    s.retrieveThumbnails = true;
    s.animatedThumbnails = false;
    s.pauseThumbnails = false;
    s.thumbnailDelay = 76;
    s.previewAlwaysOnTop = s.videoAtBottom = s.clickToPause = s.loopMedia = s.japanese = true;
    s.truncate = false;
    s.showDate = false;
    s.showResolution = false;
    s.perRow = 3;
    s.previewMaxSize = 253;
    s.videoSize = {false, 315};
    data.setLabel(asWide(dir), 1, L"  Good \"takes\" 日本語  ");
    data.setLabel(asWide(root), 1, L"Discard");
    data.setLabel(asWide(root), 10, L"Reset");
    data.setLabel(asWide(root), 10, L" ");
    s.lastColor = 8;
    s.alignNameRight = true;
    s.alignDateRight = true;
    s.pauseOnBlur = false;
    auto cols = visibleColumns(s, true);
    require(cols.size() == 5 && cols[0] == SortColumn::Preview && cols[1] == SortColumn::Name &&
                cols[2] == SortColumn::Status,
            "Video columns failed");
    for (int i = 0; i < 14; ++i)
        s.visit(L"folder" + std::to_wstring(i));
    s.visit(L"Folder9");
    require(s.recent.size() == 10 && s.recent[0] == L"Folder9" && s.recent.back() == L"folder4",
            "Recent order or dedup failed");
    s.saved = {L"C:\\folder", L"D:\\日本語"};
    require(s.savedIndex(L"c:\\Folder") == 0, "Saved path case mismatch");
    MetadataStore restored(data.dataFile());
    require(data.save() && restored.load(), "Settings save failed");
    auto& r = restored.settings;
    require(!r.videoSize.enlarged && r.videoSize.height == 315, "Collapse or a temporary cap lost the chosen height");
    require(r.previewMaxSize == 253 && restored.labelsFor(asWide(dir / "."))[1] == L"Good \"takes\" 日本語" &&
                restored.labelsFor(asWide(root))[1] == L"Discard" && restored.labelsFor(asWide(root))[10].empty() &&
                restored.labelsFor(asWide(dir / "other"))[1].empty(),
            "Folder labels or player height did not round-trip");
    writeText(root / "old.txt", "ABSER 1\nS perRow 1\nS videoMaxHeight 10000\nS autoSync 1\nS autoScale 1\nS showName 0\n");
    MetadataStore legacy(root / "old.txt");
    require(legacy.load() && !legacy.settings.perRow && legacy.settings.previewMaxSize == kMaxVideoHeight,
            "Invalid height or retired one-column setting was not normalized");
    require(!legacy.settings.autoSyncFolder && legacy.settings.previewLimit == PreviewLimit::LongestSide,
            "Old opt-in selection sync must not enable bulk sync");
    require(!legacy.settings.videoSize.enlarged && !legacy.settings.videoSize.height,
            "Older settings should default to normal size");
    writeText(root / "old.txt", "ABSER 1\nS videoSize 1 -50\nS videoSize 2 320\nS videoSize 1 999999\n");
    require(legacy.load() && !legacy.settings.videoSize.enlarged && !legacy.settings.videoSize.height,
            "Invalid player size was accepted");
    require(r.saved == s.saved && r.recent == s.recent && r.columns == s.columns && r.video() && !r.grid &&
                r.previewLimit == PreviewLimit::Width && r.autoSyncFolder && r.retrieveThumbnails && !r.animatedThumbnails && !r.truncate && !r.showDate && !r.showResolution && r.perRow == 3 &&
                r.lastColor == 8 && r.alignNameRight && r.alignDateRight && !r.pauseOnBlur &&
                !r.pauseThumbnails && r.thumbnailDelay == 76 && r.previewAlwaysOnTop && r.videoAtBottom && r.clickToPause && r.loopMedia && r.japanese,
            "View preferences not restored");
    require(gridColumns(264, 264, 520, 0) == 1 && gridColumns(527, 264, 520, 0) == 1 &&
                gridColumns(528, 264, 520, 0) == 2 && gridColumns(2800, 264, 520, 0) == 10 &&
                gridColumns(320, 264, 520, 3) == 3 && gridColumns(1700, 264, 520, 2) == 4 &&
                gridColumns(1700, 264, 520, 1) == 6,
            "Responsive grid incorrect");
    auto measure = [](const std::wstring& v) { return static_cast<int>(v.size()); };
    auto name = abbreviate(L"VeryVeryLongName.mp4", 11, measure);
    require(name == L"VeryV\u2026e.mp4", "Middle truncation incorrect");
    const auto location = locationLabel(L"C:\\Users\\Me\\Edits\\今日 & 夜\\");
    require(location.name == L"今日 & 夜" && location.parent == L"C:\\Users\\Me\\Edits\\",
            "Saved folder should precede its parent");
    const auto network = locationLabel(L"\\\\server\\share\\Music");
    require(network.name == L"Music" && network.parent == L"\\\\server\\share\\", "UNC location split incorrectly");
    const auto drive = locationLabel(L"D:\\");
    require(drive.name == L"D:\\" && drive.parent.empty(), "Drive root needs its own label");
    require(locationLabel(L"Final").name == L"Final" && locationLabel(L"C:/a/b/").parent == L"C:/a/",
            "Relative or slash-delimited folder label incorrect");
    auto path = abbreviate(L"C:\\very-long-root-name\\next\\folder\\end", 24, measure, true);
    require(path.size() <= 24 && path.find(L"C:\\very") == 0 && path.substr(path.size() - 10) == L"folder\\end",
            "Path truncation incorrect");
#ifdef _WIN32
    require(recallRequired(0x400000) && recallRequired(0x40000) && recallRequired(FILE_ATTRIBUTE_OFFLINE) &&
                !recallRequired(0x100000) && !recallRequired(INVALID_FILE_ATTRIBUTES) &&
                cloudAttributes(FILE_ATTRIBUTE_REPARSE_POINT, 0x9000301a),
            "Cloud placeholder attributes misclassified");
#endif
}
} // namespace

int main() {
    try {
        Fixture fixture;
        testEnumerationAndInput(fixture.root);
        testMetadataRoundtrip(fixture.root);
        testResolution();
        testNoteLimit(fixture.root);
        testMultipleWindows(fixture.root);
        testSavedLocations(fixture.root);
        testDamagedMetadata(fixture.root);
        testThumbnailQueue();
        testSortingAndFiltering();
        testBrowser(fixture.root);
        testImages(fixture.root);
        testFoldersAndDates(fixture.root);
        std::cout << "Catalog tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Catalog test failed: " << error.what() << '\n';
        return 1;
    }
}
