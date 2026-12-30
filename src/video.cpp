#include "localization.h"
#include "video.h"
#include "video_loop.h"
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfmediaengine.h>
#include <shlwapi.h>
#include "video_output.h"
#include <commctrl.h>
#include <wrl/client.h>
#include <cmath>
#include <algorithm>
#include <atomic>
#include <vector>

namespace abser {
using Microsoft::WRL::ComPtr;
namespace {
// Reading the engine's live properties on the UI timer avoids stale events
// from a file that has already been replaced. Never block a decoder callback.
class EngineEvents final : public IMFMediaEngineNotify {
    std::atomic<ULONG> refs{1};

  public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (id != IID_IUnknown && id != __uuidof(IMFMediaEngineNotify))
            return E_NOINTERFACE;
        *out = static_cast<IMFMediaEngineNotify*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        auto count = --refs;
        if (!count)
            delete this;
        return count;
    }
    HRESULT STDMETHODCALLTYPE EventNotify(DWORD event, DWORD_PTR data, DWORD) override {
        if (event == MF_MEDIA_ENGINE_EVENT_NOTIFYSTABLESTATE && data)
            SetEvent(reinterpret_cast<HANDLE>(data));
        return S_OK;
    }
};
} // namespace

struct VideoPlayer::Impl {
    ComPtr<IMFMediaEngine> engine;
    VideoOutput output;
    // Run only while frames advance. Paused seeks restart the timer until
    // the requested frame is ready. Resizes and repaints need just one blit.
    bool pumping = false;
    static constexpr UINT_PTR playbackTimer = 0xAB55;
    void monitor(bool enable) {
        if (pumping == enable || !surface) return;
        if (enable) pumping = SetTimer(surface, playbackTimer, 15, nullptr) != 0;
        else {
            KillTimer(surface, playbackTimer);
            pumping = false;
        }
    }
    void render(bool force) {
        if (!frame || !engine || !surface) return;
        if (!force && IsIconic(GetAncestor(surface, GA_ROOTOWNER))) return;
        const bool frozen = paused && engine->IsPaused() && !engine->IsSeeking();
        output.present(surface, engine.Get(), force || frozen);
        if (frozen) monitor(false);
    }
    static LRESULT CALLBACK display(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
        auto& self = *reinterpret_cast<Impl*>(data);
        if (msg == WM_NCDESTROY) {
            self.monitor(false);
            RemoveWindowSubclass(hwnd, display, id);
            self.surface = nullptr;
        } else if (msg == WM_TIMER && w == playbackTimer) {
            if (self.pumping) self.render(false);
            return 0;
        } else if (msg == WM_PAINT && self.frame) {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            self.render(true);
            EndPaint(hwnd, &ps);
            return 0;
        } else if (msg == WM_ERASEBKGND && self.frame) return 1;
        return DefSubclassProc(hwnd, msg, w, l);
    }
    HMODULE platform = nullptr;
    HWND surface{};
    bool started = false, paused = false, frame = false, looping = false;
    bool active = true, replayPending = false;
    BackgroundVideoLoops background;
    AudioSnapshot status;
    double aspect = 16.0 / 9;
    ~Impl() {
        close();
        if (started) {
            auto shutdown = reinterpret_cast<decltype(&MFShutdown)>(GetProcAddress(platform, "MFShutdown"));
            if (shutdown)
                shutdown();
        }
        if (platform)
            FreeLibrary(platform);
    }
    void close() {
        monitor(false);
        if (surface) RemoveWindowSubclass(surface, display, playbackTimer);
        surface = nullptr;
        if (engine) {
            engine->Pause();
            engine->Shutdown();
        }
        engine.Reset();
        output = {};
        status = {};
        frame = false;
        paused = false;
        replayPending = false;
        aspect = 16.0 / 9;
    }
    HRESULT initialize(HWND hwnd) {
        if (engine)
            return S_OK;
        output = {};
        surface = hwnd;
        if (!platform)
            platform = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!platform)
            return E_NOINTERFACE;
        auto start = reinterpret_cast<decltype(&MFStartup)>(GetProcAddress(platform, "MFStartup"));
        auto attributes =
            reinterpret_cast<decltype(&MFCreateAttributes)>(GetProcAddress(platform, "MFCreateAttributes"));
        if (!start || !attributes)
            return E_NOINTERFACE;
        if (!started) {
            if (FAILED(start(MF_VERSION, MFSTARTUP_FULL)))
                return E_FAIL;
            started = true;
        }
        ComPtr<IMFAttributes> attrs;
        ComPtr<IMFMediaEngineClassFactory> factory;
        ComPtr<IMFMediaEngineNotify> events;
        events.Attach(new EngineEvents);
        HRESULT hr = attributes(&attrs, 3);
        if (SUCCEEDED(hr))
            hr = attrs->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, events.Get());
        if (SUCCEEDED(hr))
            hr = output.initialize(hwnd, platform, attrs.Get());
        if (SUCCEEDED(hr))
            hr = CoCreateInstance(
                CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        if (SUCCEEDED(hr))
            hr = factory->CreateInstance(0, attrs.Get(), &engine);
        if (SUCCEEDED(hr)) {
            if (!SetWindowSubclass(hwnd, display, playbackTimer, reinterpret_cast<DWORD_PTR>(this))) {
                close();
                return E_FAIL;
            }
            engine->SetPreload(MF_MEDIA_ENGINE_PRELOAD_AUTOMATIC);
            engine->SetLoop(looping && active);
        }
        return hr;
    }
    void error(HRESULT hr, const wchar_t* reason) {
        if (engine)
            engine->Pause();
        wchar_t code[24];
        swprintf(code, 24, L" (0x%08X)", static_cast<unsigned>(hr));
        monitor(false);
        status.state = AudioState::Error;
        status.error = std::wstring(reason) + code;
        frame = false;
    }
};

