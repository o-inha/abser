#include "video.h"
#include "clip.h"
#include <cmath>
#include <iostream>
#include <objbase.h>

using namespace abser;
namespace {
void pump(int ms) {
    auto end = GetTickCount64() + ms;
    do {
        MSG m{};
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        Sleep(5);
    } while (GetTickCount64() < end);
}
void waitPlayback(VideoPlayer& player) {
    auto end = GetTickCount64() + 8000;
    while (GetTickCount64() < end) {
        pump(15);
        auto status = player.snapshot();
        if (status.state == AudioState::Error) {
            std::wcerr << status.error << L'\n';
            throw std::runtime_error("Windows Media Engine reported an error");
        }
        if (status.state == AudioState::Playing && status.positionSeconds > 0.06 && player.frameReady()) {
            if (std::abs(status.durationSeconds - 6) > .15 || std::abs(player.aspect() - 16. / 9) > .01)
                throw std::runtime_error("MP4 duration or aspect ratio incorrect");
            return;
        }
    }
    throw std::runtime_error("Windows did not start video");
}
void run(HWND surface, const std::filesystem::path& path) {
    VideoPlayer player;
    player.play(surface, path.wstring(), .45f);
    waitPlayback(player);
    player.pause();
    player.pause();
    pump(180);
    auto first = player.snapshot();
    pump(220);
    auto second = player.snapshot();
    if (second.state != AudioState::Paused || std::abs(second.positionSeconds - first.positionSeconds) > .1)
        throw std::runtime_error("Paused video advanced");
    player.seek(2.5);
    pump(320);
    second = player.snapshot();
    if (second.state != AudioState::Paused || std::abs(second.positionSeconds - 2.5) > .15)
        throw std::runtime_error("Paused seek did not keep the requested position");
    player.togglePause();
    player.setVolume(.2f);
    pump(250);
    if (player.snapshot().positionSeconds <= second.positionSeconds)
        throw std::runtime_error("Video failed to resume in place");
    player.setLoop(true);
    for (bool foreground : {true, false, false, true}) {
        player.setActive(foreground);
        player.seek(5.5);
        bool nearEnd = false, wrapped = false;
        const auto deadline = GetTickCount64() + 2500;
        while (GetTickCount64() < deadline) {
            pump(10);
            auto state = player.snapshot();
            if (state.path != path.wstring() || state.state != AudioState::Playing || !player.frameReady())
                throw std::runtime_error("Video lost playback or its frame during loop");
            if (state.positionSeconds > 5) nearEnd = true;
            if (nearEnd && state.positionSeconds > .03 && state.positionSeconds < 1) {
                wrapped = true;
                break;
            }
        }
        if (!wrapped) throw std::runtime_error("Video never looped to the beginning");
    }
    player.setLoop(false);
    player.seek(5.6);
    pump(850);
    if (player.snapshot().state != AudioState::Finished)
        throw std::runtime_error("Disabling video loop did not stop at EOF");
    player.play(surface, path.wstring() + L".missing", .3f);
    player.play(surface, path.wstring(), .3f);
    waitPlayback(player);
    player.stop();
    if (player.snapshot().state != AudioState::Stopped || player.frameReady())
        throw std::runtime_error("Video stop failed");
}
} // namespace
int main() {
    if (FAILED(OleInitialize(nullptr)))
        return 1;
    auto path =
        std::filesystem::temp_directory_path() / (L"Abser # " + std::to_wstring(GetCurrentProcessId()) + L".mp4");
    HWND surface = CreateWindowW(L"STATIC",
                                 L"Media test",
                                 WS_VISIBLE | WS_OVERLAPPEDWINDOW,
                                 60,
                                 60,
                                 360,
                                 240,
                                 nullptr,
                                 nullptr,
                                 nullptr,
                                 nullptr);
    int result = 1;
    try {
        makeVideo(path);
        run(surface, path);
        std::cout << "Native MP4 start, duration, aspect, pause, resume, rapid switch, stop passed.\n";
        result = 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
    }
    DestroyWindow(surface);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    OleUninitialize();
    return result;
}
