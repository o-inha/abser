#include "notepad.h"
#include "catalog.h"
#include "localization.h"
#include "ui.h"
#include <commctrl.h>
#include <uxtheme.h>
#include <random>

namespace abser {
namespace {
HMENU controlId(int value) { return reinterpret_cast<HMENU>(static_cast<INT_PTR>(value)); }

// Reject an oversized paste as a whole. ES_MULTILINE counts CRLF as two
// UTF-16 code units. The native limit still applies to typing and IME input.
bool pasteTooLarge(HWND edit) {
    if (!OpenClipboard(edit)) return false;
    bool tooLarge = false;
    if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* p = static_cast<const wchar_t*>(GlobalLock(data))) {
            DWORD start = 0, end = 0;
            SendMessageW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&start), reinterpret_cast<LPARAM>(&end));
            int left = kMaxNoteLength - GetWindowTextLengthW(edit) + int(end - start);
            const size_t count = GlobalSize(data) / sizeof(wchar_t);
            for (size_t i = 0; i < count && p[i] && left >= 0; ++i) {
                if (p[i] == L'\n' && (!i || p[i - 1] != L'\r')) --left;
                --left;
            }
            tooLarge = left < 0;
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    return tooLarge;
}
} // namespace

std::wstring Notepad::text() const {
    std::wstring s(GetWindowTextLengthW(edit) + 1, 0);
    s.resize(GetWindowTextW(edit, s.data(), int(s.size())));
    return s;
}

Notepad::~Notepad() {
    if (textFont) DeleteObject(textFont);
}

NoteView Notepad::view() const {
    if (pending) return pendingView;
    DWORD start{}, end{};
    SendMessageW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&start), reinterpret_cast<LPARAM>(&end));
    const auto row = SendMessageW(edit, EM_GETFIRSTVISIBLELINE, 0, 0);
    const int first = std::max(0, int(SendMessageW(edit, EM_LINEINDEX, row, 0)));
    return {first, wrapping ? 0 : GetScrollPos(edit, SB_HORZ), int(start), int(end)};
}

void Notepad::restoreView(const NoteView& v) {
    const int length = GetWindowTextLengthW(edit);
    SendMessageW(edit, EM_SETSEL, std::min(v.start, length), std::min(v.end, length));
    const int line = int(SendMessageW(edit, EM_LINEFROMCHAR, std::min(v.firstChar, length), 0));
    bars.scrollEditorTo(line, v.left);
    InvalidateRect(margin, nullptr, FALSE);
}

void Notepad::setFont(HFONT base, int size, UINT dpi) {
    LOGFONTW spec{};
    if (!GetObjectW(base, sizeof(spec), &spec)) return;
    spec.lfHeight = -MulDiv(size, dpi, 96);
    const auto font = CreateFontIndirectW(&spec);
    if (!font) return;
    if (edit) {
        const auto before = view();
        SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        if (!pending) restoreView(before);
    }
    if (textFont) DeleteObject(textFont);
    textFont = font;
    EnableWindow(smaller, size > kMinNoteSize);
    EnableWindow(larger, size < kMaxNoteSize);
}

void Notepad::create(HWND parent, HFONT font, const Settings& settings, UINT dpi) {
    owner = parent;
    wrapping = settings.wordWrap;
    pendingView = settings.noteView;
    margin = CreateWindowW(L"STATIC", L"", WS_CHILD | SS_OWNERDRAW, 0, 0, 0, 0,
                           parent, controlId(Margin), nullptr, nullptr);
    setFont(font, settings.noteSize, dpi);
    createEdit(textFont, settings.note);
    refresh();
    // Pick a stable color per logical line for this session. Skip nearby
    // hues on the category wheel, even when two wrapped paragraphs touch.
    std::mt19937 rng(GetTickCount() ^ GetCurrentProcessId());
    unsigned hue = rng() % 9;
    colors.reserve(kMaxNoteLength / 2 + 1);
    for (int i = 0; i <= kMaxNoteLength / 2; ++i) {
        colors.push_back(ui::COLORS[1 + hue]);
        hue = (hue + 3 + rng() % 4) % 9;
    }
}

void Notepad::createEdit(HFONT font, const std::wstring& body) {
    const DWORD style = WS_CHILD | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_WANTRETURN |
                        ES_AUTOVSCROLL | (wrapping ? 0 : WS_HSCROLL | ES_AUTOHSCROLL);
    edit = CreateWindowW(L"EDIT", body.c_str(), style, 0, 0, 0, 0, owner, controlId(Editor), nullptr, nullptr);
    SetWindowTheme(edit, L"DarkMode_Explorer", nullptr);
    SendMessageW(edit, EM_SETLIMITTEXT, kMaxNoteLength, 0);
    SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    SetWindowSubclass(edit, editorProc, 1, reinterpret_cast<DWORD_PTR>(this));
    bars.attachEditor(edit, owner);
    ShowWindow(edit, SW_SHOWNA);
}

