#pragma once
#include <windows.h>

// Shared palette for every Abser window. Use normal web hex values here.
// Rebuild the app after editing. Controls refer to roles, never raw colours.
namespace abser::ui {
constexpr COLORREF hex(unsigned rgb) {
    return RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
}

constexpr COLORREF blend(COLORREF foreground, COLORREF background, int percent) {
    const auto mix = [percent](int fg, int bg) { return (fg * percent + bg * (100 - percent) + 50) / 100; };
    return RGB(mix(GetRValue(foreground), GetRValue(background)),
               mix(GetGValue(foreground), GetGValue(background)),
               mix(GetBValue(foreground), GetBValue(background)));
}

inline constexpr COLORREF
    BG          = hex(0x1C1C1C), // window and title bar
    PANEL       = hex(0x262626), // media browser and input fields
    SURFACE     = hex(0x303030), // menus, folder rows and toolbars
    HOVER       = hex(0x383838),
    SELECTED    = hex(0x3B3B3B),
    PREVIOUS    = hex(0x2F2F2F),
    LINE        = hex(0x404040),
    OUTLINE     = hex(0x767676),
    TEXT        = hex(0xF1F1F1),
    MUTED       = hex(0xAEAEAE),
    ACCENT      = hex(0x00CEDA),
    ON_ACCENT   = hex(0x102326),
    LOCATION_NAME = blend(ACCENT, TEXT, 72),
    VIDEO_SELECTED = blend(ACCENT, PANEL, 75),
    TRACK       = hex(0x555555),
    WAVEFORM    = hex(0x888888),
    SCROLL_THUMB = hex(0x616161),
    SCROLL_HOT  = hex(0x999999),
    VIDEO_MATTE = hex(0x121212),
    BADGE       = hex(0x141414),
    SUCCESS     = hex(0x69DB9B),
    ON_SUCCESS  = hex(0x10281C),
    ONLINE      = hex(0x88BCED),
    WARNING_INK = hex(0xF87579);
inline constexpr BYTE badgeOpacity = 235;

// Category IDs are saved with the files. Keep the order stable.
inline constexpr COLORREF COLORS[11] = {
    MUTED, hex(0xEB6B6F), hex(0xEB9F5B), hex(0xE0CA64), hex(0x9BCA71), hex(0x5CC29F),
    hex(0x5CBED0), hex(0x6E96E0), hex(0xA484DC), hex(0xD581C0), hex(0xCFBCA3)
};
inline COLORREF dimmed(COLORREF c, COLORREF background = BG) {
    return RGB((GetRValue(c) + 2 * GetRValue(background)) / 3, (GetGValue(c) + 2 * GetGValue(background)) / 3,
               (GetBValue(c) + 2 * GetBValue(background)) / 3);
}
} // namespace abser::ui
