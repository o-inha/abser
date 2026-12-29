#pragma once
#include <windows.h>
#include <string>
#include <functional>
#include <vector>

namespace abser {
struct Option {
    enum Kind { Toggle, Title, Choice, Color, Location, Hint, Height, Rename, Command, RemoveCategory, RenameFile, CopyMedia, CopyFilename, CopyPath, Dropdown, Pair, Delay, Cache };
    Kind kind;
    std::wstring label;
    int id = 0;
    int value = 0;
    std::vector<std::wstring> choices;
    bool disabled = false;
    int lines = 1; // Two rows put a choice below its label.
    bool checked = false; // Delay uses value for seconds and a separate on/off switch.
};

// Shared borderless popup for locations, category colours, columns and
// settings. An action can rebuild the items in place without closing it.
class Popup {
  public:
    using Items = std::vector<Option>;
    using Action = std::function<bool(const Option&, int)>;
    void show(HWND owner, HWND restore, UINT dpi, HFONT font, HFONT captionFont, POINT origin, int width,
              std::function<Items()> options, Action act, int bottomPadding = 0, HWND edit = nullptr);
    bool attachedTo(HWND edit) const { return window && edit && anchorEdit == edit; }
    void focusFirst();
    void setFonts(HFONT body, HFONT caption) {
        font = body;
        captionFont = caption;
        for (auto editor : editors)
            if (editor) SendMessageW(editor, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
    void close(bool focus = true, bool commit = true);
    void restoreTo(HWND control) { previous = control; }
    HWND handle() const { return window; }
    bool hasCacheRow() const;
    void refreshCache() { if (hasCacheRow()) refresh(); }

  private:
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK editorProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    void layoutEditors();
    void commitEditor(int row);
    void setNumber(int row, int value);
    void dragHeight(int x);
    void paint(HDC dc);
    void refresh();
    void choose(int x, bool keyboard = false, int direction = 0);
    void move(int direction);
    int scale(int n) const { return MulDiv(n, dpi, 96); }
    int rowHeight() const { return scale(28); }
    int padding = 0;
    std::vector<int> rowOffsets{0};
    int rowTop(int i) const { return rowOffsets[i]; }
    int contentHeight() const { return rowTop(int(items.size())) + padding; }
    int indexAt(int y) const;
    HWND window{}, previous{}, anchorEdit{};
    std::vector<HWND> editors;
    bool dragging = false;
    HFONT font{}, captionFont{}, locationFont{};
    int dpi = 96, width = 0, height = 0, hot = -1, offset = 0, mouseX = -1, pressed = -1;
    POINT anchor{};
    Items items;
    std::function<Items()> source;
    Action action;
};
} // namespace abser
