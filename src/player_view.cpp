#include "player_view.h"
#include "catalog.h"
#include "ui.h"
#include <commctrl.h>
#include <windowsx.h>

namespace abser {
using namespace ui;
void PlayerView::create(HWND main, VideoPlayer& engine) {
    owner = main;
    player = &engine;
    auto make = [this](HWND parent, int id, DWORD style, DWORD extra = 0) {
        HWND w = CreateWindowExW(extra,
                                 L"STATIC",
                                 L"",
                                 style,
                                 0,
                                 0,
                                 1,
                                 1,
                                 parent,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                 nullptr,
                                 nullptr);
        SetWindowSubclass(w, proc, 1, reinterpret_cast<DWORD_PTR>(this));
        return w;
    };
    overflow = make(owner, 0, WS_POPUP | WS_CLIPCHILDREN | SS_BLACKRECT, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
    clipWindow = make(owner, 0, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | SS_BLACKRECT | SS_NOTIFY);
    surface = make(clipWindow, 113, WS_CHILD | WS_CLIPSIBLINGS | SS_BLACKRECT | SS_NOTIFY);
    bar = make(clipWindow, 116, WS_CHILD | WS_CLIPSIBLINGS | SS_NOTIFY);
    zoom = make(clipWindow, 117, WS_CHILD | WS_CLIPSIBLINGS | SS_NOTIFY);
    status = make(clipWindow, 118, WS_CHILD | WS_CLIPSIBLINGS | SS_NOTIFY);
}
void PlayerView::collapse() {
    if (!expanded)
        return;
    if (sizing && GetCapture() == sizing)
        ReleaseCapture();
    ShowWindow(clipWindow, SW_HIDE);
    expanded = false;
    SetParent(clipWindow, owner);
    ShowWindow(overflow, SW_HIDE);
}
void PlayerView::hide() {
    if (GetCapture() == bar || (pressed && GetCapture() == pressed))
        ReleaseCapture();
    pressed = nullptr;
    collapse();
    ShowWindow(clipWindow, SW_HIDE);
    duration = 0;
    fraction = 0;
}
void PlayerView::setAlwaysOnTop(bool enabled) {
    // The popup is independent of the owner. Never raise the browser or
    // change focus, size, playback, or the parent of the rendering surface.
    if (!overflow || bool(GetWindowLongPtrW(overflow, GWL_EXSTYLE) & WS_EX_TOPMOST) == enabled) return;
    SetWindowPos(overflow, enabled ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}
void PlayerView::toggle() {
    preference.enlarged = !preference.enlarged;
    if (!preference.enlarged)
        collapse();
    sizeChanged();
    SetFocus(browser());
}
RECT PlayerView::enlargedBounds(RECT picture, int maxHeight) {
    MapWindowPoints(owner, nullptr, reinterpret_cast<POINT*>(&picture), 2);
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &info);
    const RECT work = info.rcWork;
    const double aspect = player->aspect();
    maximum = std::max(1, std::min({maxHeight, int(work.bottom - work.top), int((work.right - work.left) / aspect)}));
    minimum = std::clamp(int(picture.bottom - picture.top), 1, maximum);
    // Fit this frame without changing the saved height for the next clip.
    const int h = preference.height ? std::clamp(scale(preference.height), minimum, maximum) : maximum;
    if (!sizing)
        extendsRight = work.right - picture.right >= picture.left - work.left;
    return mediaPopupBounds(picture, work, aspect, h, extendsRight, sticky);
}
RECT mediaPopupBounds(RECT picture, RECT work, double aspect, int height, bool extendsRight, bool sticky) {
    const int h = std::clamp(height, 1, std::max(1, std::min(int(work.bottom - work.top),
                                                             int((work.right - work.left) / aspect))));
    const int w = std::clamp(int(std::lround(h * aspect)), 1, int(work.right - work.left));
    LONG x = std::clamp(extendsRight ? picture.left : picture.right - w, work.left, work.right - w);
    LONG y =
        std::clamp(sticky ? picture.bottom - h : (picture.top + picture.bottom - h) / 2, work.top, work.bottom - h);
    return {x, y, x + w, y + h};
}
bool PlayerView::onOuterEdge(POINT screen) const {
    if (!expanded || minimum >= maximum)
        return false;
    RECT r{};
    GetWindowRect(clipWindow, &r);
    const int grab = scale(7);
    return PtInRect(&r, screen) && (extendsRight ? screen.x >= r.right - grab : screen.x < r.left + grab);
}
void PlayerView::resizeFromEdge(int screenX, bool final) {
    auto now = GetTickCount64();
    if (!final && now - lastResize < 15)
        return;
    const double delta = double(screenX - grabX) * (extendsRight ? 1 : -1);
    const int height = std::clamp(grabHeight + int(std::lround(delta / player->aspect())), minimum, maximum);
    const int target = std::max(1, MulDiv(height, 96, dpi));
    if (target == preference.height || (!lastResize && height == grabHeight))
        return;
    preference.height = target;
    lastResize = now;
    // Keep the same Media Engine and use the standard placement code so
    // both the anchor and aspect ratio survive docking and monitor changes.
    sizeChanged();
}
void PlayerView::place(RECT box, RECT clip, RECT picture, bool docked, bool synced, int maxHeight, UINT newDpi) {
    dpi = newDpi;
    const bool switchingDock = sticky != docked;
    sticky = docked;
    // The clipping parent and the rendering surface have different parents:
    // don't expose their intermediate positions while switching locations.
    const bool changingParent = preference.enlarged && !expanded && overflow;
    if ((switchingDock || changingParent) && IsWindowVisible(clipWindow))
        ShowWindow(clipWindow, SW_HIDE);
    if (changingParent) {
        SetParent(clipWindow, overflow);
        expanded = GetParent(clipWindow) == overflow;
    }
    auto move = [](HWND window, HWND after, int x, int y, int w, int h, bool show, bool popup = false) {
        RECT current{};
        GetWindowRect(window, &current);
        if (!popup) MapWindowPoints(nullptr, GetParent(window), reinterpret_cast<POINT*>(&current), 2);
        const RECT desired{x, y, x + w, y + h};
        const bool visible = (GetWindowLongPtrW(window, GWL_STYLE) & WS_VISIBLE) != 0;
        if (EqualRect(&current, &desired) && visible == show) return;
        SetWindowPos(window, after, x, y, w, h,
                     SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    };
    if (expanded) {
        const RECT r = enlargedBounds(picture, maxHeight);
        box = clip = picture = {0, 0, r.right - r.left, r.bottom - r.top};
        move(overflow, HWND_TOP, r.left, r.top, clip.right, clip.bottom, true, true);
    }
    const int w = picture.right - picture.left, h = picture.bottom - picture.top;
    RECT old{};
    GetClientRect(surface, &old);
    // Lay out the parent invisibly for dock transfers. Reveal the final
    // surface only after its size, controls and video engine are up to date.
    const bool showNow = !switchingDock && !changingParent;
    move(clipWindow, HWND_TOP, clip.left, clip.top, clip.right - clip.left, clip.bottom - clip.top, showNow);
    move(surface, HWND_BOTTOM, picture.left - clip.left, picture.top - clip.top, w, h, true);
    if (old.right != w || old.bottom != h) player->resize();
    const int height = scale(5), size = scale(23), pad = scale(4);
    move(bar, HWND_TOP, picture.left - clip.left, picture.bottom - clip.top - height, w, height, true);
    move(zoom, HWND_TOP, box.right - clip.left - size - pad,
         box.bottom - clip.top - size - height - pad, size, size, hover && !sticky);
    move(status, HWND_TOP, box.right - clip.left - size - pad, box.top - clip.top + pad,
         size, size, synced && !sticky);
    if (oldDpi != newDpi) {
        oldDpi = newDpi;
        for (HWND item : {zoom, status})
            SetWindowRgn(item, CreateEllipticRgn(0, 0, size, size), TRUE);
    }
    if (!showNow) ShowWindow(clipWindow, SW_SHOWNA);
    updateHover();
    InvalidateRect(zoom, nullptr, FALSE);
    InvalidateRect(bar, nullptr, FALSE);
}
void PlayerView::updateHover() {
    POINT pt{};
    RECT box{};
    GetCursorPos(&pt);
    GetWindowRect(clipWindow, &box);
    bool inside = !sticky && PtInRect(&box, pt);
    if (inside != hover) {
        hover = inside;
        ShowWindow(zoom, hover ? SW_SHOWNA : SW_HIDE);
    }
}
void PlayerView::tick(const AudioSnapshot& playback) {
    if (!IsWindowVisible(clipWindow))
        return;
    updateHover();
    duration = playback.durationSeconds;
    if (!dragging && duration > 0) {
        double next = std::clamp(playback.positionSeconds / duration, 0., 1.);
        if (fraction != next) {
            fraction = next;
            InvalidateRect(bar, nullptr, FALSE);
        }
    }
}
bool PlayerView::seekHit(POINT screen) const {
    RECT track{};
    if (!IsWindowVisible(bar) || !GetWindowRect(bar, &track)) return false;
    track.top -= scale(20);
    return PtInRect(&track, screen);
}
void PlayerView::scrub(int x, bool precise) {
    RECT client{};
    GetClientRect(bar, &client);
    fraction = std::clamp(double(x) / std::max(1L, client.right - 1), 0., 1.);
    InvalidateRect(bar, nullptr, FALSE);
    // Repaint the bar on every pointer event. Bound expensive decoder
    // work during a drag and always send the exact release position.
    const auto now = GetTickCount64();
    if (duration > 0 && (precise || now - lastSeek >= 45)) {
        player->seek(duration * fraction);
        lastSeek = now;
    }
}
LRESULT CALLBACK PlayerView::proc(HWND window, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
    auto& a = *reinterpret_cast<PlayerView*>(data);
    const bool body = window == a.surface || window == a.clipWindow;
    // STATIC sends DBLCLK instead of the second button-down on quick
    // clicks. Each press needs its own capture, even for pause then resume.
    if (msg == WM_LBUTTONDBLCLK) msg = WM_LBUTTONDOWN;
    if (a.fileMouse && a.fileMouse(window, msg, w, l)) return 0;
    // The live video and its controls cover the grid's normal right-click target.
    if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONDBLCLK) return 0;
    if (msg == WM_RBUTTONUP || msg == WM_CONTEXTMENU) {
        POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (msg == WM_RBUTTONUP) ClientToScreen(window, &point);
        else if (point.x == -1 && point.y == -1) GetCursorPos(&point);
        if (a.fileMenu) a.fileMenu(point);
        return 0;
    }
    if (msg == WM_MOUSEACTIVATE)
        return MA_NOACTIVATE;
    if (msg == WM_MOUSEWHEEL && a.browser)
        return SendMessageW(a.browser(), msg, w, l);
    if (msg == WM_NCHITTEST && window == a.clipWindow && !a.sticky && !a.expanded) {
        RECT image{};
        GetWindowRect(a.surface, &image);
        return PtInRect(&image, {GET_X_LPARAM(l), GET_Y_LPARAM(l)}) ? HTCLIENT : HTTRANSPARENT;
    }
    if (body && a.expanded) {
        POINT pt{};
        // A queued press can be delivered after the cursor has already
        // moved. Size from the actual input coordinates, just like seeking.
        if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_MOUSEMOVE) {
            pt = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ClientToScreen(window, &pt);
        } else if (msg == WM_SETCURSOR) GetCursorPos(&pt);
        if (msg == WM_SETCURSOR && (a.sizing || a.onOuterEdge(pt))) {
            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
            return TRUE;
        }
        if (msg == WM_LBUTTONDOWN && a.onOuterEdge(pt)) {
            RECT r{};
            GetWindowRect(a.clipWindow, &r);
            a.grabHeight = r.bottom - r.top;
            a.grabX = pt.x;
            a.sizing = window;
            a.lastResize = 0;
            SetCapture(window);
            return 0;
        }
        if (a.sizing == window) {
            if (msg == WM_CAPTURECHANGED) {
                a.sizing = nullptr;
                return 0;
            }
            if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONUP) {
                a.resizeFromEdge(pt.x, msg == WM_LBUTTONUP);
                if (msg == WM_LBUTTONUP)
                    ReleaseCapture();
                return 0;
            }
        }
    }
    // Keep the five-pixel track and the picture unchanged. Let the bar own
    // capture for the entire gesture, even if it starts just above the bar.
    if (body && (msg == WM_LBUTTONDOWN || msg == WM_SETCURSOR)) {
        POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (msg == WM_SETCURSOR) GetCursorPos(&pt);
        else ClientToScreen(window, &pt);
        if (a.seekHit(pt)) {
            if (msg == WM_SETCURSOR) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            ScreenToClient(a.bar, &pt);
            return SendMessageW(a.bar, WM_LBUTTONDOWN, w, MAKELPARAM(pt.x, 0));
        }
    }
    if (window == a.bar) {
        switch (msg) {
        case WM_LBUTTONDOWN:
            SetCapture(window);
            a.dragging = true;
            a.scrub(GET_X_LPARAM(l), true);
            return 0;
        case WM_MOUSEMOVE:
            if (a.dragging)
                a.scrub(GET_X_LPARAM(l), false);
            return 0;
        case WM_LBUTTONUP:
            if (a.dragging) {
                a.scrub(GET_X_LPARAM(l), true);
                ReleaseCapture();
            }
            return 0;
        case WM_CAPTURECHANGED:
            a.dragging = false;
            return 0;
        }
    }
    bool clickable = window == a.zoom || body;
    if (msg == WM_SETCURSOR && (clickable || window == a.bar)) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    }
    // A preview can appear under the mouse between pressing a file and
    // releasing it. Only a click that began on this control can change size.
    if (msg == WM_CAPTURECHANGED && a.pressed == window)
        a.pressed = nullptr;
    if (clickable && msg == WM_LBUTTONDOWN) {
        if (body && a.filePress) {
            POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ClientToScreen(window, &point);
            a.filePress(window, point);
            return 0;
        }
        a.pressed = window;
        SetCapture(window);
        return 0;
    }
    if (msg == WM_LBUTTONUP && a.pressed == window) {
        RECT bounds{};
        GetClientRect(window, &bounds);
        const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        a.pressed = nullptr;
        ReleaseCapture();
        if (clickable && PtInRect(&bounds, pt))
            a.toggle();
        return 0;
    }
    if (window != a.surface && (msg == WM_PAINT || msg == WM_PRINTCLIENT)) {
        PAINTSTRUCT ps{};
        HDC dc = msg == WM_PAINT ? BeginPaint(window, &ps) : reinterpret_cast<HDC>(w);
        RECT r{};
        GetClientRect(window, &r);
        if (window == a.bar) {
            int pos = int(std::lround(r.right * a.fraction));
            fill(dc, {0, 0, pos, r.bottom}, ACCENT);
            fill(dc, {pos, 0, r.right, r.bottom}, TRACK);
        } else {
            fill(dc, r, VIDEO_MATTE);
            if (window == a.zoom)
                icon(dc, r, a.expanded ? Icon::Shrink : Icon::Expand, TEXT, a.scale(16));
            if (window == a.status)
                icon(dc, r, Icon::Synced, SUCCESS, a.scale(16));
        }
        if (msg == WM_PAINT)
            EndPaint(window, &ps);
        return 0;
    }
    return DefSubclassProc(window, msg, w, l);
}
} // namespace abser
