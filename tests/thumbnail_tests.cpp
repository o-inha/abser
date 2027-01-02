#include "cloud.h"
#include "temporary_thumbnails.h"
#include <fstream>
#include <objidl.h>
#include <gdiplus.h>
#include <iostream>
#include <stdexcept>
#ifdef _MSC_VER
#include "media_jobs.h"
#include <winternl.h>
#include <cfapi.h>
#endif

using namespace abser::thumb;
namespace fs = std::filesystem;
static void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
static Bitmap smallBitmap() {
    DWORD pixels[32 * 16]{};
    for (auto& pixel : pixels)
        pixel = 0xff70bc30;
    return Bitmap(CreateBitmap(32, 16, 1, 32, pixels));
}
static void basics(const Path& root) {
    State state{1, 2, 3, 2000, 44, 0, 0, true, true};
    check(state.eligible() && state.unchanged(state), "clean online-only state");
    auto changed = state;
    changed.bytes = 1;
    check(!changed.eligible(), "partial data must not be evicted");
    changed = state;
    changed.pin = 1;
    check(!changed.eligible() && !changed.unchanged(state), "pinned");
    changed = state;
    changed.clean = false;
    check(!changed.eligible() && !changed.unchanged(state), "dirty");
    changed = state;
    changed.id++;
    check(!changed.unchanged(state), "replacement");
    changed = state;
    changed.modified++;
    check(!changed.unchanged(state), "modified");
    check(!fits(0, 2000) && !fits(reserve + 1999, 2000) && fits(reserve + 2000, 2000), "disk reserve");
    auto source = root / L"日本語.mp4", cache = root / "cache";
    std::ofstream(source) << "local data";
    const auto key = cacheFile(cache, source.wstring());
    check(!key.empty() && !read(key), "empty cache");
    auto image = smallBitmap();
    check(save(key, image.get()), "create JPEG");
    check(!readDuration(key) && !readPixels(key), "empty metadata cache");
    check(savePixels(key, {2160,3840}) && readPixels(key).exact() == L"2160 × 3840", "persistent source dimensions");
    check(saveDuration(key, 123.45) && readDuration(key).value_or(0) == 123.45, "persistent duration cache");
    check(saveDuration(key, -1) && readDuration(key).value_or(0) == -1, "negative probe result cache");
    check(saveDuration(key, 123.45), "restore duration");
    auto restored = read(cacheFile(cache, source.wstring()));
    BITMAP bm{};
    check(restored && GetObjectW(restored.get(), sizeof(bm), &bm) && bm.bmWidth == 32 && bm.bmHeight == 16,
          "persistent cache didn't restore a valid bitmap");
    const auto legacy = cache / key.filename().wstring().substr(33);
    auto duration = key, oldDuration = legacy;
    duration.replace_extension(L".duration");
    oldDuration.replace_extension(L".duration");
    fs::rename(key, legacy);
    fs::rename(duration, oldDuration);
    check(cacheFile(cache, source.wstring()) == key && read(key) && readDuration(key) == 123.45 &&
          !fs::exists(legacy) && !fs::exists(oldDuration), "older preview and duration were not adopted");
    std::ofstream(source, std::ios::app) << " more";
    check(key != cacheFile(cache, source.wstring()) && !readDuration(cacheFile(cache, source.wstring())) &&
          !readPixels(cacheFile(cache, source.wstring())),
          "stale thumbnail or metadata key for changed file");
    std::ofstream(cache / "unrelated.jpg") << "keep";
    trim(cache, 0);
    check(fs::exists(cache / "unrelated.jpg") && !fs::exists(key) && !readDuration(key) && !readPixels(key),
          "trim must touch only cache entries");
    std::atomic<bool> cancel{false}, keep{false};
    bool extracted = false;
    SetFileAttributesW(source.c_str(), FILE_ATTRIBUTE_OFFLINE);
    auto result = retrieve(cache, source.wstring(), cancel, keep, [&] {
        extracted = true;
        return smallBitmap();
    });
    check(!extracted && !result.image && result.warning.empty() && fs::file_size(source) == 15,
          "an offline attribute alone must not trigger retrieval");
    SetFileAttributesW(source.c_str(), FILE_ATTRIBUTE_NORMAL);
    fs::create_directories(root / "sub");
    auto child = root / "sub" / source.filename();
    fs::copy_file(source, child);
    const auto directKey = cacheFile(cache, source.wstring());
    const auto childKey = cacheFile(cache, child.wstring());
    check(save(directKey, image.get()) && saveDuration(directKey, 7) && savePixels(directKey, {1920,1080}) && save(childKey, image.get()) &&
          saveDuration(childKey, 8), "seed folder cache");
    auto size = cacheSize(cache);
    check(size.ok && size.bytes == fs::file_size(directKey) + fs::file_size(childKey) + 2 * sizeof(double) + sizeof(abser::PixelSize),
          "cache size must count only Abser entries");
    auto remaining = clearCache(cache, root);
    check(remaining.ok && !read(directKey) && !readDuration(directKey) && !readPixels(directKey) && read(childKey) &&
          readDuration(childKey) == 8 && remaining.bytes == fs::file_size(childKey) + sizeof(double),
          "folder clear crossed into a subfolder");
    remaining = clearCache(cache);
    check(remaining.ok && remaining.bytes == 0 && !read(childKey) && !readDuration(childKey) &&
          fs::exists(cache / "unrelated.jpg") && fs::exists(source) && fs::exists(child), "unsafe cache clear");
}

