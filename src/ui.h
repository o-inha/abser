#pragma once
#include "theme.h"
#include <string>
#include <algorithm>
#include <cmath>

namespace abser::ui {
enum class Icon {
    Folder,
    Star,
    StarFilled,
    Grip,
    Trash,
    Done,
    Refresh,
    Music,
    Notepad,
    Undo,
    Video,
    Image,
    Gear,
    Search,
    Cloud,
    Synced,
    Spinner,
    Calendar,
    Speaker,
    Muted,
    Expand,
    Shrink
};
void badge(HDC dc, RECT box);
void pill(HDC dc, RECT box, COLORREF color);
void icon(HDC dc, RECT rect, Icon kind, COLORREF color, int size);
void bitmapFit(HDC dc, RECT target, HBITMAP bitmap);
inline int measure(HDC dc, const std::wstring& value) {
    SIZE size{};
    GetTextExtentPoint32W(dc, value.data(), static_cast<int>(value.size()), &size);
    return size.cx;
}
inline void fill(HDC dc, const RECT& rect, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &rect, brush);
    DeleteObject(brush);
}
inline void line(HDC dc, int x1, int y1, int x2, int y2, COLORREF color, int width = 1) {
    HPEN pen = CreatePen(PS_SOLID, width, color);
    auto old = SelectObject(dc, pen);
    MoveToEx(dc, x1, y1, nullptr);
    LineTo(dc, x2, y2);
    SelectObject(dc, old);
    DeleteObject(pen);
}
inline void swatch(HDC dc, RECT r, int category, bool enabled = true, bool onAccent = false) {
    COLORREF c = COLORS[category];
    if (!enabled)
        c = dimmed(c);
    HBRUSH brush = category ? CreateSolidBrush(c) : static_cast<HBRUSH>(GetStockObject(HOLLOW_BRUSH));
    HPEN pen = CreatePen(PS_SOLID, 1, onAccent ? ON_ACCENT : c);
    auto ob = SelectObject(dc, brush);
    auto op = SelectObject(dc, pen);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, 3, 3);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pen);
    if (category)
        DeleteObject(brush);
}
inline void textDraw(HDC dc, const std::wstring& text, RECT rect, COLORREF color,
                     UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, flags | DT_NOPREFIX);
}
template <class Draw> void bufferedPaint(HDC target, const RECT& area, Draw draw) {
    const int width = area.right - area.left, height = area.bottom - area.top;
    if (width <= 0 || height <= 0)
        return;
    HDC memory = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, width, height);
    if (!memory || !bitmap) {
        if (bitmap)
            DeleteObject(bitmap);
        if (memory)
            DeleteDC(memory);
        draw(target);
        return;
    }
    auto old = SelectObject(memory, bitmap);
    SetWindowOrgEx(memory, area.left, area.top, nullptr);
    draw(memory);
    BitBlt(target, area.left, area.top, width, height, memory, area.left, area.top, SRCCOPY);
    SelectObject(memory, old);
    DeleteObject(bitmap);
    DeleteDC(memory);
}
} // namespace abser::ui
