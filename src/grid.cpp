#include "localization.h"
#include "grid.h"
#include "browser.h"
#include "ui.h"
#include <windowsx.h>

namespace abser {
using namespace ui;
ThumbnailCaption thumbnailCaption(HDC dc, const FileEntry& file, const Settings& s,
                                  RECT label, UINT dpi, HFONT font, HFONT smallFont) {
    auto scale = [dpi](int n) { return MulDiv(n, dpi, 96); };
    ThumbnailCaption result;
    SelectObject(dc, smallFont);
    if (s.showResolution) result.resolution = file.pixels.label();
    if (s.video() && file.duration >= 0 && std::isfinite(file.duration)) {
        auto seconds = static_cast<long long>(std::round(file.duration));
        wchar_t value[64]{};
        if (seconds >= 3600)
            swprintf(value, 64, L"%lld:%02lld:%02lld", seconds / 3600, seconds / 60 % 60, seconds % 60);
        else
            swprintf(value, 64, L"%lld:%02lld", seconds / 60, seconds % 60);
        result.duration = value;
    }
    const int durationWidth = measure(dc, result.duration);
    const int resolutionWidth = measure(dc, result.resolution);
    SelectObject(dc, font);
    // Keep duration above resolution. With resolution switched off the date
    // row remains available for a long filename's duration, as before.
    const bool durationBelow = s.showDate && !s.showResolution && durationWidth &&
                               measure(dc, file.name) + durationWidth + scale(8) > label.right - label.left;
    auto reserve = [&](RECT& row, int width, int gap) {
        if (!width) return RECT{};
        RECT box{std::max(row.left, row.right - width), row.top, row.right, row.bottom};
        row.right = std::max(row.left, box.left - scale(gap));
        return box;
    };
    result.name = {label.left, label.top, label.right, label.top + scale(17)};
    if (!durationBelow)
        result.durationBox = reserve(result.name, durationWidth, !s.showDate && resolutionWidth ? 5 : 8);
    if (!s.showDate)
        result.resolutionBox = reserve(result.name, resolutionWidth, 8);
    if (!s.truncate && result.name.right > result.name.left) {
        RECT bounds = result.name;
        DrawTextW(dc, file.name.c_str(), -1, &bounds, DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
        result.name.bottom = std::max(result.name.bottom, bounds.bottom);
    }
    result.height = result.name.bottom - label.top;
    if (s.showDate) {
        result.date = {label.left, result.name.bottom, label.right, result.name.bottom + scale(16)};
        result.height += scale(16);
        if (durationBelow) result.durationBox = reserve(result.date, durationWidth, 8);
        else result.resolutionBox = reserve(result.date, resolutionWidth, 8);
    }
    return result;
}
void Grid::create(HWND owner, int id) {
    WNDCLASSW cls{};
    cls.lpfnWndProc = proc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = L"Abser.Grid";
    RegisterClassW(&cls);
    window = CreateWindowW(cls.lpszClassName,
                           tr::thumbnails(),
                           WS_CHILD | WS_TABSTOP | WS_CLIPSIBLINGS,
                           0,
                           0,
                           0,
                           0,
                           owner,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                           cls.hInstance,
                           this);
}
int Grid::topOf(int row) const {
    return tops.empty() ? row * rowHeight : tops[row];
}
int Grid::rowAt(int y) const {
    if (!rows)
        return 0;
    int row = tops.empty() ? y / rowHeight
                           : static_cast<int>(std::upper_bound(tops.begin(), tops.end(), y) - tops.begin()) - 1;
    return std::clamp(row, 0, rows - 1);
}
int Grid::maxOffset() const {
    return std::max(0, topOf(rows) - height);
}
std::pair<int, int> Grid::range() const {
    if (!items)
        return {0, 0};
    return {firstIn(rowAt(offset)), std::min(items, firstIn(rowAt(offset + height - 1) + 1))};
}
int Grid::centerIndex() const {
    if (!items)
        return -1;
    const int row = rowAt(offset + height / 2);
    return std::min({items - 1, firstIn(row + 1) - 1, firstIn(row) + across / 2});
}
int Grid::verticalTarget(int index, int direction) const {
    if (index < 0)
        return direction < 0 ? items - 1 : 0;
    int row = rowFor(index), next = row + direction;
    if (next < 0 || next >= rows)
        return index;
    return std::min({items - 1, firstIn(next + 1) - 1, firstIn(next) + index - firstIn(row)});
}
int Grid::anchor() const {
    if (!items)
        return -1;
    const int current = selected();
    auto [first, last] = range();
    return current >= first && current < last ? current : centerIndex();
}
void Grid::startResize() {
    resizeAnchor = anchor();
    resizing = true;
}
void Grid::endResize() {
    resizing = false;
    resizeAnchor = -1;
}
Grid::Tile Grid::tile(int index) const {
    int row = rowFor(index), col = index - firstIn(row), count = entry(index)->directory ? 1 : across;
    const int gap = scale(5), edge = scale(5), indent = entry(index)->parent ? scale(6) : 0;
    const int w = width - 2 * edge - indent;
    RECT cell{edge + indent + col * w / count, topOf(row) - offset, edge + indent + (col + 1) * w / count, topOf(row + 1) - offset};
    InflateRect(&cell, -scale(2), -scale(2));
    if (entry(index)->directory)
        return {{0, topOf(row) - offset, width, topOf(row + 1) - offset}, {}, {}, {}, {}};
    RECT image{cell.left + gap, cell.top + gap, cell.right - gap, cell.top + gap + previewHeight};
    RECT label{image.left, image.bottom + scale(4), image.right, cell.bottom - scale(3)};
    RECT category{}, status{};
    if (categories) {
        category = {label.left - scale(2), label.top - scale(1), label.left + scale(16), label.top + scale(17)};
        label.left += scale(19);
    }
    if (cloud) {
        int size = std::min<int>(scale(23), image.bottom - image.top);
        status = {
            image.right - scale(4) - size, image.top + scale(4), image.right - scale(4), image.top + scale(4) + size};
    }
    return {cell, image, category, status, label};
}
void Grid::layout(RECT area, int scaleDpi, HFONT font, HFONT smallFont, const Settings& s, int count, bool hasCloud, bool reset,
                  bool preserve) {
    const int keep = reset ? -1 : (resizing ? resizeAnchor : anchor());
    const bool wasTop = offset == 0 && (selected() < 0 || selected() >= range().second);
    dpi = scaleDpi;
    width = area.right - area.left;
    height = area.bottom - area.top;
    categories = s.categories();
    cloud = hasCloud;
    items = count;
    across = gridColumns(width, scale(264), scale(528), s.perRow);
    starts.clear();
    rowIds.clear();
    rows = (items + across - 1) / across;
    if (s.showFolders && items) {
        // A folder always starts a full row. Finish partial rows before
        // switching back to a parent or moving on to a sibling section.
        rowIds.resize(items);
        rows = 0;
        for (int i = 0; i < items; ++rows) {
            starts.push_back(i);
            const auto* first = entry(i);
            const int end = std::min(items, i + (first->directory ? 1 : across));
            do {
                rowIds[i++] = rows;
            } while (i < end && !entry(i)->directory && entry(i)->parent == first->parent);
        }
        starts.push_back(items);
    }
    const int w = std::max(scale(16), (width - 2 * scale(5)) / across - 2 * scale(7));
    previewHeight = MulDiv(w, 9, 16);
    int caption = std::max(scale(17) + (s.showDate ? scale(16) : 0), categories ? scale(17) : 0);
    rowHeight = previewHeight + caption + scale(caption ? 17 : 14);
    tops.clear();
    // The common single-line case is constant-time even for large folders.
    // With wrapping, every cell in a row shares its tallest caption.
    const bool measureCaptions = !s.truncate;
    if ((!starts.empty() || measureCaptions) && rows) {
        HDC dc = measureCaptions ? GetDC(window) : nullptr;
        HGDIOBJ old = dc ? SelectObject(dc, font) : nullptr;
        tops.reserve(rows + 1);
        tops.push_back(0);
        for (int row = 0; row < rows; ++row) {
            if (entry(firstIn(row))->directory) {
                tops.push_back(tops.back() + headerHeight());
                continue;
            }
            int tallest = rowHeight;
            if (dc)
                for (int i = firstIn(row); i < std::min(items, firstIn(row + 1)); ++i) {
                    const auto* f = entry(i);
                    if (!f) continue;
                    const int col = i - firstIn(row), content = width - 2 * scale(5) - (f->parent ? scale(6) : 0);
                    const int cellWidth = (col + 1) * content / across - col * content / across - 2 * (scale(5) + scale(2));
                    auto cap = thumbnailCaption(dc, *f, s, {0, 0, std::max(1, cellWidth - (categories ? scale(19) : 0)), 0},
                                                dpi, font, smallFont);
                    tallest = std::max(tallest, previewHeight + cap.height + scale(17));
                }
            tops.push_back(tops.back() + tallest);
        }
        if (dc) {
            SelectObject(dc, old);
            ReleaseDC(window, dc);
        }
    }
    int target = reset ? 0 : offset;
    if (!preserve && keep >= 0 && keep < items && (!wasTop || resizing || keep == selected()))
        target = (topOf(rowFor(keep)) + topOf(rowFor(keep) + 1) - height) / 2;
    scroll(target, false, false);
    MoveWindow(window, area.left, area.top, width, height, TRUE);
}
// Docking changes the visible height only. Preserve the pixel offset, wheel
// animation and thumbnail measurements, including wrapped captions.
void Grid::setViewportHeight(int pixels) {
    if (height == pixels)
        return;
    height = pixels;
    const int max = maxOffset();
    offset = std::min(offset, max);
    goal = std::min(goal, max);
    from = std::min(from, max);
    SetWindowPos(window, nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(window, nullptr, FALSE);
}
void Grid::scroll(int to, bool animate, bool notify) {
    goal = std::clamp(to, 0, maxOffset());
    if (animate && goal != offset) {
        if (motionStarted) motionStarted();
        started = GetTickCount64();
        from = offset;
        SetTimer(window, 1, 15, nullptr);
    } else {
        KillTimer(window, 1);
        offset = goal;
        if (notify && scrolled)
            scrolled();
        InvalidateRect(window, nullptr, FALSE);
    }
}
void Grid::ensure(int index, int reserved) {
    if (index < 0 || index >= items)
        return;
    const int y = topOf(rowFor(index)), end = topOf(rowFor(index) + 1);
    if (y < offset + reserved || end - y > height - reserved)
        scroll(y - reserved, false);
    else if (end > offset + height)
        scroll(end - height, false);
    else
        scroll(offset, false);
}
RECT Grid::thumb() const {
    if (!maxOffset())
        return {};
    const int length = std::min(height, std::max(scale(20), MulDiv(height, height, topOf(rows))));
    int top = MulDiv(offset, height - length, maxOffset());
    return {width - scale(5), top, width - scale(1), top + length};
}
void Grid::paint(HDC dc) {
    RECT bounds{0, 0, width, height};
    fill(dc, bounds, PANEL);
    if (!items) {
        empty(dc, bounds);
        return;
    }
    auto [first, last] = range();
    RECT dirty{};
    GetClipBox(dc, &dirty);
    for (int i = first; i < last; ++i) {
        auto t = tile(i);
        RECT intersection{};
        if (IntersectRect(&intersection, &t.cell, &dirty)) render(dc, i, t);
        if (sectionEnd && sectionEnd(i)) {
            const int y = topOf(rowFor(i) + 1) - offset - 1;
            line(dc, scale(5), y, width - scale(5), y, SURFACE);
        }
    }
    if (maxOffset())
        fill(dc, thumb(), drag < 0 ? SCROLL_THUMB : SCROLL_HOT);
}
LRESULT CALLBACK Grid::proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* g = reinterpret_cast<Grid*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        g = static_cast<Grid*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(g));
    }
    if (!g)
        return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        bufferedPaint(dc, ps.rcPaint, [&](HDC buffer) { g->paint(buffer); });
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        g->paint(reinterpret_cast<HDC>(wp));
        return 0;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_MOUSEWHEEL: {
        UINT lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        int step = lines == WHEEL_PAGESCROLL ? g->height : std::min(g->height, int(lines) * g->scale(38));
        g->scroll(g->goal - MulDiv(GET_WHEEL_DELTA_WPARAM(wp), step, WHEEL_DELTA), true);
        return 0;
    }
    case WM_TIMER: {
        double t = std::min(1., (GetTickCount64() - g->started) / 125.);
        g->offset = g->goal + int(std::lround((g->from - g->goal) * std::pow(1. - t, 3)));
        if (t >= 1.)
            KillTimer(hwnd, 1);
        if (g->scrolled)
            g->scrolled();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN: {
        SetFocus(hwnd);
        g->scroll(g->offset, false);
        POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (point.x >= g->width - g->scale(8) && g->maxOffset()) {
            auto bar = g->thumb();
            if (point.y >= bar.top && point.y < bar.bottom) {
                g->drag = point.y - bar.top;
                if (g->motionStarted) g->motionStarted();
                SetCapture(hwnd);
            } else
                g->scroll(g->offset + (point.y < bar.top ? -g->height : g->height), true);
            return 0;
        }
        auto [first, last] = g->range();
        for (int i = first; i < last; ++i) {
            auto t = g->tile(i);
            if (!PtInRect(&t.cell, point))
                continue;
            auto hit = msg == WM_RBUTTONDOWN          ? Hit::Menu
                       : PtInRect(&t.category, point) ? Hit::Category
                       : PtInRect(&t.status, point)   ? Hit::Cloud
                                                      : Hit::File;
            ClientToScreen(hwnd, &point);
            g->click(i, hit, point);
            return 0;
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g->drag >= 0) {
            auto bar = g->thumb();
            int travel = g->height - (bar.bottom - bar.top);
            if (travel > 0)
                g->scroll(MulDiv(GET_Y_LPARAM(lp) - g->drag, g->maxOffset(), travel), false);
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if (g->drag >= 0)
            ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        g->drag = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
} // namespace abser
