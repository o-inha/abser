#include "ui.h"
#include <objidl.h>
#include <gdiplus.h>
#include <initializer_list>
namespace abser::ui {
void icon(HDC dc, RECT target, Icon kind, COLORREF color, int size) {
    using namespace Gdiplus;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.TranslateTransform((target.left + target.right - size) / 2.f, (target.top + target.bottom - size) / 2.f);
    g.ScaleTransform(size / 24.f, size / 24.f);
    Color tint(255, GetRValue(color), GetGValue(color), GetBValue(color));
    Pen pen(tint, 1.85f);
    pen.SetLineJoin(LineJoinRound);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    auto stroke = [&](std::initializer_list<Point> points) {
        g.DrawLines(&pen, points.begin(), static_cast<INT>(points.size()));
    };
    switch (kind) {
    case Icon::Folder:
        stroke({{2, 19}, {2, 5}, {9, 5}, {12, 8}, {22, 8}, {22, 19}, {2, 19}});
        break;
    case Icon::Star: {
        PointF points[11];
        for (int i = 0; i <= 10; ++i) {
            const double angle = (i * .2 - .5) * 3.14159265, r = i % 2 ? 5.1 : 10;
            points[i] =
                PointF(static_cast<float>(12 + r * std::cos(angle)), static_cast<float>(12 + r * std::sin(angle)));
        }
        g.DrawLines(&pen, points, 11);
        break;
    }
    case Icon::Locations:
        stroke({{6, 5}, {6, 3}, {13, 3}, {16, 6}, {22, 6}, {22, 16}});
        stroke({{2, 20}, {2, 8}, {9, 8}, {12, 11}, {18, 11}, {18, 20}, {2, 20}});
        break;
    case Icon::Trash:
        stroke({{3, 6}, {21, 6}});
        stroke({{9, 6}, {9, 3}, {15, 3}, {15, 6}});
        stroke({{6, 6}, {7, 21}, {17, 21}, {18, 6}});
        stroke({{10, 10}, {10, 17}});
        stroke({{14, 10}, {14, 17}});
        break;
    case Icon::Done:
        pen.SetWidth(2.4f);
        stroke({{3, 12}, {9, 18}, {21, 5}});
        break;
    case Icon::Music:
        stroke({{8, 17}, {8, 6}, {20, 3}, {20, 15}});
        stroke({{8, 10}, {20, 7}});
        g.DrawEllipse(&pen, 2, 15, 6, 5);
        g.DrawEllipse(&pen, 14, 13, 6, 5);
        break;
    case Icon::Video:
        g.DrawRectangle(&pen, 2, 6, 13, 12);
        stroke({{15, 10}, {22, 6}, {22, 18}, {15, 14}});
        break;
    case Icon::Gear: {
        PointF points[33];
        for (int i = 0; i <= 32; ++i) {
            const double a = (i - .5) * 3.14159265 / 16, r = i % 4 < 2 ? 10 : 7.6;
            points[i] = PointF(static_cast<float>(12 + r * std::cos(a)), static_cast<float>(12 + r * std::sin(a)));
        }
        g.DrawLines(&pen, points, 33);
        g.DrawEllipse(&pen, 9, 9, 6, 6);
        break;
    }
    case Icon::Search:
        g.DrawEllipse(&pen, 4, 4, 12, 12);
        stroke({{15, 15}, {21, 21}});
        break;
    case Icon::Cloud:
        g.DrawBezier(&pen, 6, 18, 0, 18, 0, 10, 6, 10);
        g.DrawBezier(&pen, 6, 10, 6, 2, 17, 2, 18, 10);
        g.DrawBezier(&pen, 18, 10, 24, 10, 24, 18, 18, 18);
        stroke({{6, 18}, {18, 18}});
        break;
    case Icon::Synced:
        g.DrawEllipse(&pen, 3, 3, 18, 18);
        stroke({{8, 12}, {11, 15}, {16, 9}});
        break;
    case Icon::Spinner:
        g.DrawArc(&pen, 3, 3, 18, 18, static_cast<REAL>((GetTickCount64() % 900) * .4), 260.f);
        break;
    }
}
void bitmapFit(HDC dc, RECT box, HBITMAP image) {
    BITMAP info{};
    if (!image || !GetObjectW(image, sizeof(info), &info) || info.bmHeight <= 0 || info.bmWidth <= 0)
        return;
    const int w = box.right - box.left, h = box.bottom - box.top;
    if (w <= 0 || h <= 0)
        return;
    const double factor = std::min(double(w) / info.bmWidth, double(h) / info.bmHeight);
    const int dw = static_cast<int>(std::round(info.bmWidth * factor)),
              dh = static_cast<int>(std::round(info.bmHeight * factor));
    HDC src = CreateCompatibleDC(dc);
    auto old = SelectObject(src, image);
    auto mode = SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    StretchBlt(
        dc, box.left + (w - dw) / 2, box.top + (h - dh) / 2, dw, dh, src, 0, 0, info.bmWidth, info.bmHeight, SRCCOPY);
    SetStretchBltMode(dc, mode);
    SelectObject(src, old);
    DeleteDC(src);
}
} // namespace abser::ui