VideoPlayer::VideoPlayer() : impl_(std::make_unique<Impl>()) {
}
VideoPlayer::~VideoPlayer() = default;
void VideoPlayer::play(HWND surface, const std::wstring& path, float volume) {
    auto& p = *impl_;
    if (p.engine)
        p.engine->Pause();
    p.monitor(false);
    p.status = {path, L"", AudioState::Loading, -1, 0};
    p.background.reset(GetTickCount64());
    p.replayPending = false;
    p.paused = false;
    p.frame = false;
    HRESULT hr = p.initialize(surface);
    if (FAILED(hr)) {
        p.error(hr, tr::mediaSupport());
        return;
    }
    // Escapes literal '#', '%', spaces and UNC paths for SetSource.
    DWORD length = static_cast<DWORD>(path.size() * 4 + 32);
    std::vector<wchar_t> uri(length);
    hr = UrlCreateFromPathW(path.c_str(), uri.data(), &length, 0);
    if (SUCCEEDED(hr)) {
        BSTR url = SysAllocString(uri.data());
        p.engine->SetVolume(volume);
        hr = url ? p.engine->SetSource(url) : E_OUTOFMEMORY;
        SysFreeString(url);
    }
    if (SUCCEEDED(hr))
        hr = p.engine->Play();
    if (FAILED(hr))
        p.error(hr, tr::openVideo());
}
void VideoPlayer::stop() {
    impl_->close();
}
void VideoPlayer::pause() {
    auto& p = *impl_;
    if (!p.engine || (p.status.state != AudioState::Playing && p.status.state != AudioState::Loading))
        return;
    p.paused = true;
    p.engine->Pause();
    p.render(true);
    p.status.state = AudioState::Paused;
}
void VideoPlayer::togglePause() {
    auto& p = *impl_;
    if (!p.engine)
        return;
    if (!p.paused) {
        pause();
        return;
    }
    p.paused = false;
    p.monitor(p.frame);
    const HRESULT hr = p.engine->Play();
    if (FAILED(hr))
        p.error(hr, tr::resumeVideo());
    else
        p.status.state = AudioState::Loading;
}
void VideoPlayer::setLoop(bool enabled) {
    if (impl_->looping == enabled) return;
    impl_->looping = enabled;
    impl_->background.reset(GetTickCount64());
    if (impl_->engine) impl_->engine->SetLoop(enabled && impl_->active);
}
void VideoPlayer::setActive(bool active) {
    if (impl_->active == active) return;
    impl_->active = active;
    impl_->background.reset(GetTickCount64());
    // Let Media Foundation loop directly in the foreground. In the
    // background we need one decision per EOF, independent of user seeks.
    if (impl_->engine) impl_->engine->SetLoop(active && impl_->looping);
}
void VideoPlayer::setVolume(float value) {
    if (impl_->engine)
        impl_->engine->SetVolume(value);
}
void VideoPlayer::seek(double seconds) {
    auto& p = *impl_;
    if (!p.engine || !p.frame || p.status.durationSeconds <= 0 || !std::isfinite(seconds))
        return;
    if (SUCCEEDED(p.engine->SetCurrentTime(std::clamp(seconds, 0., std::max(0., p.status.durationSeconds - .001)))))
        p.monitor(true);
}
void VideoPlayer::resize() {
    impl_->render(true);
}
AudioSnapshot VideoPlayer::snapshot() {
    auto& p = *impl_;
    if (!p.engine || p.status.state == AudioState::Error)
        return p.status;
    auto engine = p.engine.Get();
    ComPtr<IMFMediaError> error;
    if (SUCCEEDED(engine->GetError(&error)) && error && error->GetErrorCode() != 0) {
        p.error(error->GetExtendedErrorCode(), tr::decodeVideo());
        return p.status;
    }
    const auto ready = engine->GetReadyState();
    if (ready >= MF_MEDIA_ENGINE_READY_HAVE_METADATA) {
        const double duration = engine->GetDuration(), time = engine->GetCurrentTime();
        if (std::isfinite(duration) && duration > 0)
            p.status.durationSeconds = duration;
        if (std::isfinite(time) && time >= 0)
            p.status.positionSeconds = time;
        DWORD x = 0, y = 0;
        if ((FAILED(engine->GetVideoAspectRatio(&x, &y)) || !x || !y))
            engine->GetNativeVideoSize(&x, &y);
        if (x && y)
            p.aspect = static_cast<double>(x) / y;
    }
    if (!p.frame && ready >= MF_MEDIA_ENGINE_READY_HAVE_CURRENT_DATA && engine->HasVideo()) {
        p.frame = true;
        p.monitor(true);
        resize();
    }
    if (engine->IsEnded()) {
        if (p.replayPending) return p.status;
        if (!p.active && p.looping && p.frame && !p.paused && p.status.state != AudioState::Finished &&
            p.background.allowReplay(p.status.durationSeconds, GetTickCount64())) {
            HRESULT hr = engine->SetCurrentTime(0);
            if (SUCCEEDED(hr)) hr = engine->Play();
            if (FAILED(hr)) p.error(hr, tr::repeatVideo());
            else {
                p.replayPending = true;
                p.status.positionSeconds = 0;
            }
        } else {
            p.monitor(false);
            p.status.state = AudioState::Finished;
        }
        return p.status;
    }
    p.replayPending = false;
    if (p.paused) {
        if (!engine->IsPaused())
            engine->Pause();
        if (p.pumping && !engine->IsSeeking()) p.render(true);
        p.status.state = AudioState::Paused;
    } else if (p.frame && !engine->IsPaused())
        p.status.state = AudioState::Playing;
    else if (ready >= MF_MEDIA_ENGINE_READY_HAVE_CURRENT_DATA && !engine->HasVideo())
        p.error(MF_E_INVALIDMEDIATYPE, tr::noVideo());
    return p.status;
}
double VideoPlayer::aspect() const {
    return impl_->aspect;
}
HRESULT VideoPlayer::pausedFrame(IWICBitmap** image) const {
    if (!image) return E_POINTER;
    *image = nullptr;
    auto& p = *impl_;
    if (!p.engine || !p.frame || !p.paused || !p.engine->IsPaused() || p.engine->IsSeeking() ||
        p.status.state != AudioState::Paused) return MF_E_INVALIDREQUEST;
    return p.output.capture(p.engine.Get(), image);
}
bool VideoPlayer::frameReady() const {
    return impl_->frame;
}
} // namespace abser
