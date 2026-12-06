#pragma once
#include <windows.h>
#include <string>
#include <functional>
#include <vector>

namespace abser {
struct Option {
    enum Kind { Toggle, Title, Choice, Color, Location, Hint, Height, Rename, Command };
    Kind kind;
    std::wstring label;
    int id = 0;
    int value = 0;
    std::vector<std::wstring> choices;
    bool disabled = false;
};

// Shared borderless popup for locations, category colours, columns and
// settings. An action can rebuild the items in place without closing it.
class Popup {
  public:
    using Items = std::vector<Option>;
    using Action = std::function<bool(const Option&, int)>;
    void show(HWND owner, HWND restore, UINT dpi, HFONT font, HFONT captionFont, POINT origin, int width,
              std::function<Items()> options, Action act);
    void close(bool focus = true, bool commit = true);
    void restoreTo(HWND control) { previous = control; }
    HWND handle() const { return window; }

  private:
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK editorProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    void layoutEditor();
    void commitEditor();
    void setHeight(int value);
    void dragHeight(int x);
    void paint(HDC dc);
    void refresh();
    void choose(int x, bool keyboard = false, int direction = 0);
    void move(int direction);
    int scale(int n) const { return MulDiv(n, dpi, 96); }
    int rowHeight() const { return scale(28); }
    int indexAt(int y) const;
    HWND window{}, previous{}, editor{};
    int editRow = -1;
    bool dragging = false;
    HFONT font{}, captionFont{};
    int dpi = 96, width = 0, height = 0, hot = -1, offset = 0, mouseX = -1, pressed = -1;
    POINT anchor{};
    Items items;
    std::function<Items()> source;
    Action action;
};
} // namespace abser
