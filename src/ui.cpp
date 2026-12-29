#include "ui.h"
#include <objidl.h>
#include <gdiplus.h>
#include <initializer_list>
namespace abser::ui {
static Gdiplus::Color tintColor(COLORREF color, BYTE opacity = 255) {
    return Gdiplus::Color(opacity, GetRValue(color), GetGValue(color), GetBValue(color));
}
void pill(HDC dc, RECT box, COLORREF color) {
    using namespace Gdiplus;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    const int d = box.bottom - box.top;
    GraphicsPath shape;
    shape.AddArc(int(box.left), int(box.top), d, d, 90, 180);
    shape.AddArc(int(box.right) - d, int(box.top), d, d, -90, 180);
    shape.CloseFigure();
    SolidBrush brush(tintColor(color));
    g.FillPath(&brush, &shape);
}
void badge(HDC dc, RECT box) {
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    Gdiplus::SolidBrush brush(tintColor(BADGE, badgeOpacity));
    g.FillEllipse(&brush, int(box.left), int(box.top), int(box.right - box.left), int(box.bottom - box.top));
}
void icon(HDC dc, RECT target, Icon kind, COLORREF color, int size) {
    using namespace Gdiplus;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.TranslateTransform((target.left + target.right - size) / 2.f, (target.top + target.bottom - size) / 2.f);
    g.ScaleTransform(size / 24.f, size / 24.f);
    const auto tint = tintColor(color);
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
    case Icon::Grip: {
        SolidBrush dot(tint);
        for (int x : {8, 16})
            for (int y : {5, 12, 19}) g.FillEllipse(&dot, x - 2, y - 2, 4, 4);
        break;
    }
    case Icon::Star:
    case Icon::StarFilled: {
        PointF points[11];
        for (int i = 0; i <= 10; ++i) {
            const double angle = (i * .2 - .5) * 3.14159265, r = i % 2 ? 5.1 : 10;
            points[i] =
                PointF(static_cast<float>(12 + r * std::cos(angle)), static_cast<float>(12 + r * std::sin(angle)));
        }
        if (kind == Icon::StarFilled) {
            SolidBrush brush(tint);
            g.FillPolygon(&brush, points, 10);
        }
        g.DrawLines(&pen, points, 11);
        break;
    }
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
    case Icon::Refresh:
        g.DrawArc(&pen, 3, 3, 18, 18, 17.f, 311.f);
        stroke({{20, 2}, {20, 8}, {14, 8}});
        break;
    case Icon::Notepad:
        g.DrawRectangle(&pen, 4, 4, 16, 17);
        for (int x : {8, 12, 16}) g.DrawLine(&pen, x, 2, x, 6);
        stroke({{8, 10}, {16, 10}});
        stroke({{8, 14}, {16, 14}});
        stroke({{8, 18}, {12, 18}});
        break;
    case Icon::Undo:
        stroke({{9, 3}, {3, 9}, {9, 15}});
        stroke({{3, 9}, {15, 9}});
        g.DrawArc(&pen, 10, 9, 11, 11, -90.f, 180.f);
        stroke({{15, 20}, {10, 20}});
        break;
    case Icon::Music:
        stroke({{8, 17}, {8, 6}, {20, 3}, {20, 15}});
        stroke({{8, 10}, {20, 7}});
        g.DrawEllipse(&pen, 2, 15, 6, 5);
        g.DrawEllipse(&pen, 14, 13, 6, 5);
        break;
    case Icon::Image:
        g.DrawRectangle(&pen, 3, 4, 18, 16);
        g.DrawEllipse(&pen, 7, 7, 3, 3);
        stroke({{3, 17}, {8, 13}, {11, 16}, {16, 10}, {21, 15}});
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
    case Icon::Synced: {
        SolidBrush brush(tint);
        g.FillEllipse(&brush, 1, 1, 22, 22);
        pen.SetColor(tintColor(ON_SUCCESS));
        pen.SetWidth(2.6f);
        stroke({{6, 12}, {10, 16}, {18, 8}});
        break;
    }
    case Icon::Calendar:
        g.DrawRectangle(&pen, 3, 5, 18, 16);
        stroke({{3, 10}, {21, 10}});
        stroke({{8, 3}, {8, 7}});
        stroke({{16, 3}, {16, 7}});
        stroke({{8, 15}, {10, 15}});
        break;
    case Icon::Speaker:
    case Icon::Muted:
        stroke({{2, 9}, {6, 9}, {11, 5}, {11, 19}, {6, 15}, {2, 15}, {2, 9}});
        if (kind == Icon::Muted) {
            stroke({{15, 9}, {21, 15}});
            stroke({{15, 15}, {21, 9}});
        } else {
            g.DrawArc(&pen, 8, 7, 9, 10, -49.f, 98.f);
            g.DrawArc(&pen, 4, 3, 18, 18, -48.f, 96.f);
        }
        break;
    case Icon::Expand:
        stroke({{4, 10}, {4, 4}, {10, 4}});
        stroke({{14, 4}, {20, 4}, {20, 10}});
        stroke({{20, 14}, {20, 20}, {14, 20}});
        stroke({{10, 20}, {4, 20}, {4, 14}});
        break;
    case Icon::Shrink:
        stroke({{4, 10}, {10, 10}, {10, 4}});
        stroke({{14, 4}, {14, 10}, {20, 10}});
        stroke({{20, 14}, {14, 14}, {14, 20}});
        stroke({{10, 20}, {10, 14}, {4, 14}});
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