#ifdef _MSC_VER
// Tiny isolated sync provider. No accounts, network traffic or user files.
static std::atomic<int> requests{0};
static std::atomic<bool> withholdData{false};
static std::atomic<int> allowedRequests{-1};
static void CALLBACK supply(const CF_CALLBACK_INFO* info, const CF_CALLBACK_PARAMETERS* parameters) {
    static BYTE bytes[4096]{};
    const int number = ++requests;
    while (allowedRequests >= 0 && number > allowedRequests) Sleep(5);
    if (withholdData) return; // Leave the request pending for the cancellation test.
    CF_OPERATION_INFO op{};
    op.StructSize = sizeof(op);
    op.Type = CF_OPERATION_TYPE_TRANSFER_DATA;
    op.ConnectionKey = info->ConnectionKey;
    op.TransferKey = info->TransferKey;
    op.RequestKey = info->RequestKey;
    CF_OPERATION_PARAMETERS params{};
    params.ParamSize = FIELD_OFFSET(CF_OPERATION_PARAMETERS, TransferData) + sizeof(params.TransferData);
    params.TransferData.Buffer = bytes;
    params.TransferData.Offset = parameters->FetchData.RequiredFileOffset;
    params.TransferData.Length = parameters->FetchData.RequiredLength;
    CfExecute(&op, &params);
}
// Hold each transfer at the provider so status checks don't depend on disk speed.
static void downloadQueue(const Path& dir) {
    abser::MediaJobs jobs;
    struct Release {
        ~Release() { allowedRequests = -1; abser::tr::japanese = false; }
    } release;
    const auto first = (dir / L"first.bin").wstring();
    const auto second = (dir / L"second.bin").wstring();
    const int before = requests;
    allowedRequests = before;
    std::vector<abser::DownloadResult> results;
    std::vector<abser::PreviewMetadata> durations;
    auto waitFor = [&](auto ready, const char* message) {
        const auto deadline = GetTickCount64() + 5000;
        do {
            jobs.collect(results, durations);
            if (ready()) return;
            Sleep(5);
        } while (GetTickCount64() < deadline);
        check(false, message);
    };
    auto label = [&](const std::wstring& path) {
        const auto* text = jobs.activityLabel(path);
        return std::wstring(text ? text : L"");
    };
    jobs.download(first);
    check(label(first) == L"Downloading", "idle download should not flash Waiting");
    waitFor([&] { return requests > before && label(first) == L"Downloading"; }, "first transfer never started");
    jobs.download(second);
    jobs.download(second);
    check(label(second) == L"Waiting" && jobs.activity().find(L"first.bin") != std::wstring::npos,
          "queued file must be visible immediately without replacing the active transfer");
    abser::tr::japanese = true;
    check(label(second) == L"待機中" && label(first) == L"ダウンロード中", "Japanese download labels");
    abser::tr::japanese = false;
    allowedRequests = before + 1;
    waitFor([&] { return label(first).empty() && label(second) == L"Downloading"; }, "queue did not advance");
    allowedRequests = -1;
    waitFor([&] { return !jobs.busy(); }, "downloads did not finish");
    check(label(second).empty() && results.size() == 2 && results[0].success && results[1].success &&
          results[0].path == first && results[1].path == second, "download order, duplicate handling or cleanup");
}
static void runCloudBrowser(const Path& executable, const Path& dir, bool restore) {
    const auto metadata = dir.parent_path() / L"settings.txt";
    std::ofstream(metadata) << (restore
        ? "ABSER 1\nS mode 1\nS grid 1\nS retrieveThumbnails 1\nS animatedThumbnails 0\n"
        : "ABSER 1\nS autoSyncFolder 1\n");
    auto command = L"\"" + executable.wstring() + L"\" --smoke-test-data \"" +
                   metadata.wstring() + L"\" \"" + dir.wstring() + L"\"";
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    const int before = requests;
    withholdData = true;
    check(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                         nullptr, nullptr, &startup, &process), "launch sync cancellation test");
    struct Cleanup {
        HANDLE child;
        ~Cleanup() {
            if (WaitForSingleObject(child, 0) == WAIT_TIMEOUT) {
                TerminateProcess(child, 91);
                WaitForSingleObject(child, 1000);
            }
            CloseHandle(child);
            withholdData = false;
        }
    } cleanup{process.hProcess};
    CloseHandle(process.hThread);
    const auto deadline = GetTickCount64() + 7000;
    HWND window = nullptr;
    do {
        while ((window = FindWindowExW(nullptr, window, L"AbserWindow", nullptr)) != nullptr) {
            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            if (pid == process.dwProcessId) break;
        }
        if (window) break;
        Sleep(10);
    } while (GetTickCount64() < deadline);
    check(window != nullptr, "missing cloud test window");
    if (restore) {
        auto query = [&](int id) { return SendMessageW(window, WM_APP + 5, id, 0); };
        while ((!query(4) || query(30) != 12500) && GetTickCount64() < deadline) Sleep(20);
        check(query(4) && query(30) == 12500 && query(6) && query(22), "fresh process lost the online-only preview");
        Sleep(1000); // Allow the automatic queue to run past its 500 ms delay.
        check(requests == before && !query(24) && query(4) && query(6), "restart re-downloaded cached video");
    } else {
        while (requests == before && GetTickCount64() < deadline) Sleep(10);
        check(requests > before, "no pending sync request before close");
    }
    check(window && PostMessageW(window, WM_CLOSE, 0, 0), "close syncing instance");
    DWORD status = STILL_ACTIVE;
    check(WaitForSingleObject(process.hProcess, 5000) == WAIT_OBJECT_0 &&
          GetExitCodeProcess(process.hProcess, &status) && !status, "process failed to exit during cloud sync");
}
static int provider(const Path& root, const Path& executable) {
    if (!abser::cloudApi()) return 77;
    const auto dir = root / L"provider", cache = root / L"Thumbnails", path = dir / L"sample.mp4";
    fs::create_directory(dir);
    CF_SYNC_REGISTRATION reg{};
    reg.StructSize = sizeof(reg);
    reg.ProviderName = L"Abser isolated thumbnail test";
    reg.ProviderVersion = L"1";
    reg.SyncRootIdentity = dir.c_str();
    reg.SyncRootIdentityLength = DWORD(dir.wstring().size() * sizeof(wchar_t));
    CF_SYNC_POLICIES policy{};
    policy.StructSize = sizeof(policy);
    policy.Hydration.Primary = CF_HYDRATION_POLICY_FULL;
    policy.Hydration.Modifier = CF_HYDRATION_POLICY_MODIFIER_AUTO_DEHYDRATION_ALLOWED;
    policy.Population.Primary = CF_POPULATION_POLICY_ALWAYS_FULL;
    auto hr = CfRegisterSyncRoot(dir.c_str(), &reg, &policy, CF_REGISTER_FLAG_NONE);
    if (FAILED(hr)) {
        std::cerr << "Cloud Files filter unavailable: " << std::hex << hr << '\n';
        return 77;
    }
    struct Unregister {
        Path dir;
        ~Unregister() { CfUnregisterSyncRoot(dir.c_str()); }
    } registration{dir};
    CF_CALLBACK_REGISTRATION callbacks[] = {{CF_CALLBACK_TYPE_FETCH_DATA, supply}, CF_CALLBACK_REGISTRATION_END};
    CF_CONNECTION_KEY key{};
    check(SUCCEEDED(CfConnectSyncRoot(dir.c_str(), callbacks, nullptr, CF_CONNECT_FLAG_NONE, &key)), "connect");
    struct Disconnect {
        CF_CONNECTION_KEY key;
        ~Disconnect() { CfDisconnectSyncRoot(key); }
    } connection{key};
    CF_PLACEHOLDER_CREATE_INFO file{};
    file.RelativeFileName = L"sample.mp4";
    file.FsMetadata.BasicInfo.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    file.FsMetadata.FileSize.QuadPart = 4096;
    file.FileIdentity = "sample";
    file.FileIdentityLength = 6;
    file.Flags = CF_PLACEHOLDER_CREATE_FLAG_MARK_IN_SYNC;
    check(SUCCEEDED(CfCreatePlaceholders(dir.c_str(), &file, 1, CF_CREATE_FLAG_NONE, nullptr)) &&
              SUCCEEDED(file.Result),
          "create placeholder");
    auto h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    alignas(CF_PLACEHOLDER_STANDARD_INFO) BYTE buffer[8192]{};
    DWORD returned = 0;
    hr = CfGetPlaceholderInfo(h, CF_PLACEHOLDER_INFO_STANDARD, buffer, sizeof(buffer), &returned);
    const auto& state = *reinterpret_cast<const CF_PLACEHOLDER_STANDARD_INFO*>(buffer);
    std::cerr << "Initial info " << std::hex << hr << std::dec << " bytes " << returned << " pin " << state.PinState
              << " synced " << state.InSyncState << " on disk " << state.OnDiskDataSize.QuadPart
              << " flags " << GetFileAttributesW(path.c_str()) << "\n";
    CloseHandle(h);
    std::atomic<bool> cancel{false}, keep{false};
    auto extract = [&] {
        check(!abser::recallRequired(GetFileAttributesW(path.c_str())), "extraction before hydration");
        return smallBitmap();
    };
    auto result = retrieve(cache, path.wstring(), cancel, keep, extract, smallBitmap);
    check(result.image && requests == 0 && abser::recallRequired(GetFileAttributesW(path.c_str())),
          "a Windows thumbnail cache hit must bypass every file transfer");
    check(read(cacheFile(cache, path.wstring())) != nullptr, "Shell cache hit was not saved in Abser's cache");
    bool probed = false;
    auto duration = [&] {
        check(!abser::recallRequired(GetFileAttributesW(path.c_str())), "metadata accessed before hydration");
        probed = true;
        return 12.5;
    };
    result = retrieve(cache, path.wstring(), cancel, keep, extract, smallBitmap, {}, duration);
    check(probed && result.duration.value_or(-1) == 12.5 && requests > 0 &&
          abser::recallRequired(GetFileAttributesW(path.c_str())), "cached thumbnail with missing duration");
    const int metadataTransfers = requests;
    probed = false;
    bool shellConsulted = false;
    result = retrieve(cache, path.wstring(), cancel, keep, extract, [&] {
        shellConsulted = true;
        return Bitmap{};
    }, {}, duration);
    check(result.image && !shellConsulted && !probed && result.duration.value_or(-1) == 12.5 && requests == metadataTransfers,
          "cached metadata should not transfer file");
    trim(cache, 0);
    result = retrieve(cache, path.wstring(), cancel, keep, extract, {}, {}, duration);
    check(result.duration.value_or(-1) == 12.5, "duration was not extracted alongside thumbnail");
    std::wcerr << L"requests " << requests.load() << L" flags " << GetFileAttributesW(path.c_str()) << L" "
               << result.warning << L"\n";
    check(result.image && requests > 0 && result.warning.empty() &&
              abser::recallRequired(GetFileAttributesW(path.c_str())),
          "online-only -> local -> online-only");
    const int first = requests;
    result = retrieve(cache, path.wstring(), cancel, keep, extract);
    check(result.image && requests == first, "repeated download instead of cache hit");
    trim(cache, 0);
    result = retrieve(cache, path.wstring(), cancel, keep, [&] {
        cancel = true;
        return Bitmap{};
    });
    check(!result.image && result.warning.empty() && requests > first &&
              abser::recallRequired(GetFileAttributesW(path.c_str())),
          "cancelling during extraction must still return the file to online-only");
    cancel = false;
    const int afterCancel = requests;
    result = retrieve(cache, path.wstring(), cancel, keep, [&] {
        keep = true;
        return extract();
    });
    check(result.image && requests > afterCancel && !abser::recallRequired(GetFileAttributesW(path.c_str())),
          "manual download must stay local");
    // A normal local preview and metadata probe must survive a provider
    // eviction and an entirely new Abser process with retrieval enabled.
    trim(cache, 0);
    const auto previewKey = cacheFile(cache, path.wstring());
    check(loadPreview(previewKey, path.wstring(), extract) &&
          abser::cloudVideoDuration(cache, path.wstring(), false, 12.5) == 12.5, "cache local cloud video");
    h = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    LARGE_INTEGER all{};
    all.QuadPart = -1;
    hr = CfDehydratePlaceholder(h, {}, all, {}, nullptr);
    CloseHandle(h);
    check(SUCCEEDED(hr) && abser::recallRequired(GetFileAttributesW(path.c_str())), "make online-only");
    check(cacheFile(cache, path.wstring()) == previewKey && read(previewKey) && readDuration(previewKey) == 12.5,
          "availability change invalidated a matching preview");
    if (!executable.empty()) runCloudBrowser(executable, dir, true);
    for (const auto* name : {L"first.bin", L"second.bin"}) {
        file.RelativeFileName = name;
        file.FileIdentity = name;
        file.FileIdentityLength = DWORD(wcslen(name) * sizeof(wchar_t));
        check(SUCCEEDED(CfCreatePlaceholders(dir.c_str(), &file, 1, CF_CREATE_FLAG_NONE, nullptr)) &&
              SUCCEEDED(file.Result), "create download queue placeholder");
    }
    downloadQueue(dir);
    if (!executable.empty()) {
        file.RelativeFileName = L"pending.bin";
        file.FileIdentity = "pending";
        file.FileIdentityLength = 7;
        check(SUCCEEDED(CfCreatePlaceholders(dir.c_str(), &file, 1, CF_CREATE_FLAG_NONE, nullptr)) &&
              SUCCEEDED(file.Result), "create pending placeholder");
        runCloudBrowser(executable, dir, false);
    }
    return 0;
}
#endif
#ifdef _MSC_VER
int wmain(int argc, wchar_t** argv) {
#else
int main() {
#endif
    auto root = fs::temp_directory_path() / (L"Abser-thumbnails-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                             std::to_wstring(GetTickCount64()));
    if (!fs::create_directory(root)) return 1;
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) return 1;
    int code = 0;
    try {
#ifdef _MSC_VER
        if (argc > 1)
            code = provider(root, argc > 2 ? Path(argv[2]) : Path{});
        else
#endif
            basics(root);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        code = 1;
    }
    Gdiplus::GdiplusShutdown(token);
    std::error_code ec;
    fs::remove_all(root, ec);
    return code;
}
