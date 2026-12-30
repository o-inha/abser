#pragma once
#include <windows.h>
#include <string>

struct IWICBitmapSource;
namespace abser {
// Cancelling the native Save As dialog is a normal completion.
bool saveFrameAs(HWND owner, const std::wstring& video, double seconds, IWICBitmapSource* source);
} // namespace abser
