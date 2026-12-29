#pragma once

#include <windows.h>
#include <string>

namespace abser {
bool copyMedia(HWND owner, const std::wstring& path);
bool copyText(HWND owner, const std::wstring& text);
} // namespace abser
