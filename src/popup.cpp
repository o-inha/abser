#include "localization.h"
#include "popup.h"
#include "browser.h"
#include "ui.h"
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>

namespace abser {
using namespace ui;
constexpr UINT_PTR reorderTimer = 1;
void Popup::show(HWND owner, HWND restore, UINT scaleDpi, HFONT mainFont, HFONT smallFont, POINT origin, int w,
                 std::function<Items()> options, Action act, Style style, HWND edit) {
    close(false);
    previous = restore;
    anchorEdit = edit;
    dpi = scaleDpi;
    compact = style == Style::Menu;
    padding = scale(compact ? 4 : style == Style::Settings ? 7 : 0);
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
                             WS_POPUP | WS_CLIPCHILDREN,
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
    if (anchorEdit) {
        LOGFONTW spec{};
        if (GetObjectW(font, sizeof(spec), &spec)) {
            spec.lfWeight = FW_BOLD;
            locationFont = CreateFontIndirectW(&spec);
        }
    }
    refresh();
    // An editable dropdown must leave both keyboard focus and the native
    // mouse capture with the edit during text selection and double-clicks.
    ShowWindow(window, anchorEdit ? SW_SHOWNOACTIVATE : SW_SHOW);
    if (!anchorEdit) SetFocus(window);
    for (size_t i = 0; i < editors.size(); ++i) {
        if (editors[i] && items[i].kind == Option::Rename) {
            SetFocus(editors[i]);
            SendMessageW(editors[i], EM_SETSEL, 0, -1);
            break;
        }
    }
    UpdateWindow(window);
}
void Popup::focusFirst() {
    if (!window || items.empty()) return;
    SetFocus(window);
    hot = -1; // Start at the first command even after mouse hover or scrolling.
    move(1);
}
void Popup::close(bool focus, bool commit) {
    if (!window)
        return;
    if (commit)
        for (int i = 0; i < int(editors.size()); ++i)
            if (editors[i]) commitEditor(i);
    cancelReorder();
    HWND hwnd = window;
    window = nullptr;
    editors.clear();
    dragging = false;
    DestroyWindow(hwnd);
    if (focus && IsWindow(previous))
        SetFocus(previous);
}
bool Popup::hasCacheRow() const {
    return window && std::any_of(items.begin(), items.end(), [](const auto& i) { return i.kind == Option::Cache; });
}
void Popup::refresh() {
    items = source();
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &info);
    const RECT work = info.rcWork;
    width = std::min(width, static_cast<int>(work.right - work.left));
    // Measure wrapped help in the active font. Painting, navigation and hit
    // testing all use the same offsets, including at fractional DPI scales.
    rowOffsets.assign(1, compact ? padding : 0);
    HDC dc = GetDC(window);
    auto previousFont = SelectObject(dc, captionFont);
    bool paragraphs = false;
    for (const auto& item : items) {
        int h = rowHeight() * item.lines;
        if (item.kind == Option::Separator) h = 2 * sectionGap();
        if (item.kind == Option::Title && (anchorEdit || (!compact && rowOffsets.size() > 1)))
            h = 2 * sectionGap() + scale(20);
        if (item.kind == Option::Hint) {
            RECT bounds{0, 0, width - 2 * scale(11), 0};
            int needed = DrawTextW(dc, item.label.c_str(), -1, &bounds,
                                   DT_CALCRECT | DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
            h = std::max(h, needed + scale(6));
            if (h > rowHeight()) paragraphs = true;
        }
        rowOffsets.push_back(rowOffsets.back() + h);
    }
    SelectObject(dc, previousFont);
    ReleaseDC(window, dc);
    const int content = contentHeight();
    const int limit = paragraphs ? content : scale(items.size() > 16 ? 730 : 600);
    height = std::min({content, limit, int(work.bottom - work.top) - scale(12)});
    int x = std::clamp<int>(anchor.x, work.left, work.right - width);
    int y = anchor.y;
    if (anchorEdit) {
        // Never let a long history cover the field or intercept the next click.
        RECT field{};
        GetWindowRect(anchorEdit, &field);
        const int above = field.top - scale(7) - work.top;
        const int below = work.bottom - y;
        const bool flip = height > below && above > below;
        height = std::min(height, std::max(1, flip ? above : below));
        if (flip) y = work.top + above - height;
    } else if (y + height > work.bottom && y - height - scale(28) >= work.top)
        y -= height + scale(28);
    y = std::clamp<int>(y, work.top, work.bottom - height);
    offset = std::clamp(offset, 0, content - height);
    SetWindowPos(window, HWND_TOP, x, y, width, height, SWP_NOACTIVATE);
    layoutEditors();
    InvalidateRect(window, nullptr, FALSE);
}
// Keep each native edit alive across scrolling and settings changes.
void Popup::layoutEditors() {
    editors.resize(items.size());
    for (int i = 0; i < int(items.size()); ++i) {
        const auto& item = items[i];
        const bool number = item.kind == Option::Height || item.kind == Option::Delay;
        if (!number && item.kind != Option::Rename) continue;
        auto& editor = editors[i];
        if (!editor) {
            const auto text = number ? std::to_wstring(item.value) : item.label;
            const int id = item.kind == Option::Delay ? 302 : 301;
            editor = CreateWindowExW(0, L"EDIT", text.c_str(),
                                    WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | (number ? ES_NUMBER | ES_RIGHT : ES_LEFT),
                                    0, 0, 0, 0, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                    GetModuleHandleW(nullptr), nullptr);
            SetWindowSubclass(editor, editorProc, i + 1, reinterpret_cast<DWORD_PTR>(this));
            SendMessageW(editor, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
            SendMessageW(editor, EM_SETLIMITTEXT, number ? 4 : 128, 0);
            SendMessageW(editor, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
        }
        const int x = number ? width - scale(74) : scale(39), end = width - scale(number ? 34 : 38);
        MoveWindow(editor, x, rowTop(i) - offset + scale(6), end - x, scale(16), TRUE);
    }
}
void Popup::commitEditor(int row) {
    auto item = items[row];
    const auto editor = editors[row];
    wchar_t value[130]{};
    GetWindowTextW(editor, value, 130);
    if (item.kind == Option::Rename) {
        if (item.label != value) {
            item.label = value;
            action(item, 0);
        }
    } else {
        int n = *value ? _wtoi(value) : item.value;
        setNumber(row, n);
    }
}
void Popup::setNumber(int row, int value) {
    const auto editor = editors[row];
    auto& item = items[row];
    value = item.kind == Option::Delay ? std::clamp(value, 0, kMaxThumbnailDelay)
                                      : std::clamp(value, kMinVideoHeight, kMaxVideoHeight);
    if (item.value != value) {
        item.value = value;
        action(item, value);
    }
    SetWindowTextW(editor, std::to_wstring(value).c_str());
    InvalidateRect(window, nullptr, FALSE);
}
void Popup::dragHeight(int x) {
    int start = scale(15), end = width - scale(94);
    setNumber(pressed, kMinVideoHeight +
              MulDiv(std::clamp(x, start, end) - start, kMaxVideoHeight - kMinVideoHeight, end - start));
}
LRESULT CALLBACK Popup::editorProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    auto& p = *reinterpret_cast<Popup*>(data);
    const int row = static_cast<int>(id) - 1;
    if (row < 0 || row >= int(p.editors.size())) return DefSubclassProc(hwnd, msg, w, l);
    if (msg == WM_KILLFOCUS && IsChild(p.window, reinterpret_cast<HWND>(w)) &&
        p.items[row].kind != Option::Rename) p.commitEditor(row);
    if (msg == WM_GETDLGCODE)
        return DLGC_WANTALLKEYS;
    if (msg == WM_KEYDOWN && p.window) {
        if (w == VK_ESCAPE) {
            p.close(true, false);
            return 0;
        }
        if (w == VK_RETURN || w == VK_TAB) {
            if (p.items[row].kind == Option::Rename)
                p.close();
            else {
                p.commitEditor(row);
                SetFocus(p.window);
            }
            return 0;
        }
        if (w == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            SendMessageW(hwnd, EM_SETSEL, 0, -1);
            return 0;
        }
        if ((w == VK_UP || w == VK_DOWN) && p.items[row].kind != Option::Rename) {
            p.commitEditor(row);
            p.setNumber(row, p.items[row].value + (w == VK_UP ? 1 : -1));
            SendMessageW(hwnd, EM_SETSEL, 0, -1);
            return 0;
        }
    }
    if (msg == WM_CHAR && (w == VK_RETURN || w == VK_TAB || w == VK_ESCAPE))
        return 0;
    if (msg == WM_MOUSEWHEEL && p.window)
        return SendMessageW(p.window, msg, w, l);
    return DefSubclassProc(hwnd, msg, w, l);
}
int Popup::indexAt(int y) const {
    if (y < 0 || y >= height || y + offset < rowTop(0))
        return -1;
    int i = 0;
    while (i < int(items.size()) && rowTop(i + 1) <= offset + y) ++i;
    if (i < 0 || i >= static_cast<int>(items.size()) || items[i].disabled || items[i].kind == Option::Hint ||
        items[i].kind == Option::Title)
        return -1;
    if (items[i].kind == Option::Choice && y + offset < rowTop(i + 1) - rowHeight())
        return -1;
    return i;
}
Option::LocationAction Popup::locationAction(const Option& item, int x) const {
    if (x >= trashLeft()) return Option::RemoveLocation;
    if (item.kind == Option::RecentLocation && x >= starLeft()) return Option::SaveLocation;
    return Option::OpenLocation;
}

POINT Popup::pointer() const {
    POINT pt{};
    GetCursorPos(&pt);
    ScreenToClient(window, &pt);
    return pt;
}

void Popup::hoverAt(POINT pt) {
    mouseX = pt.x;
    hot = pt.x >= 0 && pt.x < width ? indexAt(pt.y) : -1;
    if (reorderFrom >= 0 && hot >= 0 && items[hot].kind != Option::SavedLocation) hot = -1;
    if (anchorEdit && (reorderFrom >= 0 || (hot >= 0 && GetCapture() == nullptr))) {
        const bool grip = hot >= 0 && items[hot].kind == Option::SavedLocation && GetKeyState(VK_SHIFT) < 0;
        SetCursor(LoadCursorW(nullptr, grip ? IDC_SIZENS : reorderFrom >= 0 ? IDC_NO : IDC_ARROW));
    }
    InvalidateRect(window, nullptr, FALSE);
}

// Shift can change without any mouse movement, and the edit or the popup
// can have focus. Observe the modifier without taking it away from the edit.
bool Popup::locationKey(const MSG& msg) {
    if (msg.message != WM_KEYDOWN && msg.message != WM_KEYUP) return false;
    if (msg.wParam == VK_SHIFT) {
        if (GetKeyState(VK_SHIFT) >= 0) cancelReorder();
        if (mouseX >= 0 || reorderFrom >= 0) hoverAt(pointer());
        return false;
    }
    if (reorderFrom < 0) return false;
    if (msg.wParam == VK_ESCAPE) cancelReorder();
    return true;
}

void Popup::cancelReorder() {
    if (reorderFrom < 0) return;
    reorderFrom = pressed = -1;
    KillTimer(window, reorderTimer);
    if (GetCapture() == window) ReleaseCapture();
    hoverAt(pointer());
}

void Popup::dropSaved(POINT pt) {
    hoverAt(pt);
    const int from = reorderFrom, target = hot;
    cancelReorder();
    if (target < 0 || from == target || GetKeyState(VK_SHIFT) >= 0) return;
    auto item = items[from];
    item.value = items[target].id;
    if (action(item, Option::MoveLocation) && window) {
        refresh();
        hoverAt(pointer());
    }
}

void Popup::scrollDrag() {
    const auto pt = pointer();
    if (pt.x < 0 || pt.x >= width || pt.y < 0 || pt.y >= height) return;
    if (std::abs(pt.y - dragStartY) < GetSystemMetrics(SM_CYDRAG)) return;
    // Keep the first and last saved rows reachable. Holding at the bottom
    // must not carry the insertion line on into Recent.
    if (pt.y < rowHeight()) {
        const int first = reorderFrom - items[reorderFrom].id;
        if (offset <= rowTop(first)) return;
        offset = std::max(rowTop(first), offset - rowHeight());
    } else if (pt.y >= height - rowHeight()) {
        int end = reorderFrom + 1;
        while (end < int(items.size()) && items[end].kind == Option::SavedLocation) ++end;
        if (offset + height >= rowTop(end)) return;
        offset = std::min(rowTop(end) - height, offset + rowHeight());
    } else return;
    hoverAt(pt);
}

void Popup::choose(int x, bool keyboard, int direction) {
    if (hot < 0 || hot >= static_cast<int>(items.size()))
        return;
    const auto item = items[hot];
    if (item.disabled || item.kind == Option::Title || item.kind == Option::Hint)
        return;
    int value = !item.value;
    const auto editor = editors[hot];
    if (item.kind == Option::Cache && !keyboard && (x < width - scale(84) || x >= width - scale(10))) return;
    if (item.kind == Option::Rename) {
        if (keyboard || x >= width - scale(32))
            close();
        else
            SetFocus(editor);
        return;
    }
    if (item.kind == Option::Delay && !direction && (keyboard || x < width - scale(83))) {
        if (action(item, -1) && window) refresh();
        return;
    }
    if (item.kind == Option::Height || item.kind == Option::Delay) {
        if (keyboard && direction)
            setNumber(hot, item.value + direction * (item.kind == Option::Delay ? 1 : 8));
        else {
            SetFocus(editor);
            SendMessageW(editor, EM_SETSEL, 0, -1);
        }
        return;
    }
    if (item.kind == Option::Dropdown) {
        if (keyboard && direction) {
            value = (item.value + direction + int(item.choices.size())) % int(item.choices.size());
        } else {
            HMENU menu = CreatePopupMenu();
            for (int i = 0; i < int(item.choices.size()); ++i)
                AppendMenuW(menu, MF_STRING | (i == item.value ? MF_CHECKED : 0), i + 1, item.choices[i].c_str());
            POINT pt{width - scale(120), rowTop(hot + 1) - offset};
            ClientToScreen(window, &pt);
            int chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN,
                                       pt.x, pt.y, 0, window, nullptr);
            DestroyMenu(menu);
            if (!chosen || !window) return;
            value = chosen - 1;
        }
    } else if (item.kind == Option::Pair) {
        const int bit = keyboard ? (direction > 0 ? 2 : 1) : (x >= pairSplit() ? 2 : 1);
        value = item.value ^ bit;
    } else if (item.kind == Option::Choice) {
        int count = static_cast<int>(item.choices.size());
        const int start = item.label.empty() || item.lines > 1 ? scale(9) : width - scale(211);
        if (!keyboard && x < start) return;
        const int w = std::max(1, width - scale(9) - start);
        value = keyboard ? (item.value + (direction ? direction : 1) + count) % count
                         : std::clamp((x - start) * count / w, 0, count - 1);
    } else if (item.location()) {
        value = keyboard ? Option::OpenLocation : locationAction(item, x);
        if (value == Option::SaveLocation && item.value) return;
    }
    if (action(item, value)) {
        if (window)
            refresh();
        if (window && anchorEdit && mouseX >= 0) hoverAt(pointer());
        else if (hot >= static_cast<int>(items.size())) hot = -1;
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
    offset = std::clamp(offset, std::max(0, rowTop(hot + 1) - height), rowTop(hot));
    layoutEditors();
    InvalidateRect(window, nullptr, FALSE);
}
void Popup::paint(HDC dc) {
    fill(dc, {0, 0, width, height}, SURFACE);
    auto p = scale(11);
    for (int i = 0; i < static_cast<int>(items.size()) && rowTop(i) - offset < height; ++i) {
        auto& item = items[i];
        int h = rowTop(i + 1) - rowTop(i);
        int top = rowTop(i) - offset;
        if (top + h <= 0) continue;
        RECT row{0, top, width, top + h}, label{p, top, width - p, top + h};
        bool hover = i == hot;
        COLORREF back = i == reorderFrom ? SELECTED : hover ? HOVER : SURFACE;
        fill(dc, row, back);
        SelectObject(dc, font);
        auto ink = item.disabled ? MUTED : TEXT;
        switch (item.kind) {
        case Option::Separator:
            line(dc, p, top + sectionGap(), width - p, top + sectionGap(), LINE);
            break;
        case Option::RemoveCategory:
        case Option::RenameFile:
        case Option::CopyFrame:
        case Option::SaveFrame:
        case Option::CopyMedia:
        case Option::CopyFilename:
        case Option::CopyPath:
            textDraw(dc, item.label, label, ink);
            if (item.kind == Option::CopyMedia)
                textDraw(dc, L"Ctrl+C", label, MUTED, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
            break;
        case Option::Command:
            icon(dc,
                 {p, top, p + scale(16), top + h},
                 item.id == 2   ? Icon::Folder
                 : item.id == 3 ? Icon::Star
                                : Icon::Trash,
                 ink,
                 scale(16));
            label.left += scale(23);
            textDraw(dc, item.label, label, ink);
            break;
        case Option::Title:
        case Option::Hint:
            SelectObject(dc, captionFont);
            if (i && item.kind == Option::Title) {
                const int gap = anchorEdit || !compact ? sectionGap() : 0;
                line(dc, p, top + gap, width - p, top + gap, LINE);
                label.top += 2 * gap;
            }
            if (item.kind == Option::Hint && (h > rowHeight() || measure(dc, item.label) > label.right - label.left))
                textDraw(dc, item.label, label, MUTED, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
            else
                textDraw(dc, item.label, label, MUTED);
            break;
        case Option::Cache: {
            RECT clearButton{width - scale(84), top + scale(2), width - scale(10), top + h - scale(2)};
            label.right = clearButton.left - scale(6);
            textDraw(dc, item.label, label, TEXT);
            fill(dc, clearButton, hover && !item.disabled ? SELECTED : BG);
            textDraw(dc, tr::clear(), clearButton, item.disabled ? MUTED : ACCENT, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            break;
        }
        case Option::Dropdown: {
            RECT field{width - scale(125), top + scale(3), width - p, top + h - scale(3)};
            fill(dc, field, BG);
            RECT caption = field;
            caption.left += scale(7);
            caption.right -= scale(16);
            textDraw(dc, item.choices[item.value], caption, TEXT);
            int x = field.right - scale(10), y = top + h / 2;
            line(dc, x - scale(3), y - scale(2), x, y + scale(1), MUTED);
            line(dc, x, y + scale(1), x + scale(3), y - scale(2), MUTED);
            label.right = field.left - scale(4);
            textDraw(dc, item.label, label, TEXT);
            break;
        }
        case Option::Pair: {
            for (int j = 0; j < 2; ++j) {
                int left = j ? pairSplit() + scale(5) : p;
                RECT box{left, top + scale(7), left + scale(14), top + scale(21)};
                bool checked = (item.value & (1 << j)) != 0;
                fill(dc, box, checked ? ACCENT : OUTLINE);
                if (checked) icon(dc, box, Icon::Done, BG, scale(12));
                else { InflateRect(&box, -scale(1), -scale(1)); fill(dc, box, back); }
                RECT caption{left + scale(21), top, (j ? width - p : pairSplit() - scale(2)), top + h};
                textDraw(dc, item.choices[j], caption, TEXT);
            }
            break;
        }
        case Option::Choice: {
            const int count = static_cast<int>(item.choices.size());
            const int start = item.label.empty() || item.lines > 1 ? scale(9) : width - scale(211);
            if (!item.label.empty()) {
                if (item.lines > 1)
                    label.bottom = top + rowHeight();
                else
                    label.right = start - scale(4);
                textDraw(dc, item.label, label, TEXT);
            }
            const int avail = width - start - scale(9);
            for (int j = 0; j < count; ++j) {
                RECT part{
                    start + avail * j / count, top + h - rowHeight() + scale(2),
                    start + avail * (j + 1) / count - 1, top + h - scale(2)};
                bool active = item.value == j;
                fill(dc, part, active ? SELECTED : BG);
                textDraw(dc, item.choices[j], part, active ? ACCENT : TEXT, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            break;
        }
        case Option::Delay:
        case Option::Toggle: {
            const bool checked = item.kind == Option::Delay ? item.checked : item.value != 0;
            if (item.kind == Option::Delay) {
                label.right = width - scale(84);
                fill(dc, {width - scale(79), top + scale(3), width - scale(29), top + scale(25)}, BG);
                textDraw(dc, tr::seconds(), {width - scale(25), top, width - p, top + h}, MUTED);
            }
            const int boxTop = top + (h - scale(14)) / 2;
            RECT box{p, boxTop, p + scale(14), boxTop + scale(14)};
            fill(dc, box, checked ? (item.disabled ? MUTED : ACCENT) : OUTLINE);
            if (checked)
                icon(dc, box, Icon::Done, BG, scale(12));
            else {
                InflateRect(&box, -scale(1), -scale(1));
                fill(dc, box, back);
            }
            label.left += scale(23);
            textDraw(dc, item.label, label, ink);
            break;
        }
        case Option::Height: {
            int y = top + scale(14), start = scale(15), end = width - scale(94);
            int x = start + MulDiv(item.value - kMinVideoHeight, end - start, kMaxVideoHeight - kMinVideoHeight);
            line(dc, start, y, end, y, TRACK, scale(3));
            line(dc, start, y, x, y, ACCENT, scale(2));
            fill(dc, {x - scale(3), top + scale(7), x + scale(4), top + scale(21)}, ACCENT);
            fill(dc, {width - scale(79), top + scale(3), width - scale(29), top + scale(25)}, BG);
            label.left = width - scale(25);
            textDraw(dc, L"px", label, MUTED, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            break;
        }
        case Option::Rename:
            swatch(dc, {p, top + scale(7), p + scale(14), top + scale(21)}, item.id);
            fill(dc, {scale(33), top + scale(3), width - scale(33), top + scale(25)}, BG);
            icon(dc, {width - scale(33), top, width - scale(3), top + h}, Icon::Done, ACCENT, scale(18));
            break;
        case Option::Color:
            label.right -= scale(21);
            swatch(dc, {p, top + (h - scale(14)) / 2, p + scale(14), top + (h - scale(14)) / 2 + scale(14)}, item.id);
            label.left += scale(23);
            textDraw(dc, item.label, label, ink);
            if (item.value)
                icon(dc, {width - scale(32), top, width, top + h}, Icon::Done, ACCENT, scale(15));
            break;
        case Option::SavedLocation:
        case Option::RecentLocation: {
            // Lay out the entire path once. Hover controls paint over its tail.
            const auto parts = locationLabel(item.label);
            const int available = label.right - label.left;
            const auto pixels = [dc](const auto& s) { return measure(dc, s); };
            const std::wstring separator = L" - ";
            const int gap = pixels(separator);
            const int reserve = parts.parent.empty() ? 0 : gap + std::min(available / 3, pixels(parts.parent));
            if (locationFont) SelectObject(dc, locationFont);
            const auto name = abbreviate(parts.name, available - reserve, pixels);
            textDraw(dc, name, label, LOCATION_NAME);
            label.left += pixels(name);
            SelectObject(dc, font);
            if (!parts.parent.empty()) {
                const auto parent = abbreviate(parts.parent, label.right - label.left - gap, pixels, true);
                textDraw(dc, separator + parent, label, MUTED);
            }
            if ((hover && mouseX >= 0) || i == reorderFrom) {
                const bool recent = item.kind == Option::RecentLocation;
                const bool reorder = !recent && (reorderFrom >= 0 || GetKeyState(VK_SHIFT) < 0);
                RECT last{trashLeft(), top, width, top + h};
                fill(dc, last, back);
                icon(dc, last, reorder ? Icon::Grip : Icon::Trash,
                     reorder ? LOCATION_NAME : mouseX >= last.left ? COLORS[1] : TEXT, scale(16));
                if (recent) {
                    RECT star{starLeft(), top, last.left, top + h};
                    fill(dc, star, back);
                    const bool overStar = mouseX >= star.left && mouseX < star.right;
                    icon(dc, star, item.value ? Icon::StarFilled : Icon::Star,
                         item.value || overStar ? ACCENT : TEXT, scale(16));
                }
            }
            break;
        }
        }
    }
    if (reorderFrom >= 0 && hot >= 0 && hot != reorderFrom) {
        const int y = rowTop(hot + (hot > reorderFrom ? 1 : 0)) - offset;
        fill(dc, {p, y - scale(1), width - p, y + scale(1)}, ACCENT);
    }
    const int content = contentHeight();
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
        if (p->locationFont) {
            DeleteObject(p->locationFont);
            p->locationFont = nullptr;
        }
        if (p->window == hwnd)
            p->window = nullptr;
        break;
    case WM_MOUSEACTIVATE:
        if (p->anchorEdit) return MA_NOACTIVATE;
        break;
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE)
            p->close(false);
        return 0;
    case WM_CTLCOLOREDIT: {
        auto dc = reinterpret_cast<HDC>(w);
        SetBkColor(dc, BG);
        SetTextColor(dc, TEXT);
        SetDCBrushColor(dc, BG);
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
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
        if (p->dragging) {
            p->dragHeight(GET_X_LPARAM(l));
            return 0;
        }
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&track);
        p->hoverAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
        return 0;
    }
    case WM_MOUSELEAVE:
        p->mouseX = p->hot = -1;
        if (!p->dragging) p->pressed = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    // The first click on a swatch opens this popup on button down. Its
    // matching button up must not immediately select the first option.
    case WM_LBUTTONDOWN:
        for (int i = 0; i < int(p->editors.size()); ++i) {
            if (p->editors[i] && GetFocus() == p->editors[i] && p->items[i].kind != Option::Rename) {
                p->commitEditor(i);
                SetFocus(hwnd);
                break;
            }
        }
        p->pressed = p->indexAt(GET_Y_LPARAM(l));
        if (p->pressed >= 0 && p->items[p->pressed].location()) {
            const auto& item = p->items[p->pressed];
            if (item.kind == Option::SavedLocation && (w & MK_SHIFT)) {
                // Capture the entire row, including the usual delete hit area.
                // A cancelled drag must never fall through to a normal click.
                p->reorderFrom = p->pressed;
                p->dragStartY = GET_Y_LPARAM(l);
                p->pressed = -1;
                SetCapture(hwnd);
                if (p->contentHeight() > p->height) SetTimer(hwnd, reorderTimer, 100, nullptr);
                p->hoverAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
                return 0;
            }
            p->pressedAction = p->locationAction(item, GET_X_LPARAM(l));
        }
        if (p->pressed >= 0 && p->items[p->pressed].kind == Option::Height &&
            GET_X_LPARAM(l) < p->width - p->scale(83)) {
            p->dragging = true;
            SetCapture(hwnd);
            p->dragHeight(GET_X_LPARAM(l));
        }
        return 0;
    case WM_TIMER:
        if (w == reorderTimer && p->reorderFrom >= 0) p->scrollDrag();
        return 0;
    case WM_CANCELMODE:
        p->cancelReorder();
        break;
    case WM_CAPTURECHANGED:
        p->cancelReorder();
        p->dragging = false;
        return 0;
    case WM_LBUTTONUP: {
        if (p->reorderFrom >= 0) {
            p->dropSaved({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            return 0;
        }
        if (p->dragging) {
            p->dragHeight(GET_X_LPARAM(l));
            p->pressed = -1;
            ReleaseCapture();
            return 0;
        }
        p->hot = p->indexAt(GET_Y_LPARAM(l));
        const int down = p->pressed;
        p->pressed = -1;
        if (p->hot < 0 || p->hot != down) return 0;
        const auto& item = p->items[p->hot];
        if (item.location() && (p->locationAction(item, GET_X_LPARAM(l)) != p->pressedAction ||
                               (item.kind == Option::SavedLocation && (w & MK_SHIFT)))) return 0;
        p->choose(GET_X_LPARAM(l));
        return 0;
    }
    case WM_MOUSEWHEEL:
        p->offset = std::clamp(p->offset - MulDiv(GET_WHEEL_DELTA_WPARAM(w), p->rowHeight() * 3, WHEEL_DELTA),
                               0,
                               std::max(0, p->contentHeight() - p->height));
        p->hot = -1;
        if (p->anchorEdit) p->hoverAt(p->pointer());
        p->layoutEditors();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_KEYDOWN:
        if (w == VK_ESCAPE || w == VK_TAB) {
            if (p->anchorEdit) p->restoreTo(p->anchorEdit);
            p->close(true, w != VK_ESCAPE);
        } else if (w == 'C' && GetKeyState(VK_CONTROL) < 0) {
            for (int i = 0; i < int(p->items.size()); ++i) {
                if (p->items[i].kind == Option::CopyMedia) {
                    p->hot = i;
                    p->choose(0, true);
                    break;
                }
            }
        } else if (w == VK_UP || w == VK_DOWN)
            p->move(w == VK_UP ? -1 : 1);
        else if (w == VK_RETURN || w == VK_SPACE)
            p->choose(0, true);
        else if ((w == VK_LEFT || w == VK_RIGHT) && p->hot >= 0 &&
                 (p->items[p->hot].kind == Option::Choice || p->items[p->hot].kind == Option::Height ||
                  p->items[p->hot].kind == Option::Dropdown || p->items[p->hot].kind == Option::Delay ||
                  p->items[p->hot].kind == Option::Pair))
            p->choose(0, true, w == VK_LEFT ? -1 : 1);
        else if (w == VK_DELETE && p->hot >= 0 && p->items[p->hot].location())
            p->choose(p->width);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}
} // namespace abser
