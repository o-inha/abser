#pragma once
#include "catalog.h"
#include <windows.h>
#include <functional>
#include <vector>

namespace abser {
struct ThumbnailCaption {
    std::wstring duration, resolution;
    RECT name{}, date{}, durationBox{}, resolutionBox{};
    int height = 0;
};
ThumbnailCaption thumbnailCaption(HDC dc, const FileEntry& file, const Settings& settings,
                                  RECT label, UINT dpi, HFONT font, HFONT smallFont);
class Grid {
  public:
    struct Tile {
        RECT cell, image, category, status, label;
    };
    enum class Hit { File, Category, Menu, Cloud };
    HWND window{};
    std::function<const FileEntry*(int)> entry;
    std::function<int()> selected;
    std::function<bool(int)> sectionEnd;
    std::function<void(HDC, int, const Tile&)> render;
    std::function<void(int, Hit, POINT)> click;
    std::function<void(HDC, RECT)> empty;
    std::function<void()> scrolled, motionStarted;
    void create(HWND owner, int id);
    void layout(RECT area, int dpi, HFONT font, HFONT smallFont, const Settings& settings, int count, bool cloud, bool reset = false,
                bool preserve = false);
    std::pair<int, int> range() const;
    void ensure(int index, int reserved = 0);
    int indexAt(int y) const { return firstIn(rowAt(offset + y)); }
    int itemTop(int i) const { return topOf(i >= items ? rows : rowFor(i)) - offset; }
    int headerHeight() const { return scale(32); }
    void restoreTop(int index, int y) {
        if (index >= 0 && index < items)
            scroll(topOf(rowFor(index)) - y, false);
    }
    void setViewportHeight(int pixels);
    Tile tile(int index) const;
    bool scrolling() const { return offset != goal || drag >= 0; }
    int scrollOffset() const { return offset; }
    int columns() const { return across; }
    void startResize();
    void endResize();
    int centerIndex() const;
    int verticalTarget(int index, int direction) const;

  private:
    int scale(int v) const { return MulDiv(v, dpi, 96); }
    int maxOffset() const;
    int rowAt(int y) const;
    std::vector<int> starts, rowIds;
    int firstIn(int row) const { return starts.empty() ? row * across : starts[row]; }
    int rowFor(int i) const { return rowIds.empty() ? i / across : rowIds[i]; }
    int topOf(int row) const;
    int anchor() const;
    void scroll(int to, bool animate, bool notify = true);
    void paint(HDC dc);
    RECT thumb() const;
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    int width = 0, height = 0, dpi = 96, items = 0, across = 1, rows = 0, rowHeight = 1, previewHeight = 0;
    int offset = 0, goal = 0, from = 0, drag = -1, resizeAnchor = -1;
    bool resizing = false, categories = false, cloud = false;
    ULONGLONG started = 0;
    std::vector<int> tops;
};
} // namespace abser
