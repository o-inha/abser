#pragma once

#include <windows.h>
#include <string>

struct IWICBitmapSource;

namespace abser {
bool copyFrame(HWND owner, IWICBitmapSource* source);
bool copyMedia(HWND owner, const std::wstring& path);
bool copyText(HWND owner, const std::wstring& text);
} // namespace abser
