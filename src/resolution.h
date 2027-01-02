#pragma once
#include <algorithm>
#include <cstdint>
#include <string>

namespace abser {
struct PixelSize {
    uint32_t width = 0, height = 0;
    explicit operator bool() const { return width && height; }
    std::wstring exact() const {
        return *this ? std::to_wstring(width) + L" × " + std::to_wstring(height) : L"";
    }
    std::wstring label() const {
        if (!*this) return {};
        const auto w = std::max(width, height), h = std::min(width, height);
        // Keep familiar cinema and broadcast names for exact matches. For
        // crops and other shapes, compare total pixels on a relative scale.
        struct Format { uint32_t width, height; const wchar_t* name; };
        static constexpr Format formats[] = {
            {160,90,L"90p"}, {256,144,L"144p"}, {320,180,L"180p"}, {320,240,L"240p"},
            {426,240,L"240p"}, {640,360,L"360p"}, {640,480,L"480p"}, {720,480,L"480p"},
            {854,480,L"480p"}, {720,576,L"576p"}, {960,540,L"540p"}, {1024,576,L"576p"},
            {1280,720,L"720p"}, {1600,900,L"900p"}, {1920,1080,L"1080p"}, {2048,1080,L"2K"},
            {2560,1440,L"1440p"}, {2704,1520,L"2.7K"}, {3072,1728,L"3K"},
            {3840,2160,L"4K"}, {4096,2160,L"4K"}, {5120,2700,L"5K"}, {5120,2880,L"5K"},
            {5312,2988,L"5.3K"}, {5760,3240,L"5.7K"}, {6144,3160,L"6K"}, {6144,3456,L"6K"},
            {7680,4320,L"8K"}, {8192,4320,L"8K"}, {11520,6480,L"12K"}, {12288,6480,L"12K"},
            {15360,8640,L"16K"}
        };
        const double pixels = double(w) * h;
        const wchar_t* nearest = nullptr;
        double best = 2.0;
        for (auto f : formats) {
            if (w == f.width && h == f.height) return f.name;
            const double ratio = pixels / (double(f.width) * f.height);
            const double distance = std::max(ratio, 1.0 / ratio);
            if (distance < best) {
                best = distance;
                nearest = f.name;
            }
        }
        if (!nearest) return pixels < 160 * 90 ? L"<90p" : L">16K";
        return std::wstring(L"~") + nearest;
    }
};
} // namespace abser
