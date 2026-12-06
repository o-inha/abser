#include "calendar.h"
#include "ui.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <windowsx.h>

namespace abser {
using namespace ui;
namespace {
std::wstring dateText(int date) {
    if (!date)
        return {};
    wchar_t s[16];
    swprintf(s, 16, L"%04d-%02d-%02d", date / 10000, date / 100 % 100, date % 100);
    return s;
}
std::wstring clockText(int n) {
    if (n < 0)
        return {};
    wchar_t s[12];
    swprintf(s, 12, L"%02d:%02d", n / 60, n % 60);
    return s;
}
} // namespace
void Calendar::show(HWND owner, HWND restore, POINT origin, int scaleDpi, HFONT textFont, HFONT smallFont,
                    const DateFilter& initial, std::function<void(DateFilter)> callback) {
    close(false);
    previous = restore;
    dpi = scaleDpi;
    font = textFont;
    caption = smallFont;
    draft = initial;
    apply = std::move(callback);
    warning.clear();
    active = 0;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    int date = draft.first ? draft.first : draft.last;
    year = date ? date / 10000 : now.wYear;
    month = date ? date / 100 % 100 : now.wMonth;
    WNDCLASSW cls{};
    cls.lpfnWndProc = proc;
    cls.lpszClassName = L"Abser.Calendar";
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.style = CS_DROPSHADOW;
    RegisterClassW(&cls);
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromPoint(origin, MONITOR_DEFAULTTONEAREST), &monitor);
    RECT r = monitor.rcWork;
    int w = scale(272), h = scale(386);
    int x = std::clamp<int>(origin.x - w, r.left, std::max<LONG>(r.left, r.right - w));
    int y = std::clamp<int>(origin.y, r.top, std::max<LONG>(r.top, r.bottom - h));
    popup = CreateWindowExW(WS_EX_TOOLWINDOW,
                            cls.lpszClassName,
                            L"Filter by date and time",
                            WS_POPUP | WS_CLIPCHILDREN,
                            x,
                            y,
                            w,
                            h,
                            owner,
                            nullptr,
                            cls.hInstance,
                            this);
    if (!popup)
        return;
    COLORREF none = 0xfffffffe;
    DwmSetWindowAttribute(popup, 34, &none, sizeof(none));
    std::wstring values[] = {dateText(draft.first), dateText(draft.last), clockText(draft.from), clockText(draft.to)};
    for (int i = 0; i < 4; ++i) {
        auto& f = fields[i];
        f = CreateWindowExW(0,
                            L"EDIT",
                            values[i].c_str(),
                            WS_VISIBLE | WS_CHILD | ES_AUTOHSCROLL,
                            scale(16 + (i % 2) * 130),
                            scale(i < 2 ? 63 : 91),
                            scale(110),
                            scale(17),
                            popup,
                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(410 + i)),
                            cls.hInstance,
                            nullptr);
        SetWindowSubclass(f, fieldProc, i, reinterpret_cast<DWORD_PTR>(this));
        SendMessageW(f, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        SendMessageW(f, EM_SETLIMITTEXT, i < 2 ? 10 : 5, 0);
        SendMessageW(f, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(i < 2 ? L"YYYY-MM-DD" : L"HH:MM"));
    }
    ShowWindow(popup, SW_SHOW);
    select(0);
    UpdateWindow(popup);
}
void Calendar::close(bool focus) {
    if (!popup)
        return;
    HWND w = popup;
    popup = nullptr;
    DestroyWindow(w);
    if (focus && IsWindow(previous))
        SetFocus(previous);
}
std::wstring Calendar::read(int i) const {
    wchar_t text[32]{};
    GetWindowTextW(fields[i], text, 32);
    return text;
}
void Calendar::select(int index) {
    SetFocus(fields[index]);
    SendMessageW(fields[index], EM_SETSEL, 0, -1);
}
void Calendar::submit() {
    draft.first = parseDay(read(0));
    draft.last = parseDay(read(1));
    draft.from = parseClock(read(2));
    draft.to = parseClock(read(3));
    if (draft.first < 0 || draft.last < 0)
        warning = L"Use a valid date (YYYY-MM-DD)";
    else if (draft.first && draft.last && draft.last < draft.first)
        warning = L"End date is before start date";
    else if (draft.from < -1 || draft.to < -1)
        warning = L"Use a valid time (00:00 – 23:59)";
    else {
        close();
        apply(draft);
        return;
    }
    InvalidateRect(popup, nullptr, FALSE);
}
void Calendar::step(int delta) {
    int n = std::clamp(year * 12 + month - 1 + delta, 1601 * 12, 9999 * 12 + 11);
    year = n / 12;
    month = n % 12 + 1;
    InvalidateRect(popup, nullptr, FALSE);
}
int Calendar::firstWeekday() const {
    // Gregorian calendar, Monday first.
    const int y = year - 1;
    int d = y + y / 4 - y / 100 + y / 400;
    for (int m = 1; m < month; ++m)
        d += monthDays(year, m);
    return d % 7;
}
void Calendar::click(int x, int y) {
    if (y >= 8 && y < 34 && x >= 10 && x < 262)
        draft.source = static_cast<DateFilter::Source>((x - 10) / 84);
    else if (y >= 118 && y < 145) {
        if (x < 52)
            step(-1);
        else if (x >= 220)
            step(1);
    } else if (y >= 166 && y < 310 && x >= 10 && x < 262) {
        int d = (y - 166) / 24 * 7 + (x - 10) / 36 - firstWeekday() + 1;
        if (d < 1 || d > monthDays(year, month))
            return;
        SetWindowTextW(fields[active], dateText(year * 10000 + month * 100 + d).c_str());
        if (active == 0)
            select(1);
    } else if (y >= 348 && y < 377) {
        if (x >= 10 && x < 132) {
            draft.first = draft.last = 0;
            draft.from = draft.to = -1;
            close();
            apply(draft);
            return;
        }
        if (x >= 140 && x < 262) {
            submit();
            return;
        }
    }
    warning.clear();
    InvalidateRect(popup, nullptr, FALSE);
}
void Calendar::paint(HDC dc) {
    auto rect = [&](int x, int y, int w, int h) -> RECT { return {scale(x), scale(y), scale(x + w), scale(y + h)}; };
    auto label = [&](const std::wstring& text, RECT r, COLORREF ink) {
        textDraw(dc, text, r, ink, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    };
    fill(dc, rect(0, 0, 272, 386), SURFACE);
    SelectObject(dc, font);
    const wchar_t* sources[] = {L"Created", L"Modified", L"Filename"};
    for (int i = 0; i < 3; ++i) {
        auto box = rect(10 + 84 * i, 8, 83, 26);
        fill(dc, box, draft.source == i ? SELECTED : BG);
        label(sources[i], box, draft.source == i ? ACCENT : TEXT);
    }
    SelectObject(dc, caption);
    for (int i = 0; i < 2; ++i) {
        textDraw(dc, i ? L"TO" : L"FROM", rect(11 + 130 * i, 37, 120, 19), i == active ? ACCENT : MUTED);
        fill(dc, rect(10 + 130 * i, 59, 122, 25), BG);
        fill(dc, rect(10 + 130 * i, 87, 122, 25), BG);
        if (i == active)
            fill(dc, rect(10 + 130 * i, 83, 122, 1), ACCENT);
    }
    SelectObject(dc, font);
    static const wchar_t* months[] = {L"January",
                                      L"February",
                                      L"March",
                                      L"April",
                                      L"May",
                                      L"June",
                                      L"July",
                                      L"August",
                                      L"September",
                                      L"October",
                                      L"November",
                                      L"December"};
    label(L"‹", rect(10, 117, 36, 26), TEXT);
    label(L"›", rect(226, 117, 36, 26), TEXT);
    label(months[month - 1] + std::wstring(L" ") + std::to_wstring(year), rect(46, 117, 180, 26), TEXT);
    const wchar_t* weekdays[] = {L"Mo", L"Tu", L"We", L"Th", L"Fr", L"Sa", L"Su"};
    SelectObject(dc, caption);
    for (int i = 0; i < 7; ++i)
        label(weekdays[i], rect(10 + i * 36, 144, 36, 22), MUTED);
    SelectObject(dc, font);
    int a = parseDay(read(0)), b = parseDay(read(1)), first = firstWeekday();
    for (int day = 1; day <= monthDays(year, month); ++day) {
        int k = day - 1 + first, n = year * 10000 + month * 100 + day;
        auto box = rect(10 + (k % 7) * 36, 166 + (k / 7) * 24, 36, 24);
        bool edge = n == a || n == b;
        if (edge)
            fill(dc, box, ACCENT);
        else if (a > 0 && a < n && n < b)
            fill(dc, box, SELECTED);
        label(std::to_wstring(day), box, edge ? BG : TEXT);
    }
    SelectObject(dc, caption);
    label(warning.empty() ? L"Hours apply daily  ·  Leave any field blank" : warning,
          rect(6, 314, 260, 24),
          warning.empty() ? MUTED : COLORS[1]);
    SelectObject(dc, font);
    fill(dc, rect(10, 348, 122, 28), BG);
    label(L"Clear", rect(10, 348, 122, 28), TEXT);
    fill(dc, rect(140, 348, 122, 28), ACCENT);
    label(L"Apply", rect(140, 348, 122, 28), BG);
}
LRESULT CALLBACK Calendar::fieldProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    auto& c = *reinterpret_cast<Calendar*>(data);
    if (msg == WM_SETFOCUS && id < 2 && c.popup) {
        c.active = int(id);
        int day = parseDay(c.read(c.active));
        if (day > 0) {
            c.year = day / 10000;
            c.month = day / 100 % 100;
        }
        InvalidateRect(c.popup, nullptr, FALSE);
    }
    if (msg == WM_KEYDOWN) {
        if (w == VK_RETURN) {
            c.submit();
            return 0;
        }
        if (w == VK_ESCAPE) {
            c.close();
            return 0;
        }
        if (w == VK_TAB) {
            c.select((int(id) + (GetKeyState(VK_SHIFT) < 0 ? 3 : 1)) % 4);
            return 0;
        }
        if (w == 'A' && GetKeyState(VK_CONTROL) < 0) {
            SendMessageW(hwnd, EM_SETSEL, 0, -1);
            return 0;
        }
    }
    if (msg == WM_CHAR && (w == VK_TAB || w == VK_RETURN || w == VK_ESCAPE))
        return 0;
    if (msg == WM_MOUSEWHEEL) {
        c.step(GET_WHEEL_DELTA_WPARAM(w) > 0 ? -1 : 1);
        return 0;
    }
    return DefSubclassProc(hwnd, msg, w, l);
}
LRESULT CALLBACK Calendar::proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto* c = reinterpret_cast<Calendar*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        c = static_cast<Calendar*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(c));
    }
    if (!c)
        return DefWindowProcW(h, msg, w, l);
    switch (msg) {
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE)
            c->close(false);
        return 0;
    case WM_CTLCOLOREDIT: {
        HDC dc = reinterpret_cast<HDC>(w);
        SetBkColor(dc, BG);
        SetTextColor(dc, TEXT);
        SetDCBrushColor(dc, BG);
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(h, &ps);
        bufferedPaint(dc, ps.rcPaint, [&](HDC m) { c->paint(m); });
        EndPaint(h, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        c->paint(reinterpret_cast<HDC>(w));
        return 0;
    case WM_LBUTTONUP:
        c->click(MulDiv(GET_X_LPARAM(l), 96, c->dpi), MulDiv(GET_Y_LPARAM(l), 96, c->dpi));
        return 0;
    case WM_MOUSEWHEEL:
        c->step(GET_WHEEL_DELTA_WPARAM(w) > 0 ? -1 : 1);
        return 0;
    case WM_COMMAND:
        if (HIWORD(w) == EN_CHANGE) {
            c->warning.clear();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (w == VK_ESCAPE)
            c->close();
        else if (w == VK_RETURN)
            c->submit();
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}
} // namespace abser
