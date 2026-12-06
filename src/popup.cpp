#include "popup.h"
#include "browser.h"
#include "ui.h"
#include <windowsx.h>
#include <dwmapi.h>

namespace abser {
using namespace ui;
void Popup::show(HWND owner, HWND restore, UINT scaleDpi, HFONT mainFont, HFONT smallFont, POINT origin, int w,
                 std::function<Items()> options, Action act) {
    close(false);
    previous = restore;
    dpi = scaleDpi;
    font = mainFont;
    captionFont = smallFont;
    width = w;
    anchor = origin;
    offset = 0;
    hot = -1;
    mouseX = -1;
    pressed = -1;
    source = std::move(options);
    action = std::move(act);
    WNDCLASSW cls{};
    cls.lpfnWndProc = proc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = L"Abser.Popup";
    cls.style = CS_DROPSHADOW;
    RegisterClassW(&cls);
    window = CreateWindowExW(WS_EX_TOOLWINDOW,
                             cls.lpszClassName,
                             L"Abser",
                             WS_POPUP,
                             origin.x,
                             origin.y,
                             w,
                             1,
                             owner,
                             nullptr,
                             cls.hInstance,
                             this);
    if (!window)
        return;
    // Suppress Windows 11's automatic contrast-colour border.
    const COLORREF none = 0xfffffffe;
    DwmSetWindowAttribute(window, 34, &none, sizeof(none));
    refresh();
    ShowWindow(window, SW_SHOW);
    SetFocus(window);
    UpdateWindow(window);
}
void Popup::close(bool focus) {
    if (!window)
        return;
    HWND hwnd = window;
    window = nullptr;
    DestroyWindow(hwnd);
    if (focus && IsWindow(previous))
        SetFocus(previous);
}
void Popup::refresh() {
    items = source();
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &info);
    const RECT work = info.rcWork;
    width = std::min(width, static_cast<int>(work.right - work.left));
    const int content = static_cast<int>(items.size()) * rowHeight();
    height = std::min({content, scale(600), int(work.bottom - work.top) - scale(12)});
    int x = std::clamp<int>(anchor.x, work.left, work.right - width);
    int y = anchor.y;
    if (y + height > work.bottom && y - height - scale(28) >= work.top)
        y -= height + scale(28);
    y = std::clamp<int>(y, work.top, work.bottom - height);
    offset = std::clamp(offset, 0, content - height);
    SetWindowPos(window, HWND_TOP, x, y, width, height, SWP_NOACTIVATE);
    InvalidateRect(window, nullptr, FALSE);
}
int Popup::indexAt(int y) const {
    if (y < 0 || y >= height)
        return -1;
    int i = (offset + y) / rowHeight();
    if (i < 0 || i >= static_cast<int>(items.size()) || items[i].disabled || items[i].kind == Option::Hint ||
        items[i].kind == Option::Title)
        return -1;
    return i;
}
void Popup::choose(int x, bool keyboard, int direction) {
    if (hot < 0 || hot >= static_cast<int>(items.size()))
        return;
    const auto item = items[hot];
    if (item.disabled || item.kind == Option::Title || item.kind == Option::Hint)
        return;
    int value = !item.value;
    if (item.kind == Option::Choice) {
        int count = static_cast<int>(item.choices.size());
        const int start = scale(9), w = width - 2 * start;
        value = keyboard ? (item.value + (direction ? direction : 1) + count) % count
                         : std::clamp((x - start) * count / w, 0, count - 1);
    } else if (item.kind == Option::Location)
        value = (!keyboard && x >= width - scale(30)) ? 1 : 0;
    if (action(item, value)) {
        if (window)
            refresh();
        if (hot >= static_cast<int>(items.size()))
            hot = -1;
    } else
        close();
}
void Popup::move(int direction) {
    const int count = static_cast<int>(items.size());
    for (int n = 0; n < count; ++n) {
        hot = (hot + (hot < 0 && direction < 0 ? 0 : direction) + count) % count;
        auto& o = items[hot];
        if (o.kind != Option::Title && o.kind != Option::Hint && !o.disabled)
            break;
    }
    mouseX = -1;
    offset = std::clamp(offset, std::max(0, (hot + 1) * rowHeight() - height), hot * rowHeight());
    InvalidateRect(window, nullptr, FALSE);
}
void Popup::paint(HDC dc) {
    fill(dc, {0, 0, width, height}, SURFACE);
    auto p = scale(11), h = rowHeight();
    for (int i = offset / h; i < static_cast<int>(items.size()) && i * h - offset < height; ++i) {
        auto& item = items[i];
        int top = i * h - offset;
        RECT row{0, top, width, top + h}, label{p, top, width - p, top + h};
        bool hover = i == hot;
        COLORREF back = hover ? HOVER : SURFACE;
        fill(dc, row, back);
        SelectObject(dc, font);
        auto ink = item.disabled ? MUTED : TEXT;
        switch (item.kind) {
        case Option::Title:
        case Option::Hint:
            SelectObject(dc, captionFont);
            if (i && item.kind == Option::Title)
                line(dc, p, top, width - p, top, RGB(57, 63, 68));
            textDraw(dc, item.label, label, MUTED);
            break;
        case Option::Choice: {
            const int count = static_cast<int>(item.choices.size());
            for (int j = 0; j < count; ++j) {
                const int start = scale(9), avail = width - 2 * start;
                RECT part{
                    start + avail * j / count, top + scale(2), start + avail * (j + 1) / count - 1, top + h - scale(2)};
                bool active = item.value == j;
                fill(dc, part, active ? RGB(59, 76, 67) : BG);
                textDraw(dc, item.choices[j], part, active ? ACCENT : TEXT, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            break;
        }
        case Option::Toggle: {
            RECT box{p, top + scale(7), p + scale(14), top + scale(21)};
            fill(dc, box, item.value ? (item.disabled ? MUTED : ACCENT) : RGB(77, 85, 94));
            if (item.value)
                icon(dc, box, Icon::Done, BG, scale(12));
            else {
                InflateRect(&box, -scale(1), -scale(1));
                fill(dc, box, back);
            }
            label.left += scale(23);
            textDraw(dc, item.label, label, ink);
            break;
        }
        case Option::Color:
            swatch(dc, {p, top + scale(7), p + scale(14), top + scale(21)}, item.id);
            label.left += scale(23);
            textDraw(dc, item.label, label, ink);
            if (item.value)
                icon(dc, {width - scale(32), top, width, top + h}, Icon::Done, ACCENT, scale(15));
            break;
        case Option::Location: {
            auto display =
                abbreviate(item.label, label.right - label.left, [&](const auto& t) { return measure(dc, t); }, true);
            textDraw(dc, display, label, ink);
            if (hover) {
                RECT remove{width - scale(30), top, width, top + h};
                fill(dc, remove, back);
                icon(dc, remove, Icon::Trash, mouseX >= remove.left ? COLORS[1] : TEXT, scale(16));
            }
            break;
        }
        }
    }
    const int content = static_cast<int>(items.size()) * h;
    if (content > height) {
        const int length = std::max(scale(16), height * height / content);
        int y = MulDiv(offset, height - length, content - height);
        fill(dc, {width - scale(3), y, width, y + length}, MUTED);
    }
}
LRESULT CALLBACK Popup::proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    auto* p = reinterpret_cast<Popup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        p = static_cast<Popup*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(p));
    }
    if (!p)
        return DefWindowProcW(hwnd, msg, w, l);
    switch (msg) {
    case WM_NCDESTROY:
        if (p->window == hwnd)
            p->window = nullptr;
        break;
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE)
            p->close(false);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        bufferedPaint(dc, ps.rcPaint, [&](HDC memory) { p->paint(memory); });
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        p->paint(reinterpret_cast<HDC>(w));
        return 0;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&track);
        p->hot = p->indexAt(GET_Y_LPARAM(l));
        p->mouseX = GET_X_LPARAM(l);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSELEAVE:
        p->hot = -1;
        p->pressed = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    // The first click on a swatch opens this popup on button down. Its
    // matching button up must not immediately select the first option.
    case WM_LBUTTONDOWN:
        p->pressed = p->indexAt(GET_Y_LPARAM(l));
        return 0;
    case WM_LBUTTONUP:
        p->hot = p->indexAt(GET_Y_LPARAM(l));
        if (p->hot != p->pressed) {
            p->pressed = -1;
            return 0;
        }
        p->pressed = -1;
        p->choose(GET_X_LPARAM(l));
        return 0;
    case WM_MOUSEWHEEL:
        p->offset = std::clamp(p->offset - MulDiv(GET_WHEEL_DELTA_WPARAM(w), p->rowHeight() * 3, WHEEL_DELTA),
                               0,
                               std::max(0, int(p->items.size()) * p->rowHeight() - p->height));
        p->hot = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_KEYDOWN:
        if (w == VK_ESCAPE || w == VK_TAB)
            p->close();
        else if (w == VK_UP || w == VK_DOWN)
            p->move(w == VK_UP ? -1 : 1);
        else if (w == VK_RETURN || w == VK_SPACE)
            p->choose(0, true);
        else if ((w == VK_LEFT || w == VK_RIGHT) && p->hot >= 0 && p->items[p->hot].kind == Option::Choice)
            p->choose(0, true, w == VK_LEFT ? -1 : 1);
        else if (w == VK_DELETE && p->hot >= 0 && p->items[p->hot].kind == Option::Location)
            p->choose(p->width);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}
} // namespace abser
