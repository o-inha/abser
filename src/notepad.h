#pragma once
#include "catalog.h"
#include "slim_scrollbars.h"
#include <windows.h>
#include <string>
#include <vector>

namespace abser {

class Notepad {
  public:
    enum { Tab = 125, Wrap, Clear, Editor, Margin, Smaller, Larger };
    HWND tab{}, wrap{}, clear{}, edit{}, margin{}, smaller{}, larger{};
    ~Notepad();
    bool open = false;
    bool undoable() const { return !backup.empty(); }
    void create(HWND parent, HFONT font, const Settings& settings, UINT dpi);
    void setFont(HFONT base, int size, UINT dpi);
    NoteView view() const;
    void layout(RECT area, UINT dpi);
    void rewrap(bool enabled);
    void refresh();
    bool notify(HWND source, int event);
    void clearOrUndo();
    void drawMargin(HDC dc, RECT bounds);
    std::wstring text() const;

  private:
    HWND owner{};
    SlimScrollbars bars;
    HFONT textFont{};
    NoteView pendingView;
    bool pending = true;
    RECT viewport{};
    UINT currentDpi = 96;
    void restoreView(const NoteView& view);
    // Also used for margin painting, so scrolling never copies the whole note.
    std::wstring accepted, backup;
    bool canInsert(std::wstring_view replacement) const;
    DWORD savedStart{}, savedEnd{};
    bool changing = false, wrapping = true;
    std::vector<COLORREF> colors;
    void createEdit(HFONT font, const std::wstring& text);
    static LRESULT CALLBACK editorProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
};
} // namespace abser
