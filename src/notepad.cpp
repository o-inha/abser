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

// Bound the clipboard read before allocating anything. Normalize LF/CRLF/CR
// to the same line endings used by the editor and the saved note.
bool readPaste(HWND edit, std::wstring& result) {
    if (!OpenClipboard(edit)) return true;
    bool valid = true;
    if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* p = static_cast<const wchar_t*>(GlobalLock(data))) {
            const size_t bound = std::min<size_t>(GlobalSize(data) / sizeof(wchar_t), kMaxNoteUnits + 1);
            size_t i = 0;
            while (i < bound && p[i] && result.size() <= kMaxNoteUnits) {
                const auto c = p[i++];
                if (c == L'\r' || c == L'\n') {
                    if (c == L'\r' && i < bound && p[i] == L'\n') ++i;
                    result += L"\r\n";
                } else result += c;
            }
            valid = i < bound && result.size() <= kMaxNoteUnits;
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    return valid;
}
} // namespace

bool Notepad::canInsert(std::wstring_view replacement) const {
    DWORD start{}, end{};
    SendMessageW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&start), reinterpret_cast<LPARAM>(&end));
    const std::wstring_view body(accepted);
    if (start > end || end > body.size()) return false;
    if (body.size() - (end - start) + replacement.size() <= kMaxNoteLength) return true;
    return noteLength(body.substr(0, start)) + noteLength(replacement) +
           noteLength(body.substr(end)) <= kMaxNoteLength;
}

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
    accepted = settings.note;
    margin = CreateWindowW(L"STATIC", L"", WS_CHILD | SS_OWNERDRAW, 0, 0, 0, 0,
                           parent, controlId(Margin), nullptr, nullptr);
    setFont(font, settings.noteSize, dpi);
    createEdit(textFont, settings.note);
    refresh();
    // Pick a stable color per logical line for this session. Skip nearby
    // hues on the category wheel, even when two wrapped paragraphs touch.
    std::mt19937 rng(GetTickCount() ^ GetCurrentProcessId());
    const unsigned first = rng() % 9;
    unsigned hue = first;
    // Keep a small repeating palette independent of the maximum note length.
    // End the cycle on a hue that also contrasts with its first entry.
    colors.reserve(256);
    int cycle = 0;
    for (int i = 1; i <= 256; ++i) {
        colors.push_back(ui::COLORS[1 + hue]);
        const unsigned gap = (hue + 9 - first) % 9;
        if (gap >= 3 && gap <= 6) cycle = i;
        hue = (hue + 3 + rng() % 4) % 9;
    }
    colors.resize(cycle);
}

void Notepad::createEdit(HFONT font, const std::wstring& body) {
    const DWORD style = WS_CHILD | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_WANTRETURN |
                        ES_AUTOVSCROLL | (wrapping ? 0 : WS_HSCROLL | ES_AUTOHSCROLL);
    // CreateWindow receives its initial text before we can raise the native
    // length limit. Load the note afterwards, both on startup and on rewrap.
    edit = CreateWindowW(L"EDIT", L"", style, 0, 0, 0, 0, owner, controlId(Editor), nullptr, nullptr);
    SetWindowTheme(edit, L"DarkMode_Explorer", nullptr);
    SendMessageW(edit, EM_SETLIMITTEXT, kMaxNoteUnits, 0);
    SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    if (!body.empty()) SetWindowTextW(edit, body.c_str());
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
    // Catch typing and IME commits as well as native edit commands. A paste
    // is checked before insertion to avoid a partially inserted selection.
    auto current = text();
    if (!noteFits(current)) {
        DWORD caret = 0;
        SendMessageW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&caret), 0);
        const auto excess = current.size() > accepted.size() ? current.size() - accepted.size() : 0;
        const int position = caret > excess ? int(caret - excess) : 0;
        changing = true;
        SetWindowTextW(edit, accepted.c_str());
        SendMessageW(edit, EM_SETSEL, position, position);
        SendMessageW(edit, EM_SCROLLCARET, 0, 0);
        changing = false;
        MessageBeep(MB_OK);
        return false;
    }
    accepted = std::move(current);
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
    if (msg == WM_PASTE) {
        std::wstring insertion;
        if (!readPaste(hwnd, insertion) || !pad.canInsert(insertion))
            MessageBoxW(pad.owner, tr::noteLimit(), tr::notepad(), MB_OK | MB_ICONINFORMATION);
        else if (!insertion.empty())
            SendMessageW(hwnd, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(insertion.c_str()));
        return 0;
    }
    if ((msg == WM_SETTEXT || msg == EM_REPLACESEL) && l) {
        const auto* p = reinterpret_cast<const wchar_t*>(l);
        std::wstring_view value(p, wcsnlen(p, kMaxNoteUnits + 1));
        if (value.size() > kMaxNoteUnits || !(msg == WM_SETTEXT ? noteFits(value) : pad.canInsert(value)))
            return FALSE;
    }
    const auto result = DefSubclassProc(hwnd, msg, w, l);
    // Multiline EDIT does not send EN_CHANGE for WM_SETTEXT (including Clear/Undo).
    if (msg == WM_SETTEXT && result && hwnd == pad.edit) pad.accepted = pad.text();
    if (msg == WM_PAINT || msg == WM_SETFONT || msg == WM_VSCROLL || msg == WM_MOUSEWHEEL)
        InvalidateRect(pad.margin, nullptr, FALSE);
    return result;
}

void Notepad::drawMargin(HDC dc, RECT bounds) {
    ui::fill(dc, bounds, ui::PANEL);
    if (!wrapping || colors.empty()) return;
    const auto& body = accepted;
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