void Notepad::layout(RECT area, UINT dpi) {
    for (HWND h : {wrap, smaller, larger, clear, margin, bars.host()})
        ShowWindow(h, open ? SW_SHOWNA : SW_HIDE);
    if (!open) {
        // Keep the text position independent of changes to the hidden
        // browser's viewport and player height.
        pendingView = view();
        pending = true;
        return;
    }
    const int gap = MulDiv(10, dpi, 96), stripe = MulDiv(4, dpi, 96);
    const int height = std::max(1, int(area.bottom - area.top) - gap * 2);
    MoveWindow(margin, 0, area.top + gap, stripe, height, TRUE);
    viewport = {gap, area.top + gap, area.right, area.top + gap + height};
    currentDpi = dpi;
    bars.layout(viewport, dpi);
    if (pending) {
        pending = false;
        restoreView(pendingView);
    }
    InvalidateRect(margin, nullptr, FALSE);
}

void Notepad::rewrap(bool enabled) {
    if (wrapping == enabled) return;
    // The multiline EDIT control determines soft wrapping at creation.
    const auto body = text();
    const auto before = view();
    changing = true;
    wrapping = enabled;
    HWND old = edit;
    bars.detach();
    createEdit(textFont, body);
    bars.layout(viewport, currentDpi);
    restoreView(before);
    DestroyWindow(old);
    changing = false;
    InvalidateRect(wrap, nullptr, FALSE);
}

void Notepad::refresh() {
    SetWindowTextW(clear, undoable() ? tr::undoClear() : tr::clear());
    EnableWindow(clear, undoable() || GetWindowTextLengthW(edit) > 0);
    InvalidateRect(clear, nullptr, FALSE);
}

bool Notepad::notify(HWND source, int event) {
    if (source != edit || changing) return false;
    if (event == EN_VSCROLL || event == EN_CHANGE) InvalidateRect(margin, nullptr, FALSE);
    if (event != EN_CHANGE) return false;
    // Once new typing starts, Undo must never overwrite that new text.
    if (undoable()) {
        backup.clear();
        refresh();
    } else EnableWindow(clear, GetWindowTextLengthW(edit) > 0);
    return true;
}

void Notepad::clearOrUndo() {
    changing = true;
    if (undoable()) {
        SetWindowTextW(edit, backup.c_str());
        SendMessageW(edit, EM_SETSEL, savedStart, savedEnd);
        SendMessageW(edit, EM_SCROLLCARET, 0, 0);
        backup.clear();
    } else {
        backup = text();
        SendMessageW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&savedStart), reinterpret_cast<LPARAM>(&savedEnd));
        SetWindowTextW(edit, L"");
    }
    changing = false;
    refresh();
    InvalidateRect(margin, nullptr, FALSE);
    SetFocus(edit);
}

LRESULT CALLBACK Notepad::editorProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
    auto& pad = *reinterpret_cast<Notepad*>(data);
    if (msg == WM_PASTE && pasteTooLarge(hwnd)) {
        MessageBoxW(pad.owner, tr::noteLimit(), tr::notepad(), MB_OK | MB_ICONINFORMATION);
        return 0;
    }
    if (msg == WM_SETTEXT && l && wcsnlen(reinterpret_cast<const wchar_t*>(l), kMaxNoteLength + 1) > kMaxNoteLength)
        return FALSE;
    const auto result = DefSubclassProc(hwnd, msg, w, l);
    if (msg == WM_PAINT || msg == WM_SETFONT || msg == WM_VSCROLL || msg == WM_MOUSEWHEEL)
        InvalidateRect(pad.margin, nullptr, FALSE);
    return result;
}

void Notepad::drawMargin(HDC dc, RECT bounds) {
    ui::fill(dc, bounds, ui::PANEL);
    if (!wrapping || colors.empty()) return;
    const auto body = text();
    if (body.empty()) return;
    const int first = int(SendMessageW(edit, EM_GETFIRSTVISIBLELINE, 0, 0));
    const int count = int(SendMessageW(edit, EM_GETLINECOUNT, 0, 0));
    auto index = [&](int row) { return int(SendMessageW(edit, EM_LINEINDEX, row, 0)); };
    int start = index(first);
    if (start < 0 || start >= int(body.size())) return;
    size_t logical = std::count(body.begin(), body.begin() + start, L'\n');
    TEXTMETRICW tm{};
    auto old = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(edit, WM_GETFONT, 0, 0)));
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    int y = short(HIWORD(SendMessageW(edit, EM_POSFROMCHAR, start, 0)));
    for (int row = first; row < count && y < bounds.bottom; ++row) {
        const int next = row + 1 < count ? index(row + 1) : -1;
        const bool continuation = start > 0 && body[start - 1] != L'\n';
        const bool wraps = next > 0 && body[next - 1] != L'\n';
        int bottom = y + tm.tmHeight;
        if (next >= 0 && next < int(body.size())) {
            const int pos = short(HIWORD(SendMessageW(edit, EM_POSFROMCHAR, next, 0)));
            if (pos > y) bottom = pos;
        }
        if (continuation || wraps)
            ui::fill(dc, {0, y, bounds.right, bottom}, colors[logical % colors.size()]);
        if (next <= start || next >= int(body.size())) break;
        if (!wraps) ++logical;
        start = next;
        y = bottom;
    }
}
} // namespace abser
