#pragma once
#include "audio.h"
#include <windows.h>

struct IWICBitmap;

namespace abser {
// A single asynchronous Windows playback engine, separate from the audio
// audition device. No media libraries are loaded until video is requested.
class VideoPlayer {
  public:
    VideoPlayer();
    ~VideoPlayer();
    void play(HWND surface, const std::wstring& path, float volume);
    void stop();
    void pause();
    void togglePause();
    void setVolume(float value);
    void setLoop(bool enabled);
    void setActive(bool active);
    void resize();
    void seek(double seconds);
    AudioSnapshot snapshot();
    double aspect() const;
    bool frameReady() const;
    HRESULT pausedFrame(IWICBitmap** image) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace abser
