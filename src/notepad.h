#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace abser {

class Notepad {
  public:
    enum { Tab = 125, Wrap, Clear, Editor, Margin };
    HWND tab{}, wrap{}, clear{}, edit{}, margin{};
    bool open = false;
    bool undoable() const { return !backup.empty(); }
    void create(HWND parent, HFONT font, const std::wstring& text, bool wrapLines);
    void layout(RECT area, UINT dpi);
    void rewrap(bool enabled);
    void refresh();
    bool notify(HWND source, int event);
    void clearOrUndo();
    void drawMargin(HDC dc, RECT bounds);
    std::wstring text() const;

  private:
    HWND owner{};
    std::wstring backup;
    DWORD savedStart{}, savedEnd{};
    bool changing = false, wrapping = true;
    std::vector<COLORREF> colors;
    void createEdit(HFONT font, const std::wstring& text);
    static LRESULT CALLBACK editorProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
};
} // namespace abser
