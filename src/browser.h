#pragma once
#include "catalog.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace abser {
struct CategoryFilter {
    int solo = -1;
    uint16_t previous = kAllCategories;
    void click(Settings& settings, int category, bool shift) {
        if (category < 0 || category >= int(kCategoryCount)) return;
        auto& mask = settings.categoryMask;
        if (category == 0) {
            mask = mask == kAllCategories ? 0 : kAllCategories;
            solo = -1;
            return;
        }
        const auto bit = static_cast<uint16_t>(1u << category);
        if (shift) {
            mask ^= bit;
            solo = -1;
        } else if (mask == bit) {
            // A single colour can also come from Shift-clicks or an older
            // saved filter. In that case there is no previous solo to undo.
            mask = solo == category && previous != bit ? previous : kAllCategories;
            solo = -1;
        } else {
            if (solo < 0) previous = mask;
            mask = bit;
            solo = category;
        }
    }
};

inline std::vector<SortColumn> visibleColumns(const Settings& s, bool cloud) {
    std::vector<SortColumn> result;
    for (auto c : s.columnOrder) {
        if (c == SortColumn::Duration && s.image())
            continue;
        if (c == SortColumn::Preview && (s.audio() || s.grid))
            continue;
        if (c == SortColumn::Status && !cloud)
            continue;
        if (s.shows(c) || c == SortColumn::Name)
            result.push_back(c);
    }
    return result;
}
// Only move visible headings. Hidden and mode-specific columns retain their slots.
inline void moveColumn(Settings& s, const std::vector<SortColumn>& visible, int from, int to) {
    if (from == to || from < 0 || from >= int(visible.size()) || to < 0 || to >= int(visible.size())) return;
    auto order = visible;
    order.erase(order.begin() + from);
    order.insert(order.begin() + to, visible[from]);
    size_t i = 0;
    for (auto& col : s.columnOrder)
        if (std::find(visible.begin(), visible.end(), col) != visible.end())
            col = order[i++];
}

inline bool matches(const FileEntry& file, const Settings& settings, const std::wstring& foldedQuery) {
    return (file.directory || !settings.categories() || categoryVisible(file.category, settings.categoryMask)) &&
           (foldedQuery.size() < 2 || file.searchName.find(foldedQuery) != std::wstring::npos);
}

inline int gridColumns(int clientWidth, int target, int maximum, int chosen) {
    const int automatic = std::max(1, clientWidth / std::max(1, target));
    if (chosen <= 1)
        return automatic;
    return std::max(chosen, (clientWidth + maximum - 1) / maximum);
}

// Split only for display. Keep the original path for opening and removing
// entries, including UNC shares and folders saved with a trailing slash.
struct LocationLabel {
    std::wstring name, parent;
};
inline LocationLabel locationLabel(const std::wstring& path) {
    const auto end = path.find_last_not_of(L"\\/");
    if (end == path.npos || path[end] == L':') return {path, {}};
    const auto slash = path.find_last_of(L"\\/", end);
    if (slash == path.npos) return {path.substr(0, end + 1), {}};
    return {path.substr(slash + 1, end - slash), path.substr(0, slash + 1)};
}

// Truncation measures actual rendered pixels. Preserve UTF-16 pairs at cuts.
inline size_t safeStart(const std::wstring& s, size_t i) {
    return i < s.size() && s[i] >= 0xdc00 && s[i] <= 0xdfff ? i + 1 : i;
}
inline size_t safeEnd(const std::wstring& s, size_t i) {
    return i && i < s.size() && s[i] >= 0xdc00 && s[i] <= 0xdfff ? i - 1 : i;
}
template <class Measure>
std::wstring abbreviate(const std::wstring& text, int width, Measure measure, bool path = false) {
    if (measure(text) <= width)
        return text;
    if (width <= 0)
        return {};
    const std::wstring dots = L"\u2026";
    size_t prefix = 0;
    if (path) {
        // Keep the volume/share and as much of the first directory as fits
        // within a third of the row. Spend all remaining space on the tail.
        size_t root = text.find_first_of(L"\\/", text.rfind(L"\\\\", 0) == 0 ? 2 : 0);
        if (root != text.npos) {
            prefix = root + 1;
            while (prefix < text.size() && text[prefix] != L'\\' && text[prefix] != L'/' &&
                   measure(text.substr(0, safeStart(text, prefix + 1))) <= width / 3)
                prefix = safeStart(text, prefix + 1);
            while (prefix && measure(text.substr(0, prefix) + dots) > width / 2)
                prefix = safeEnd(text, prefix - 1);
        }
    }
    auto candidate = [&](size_t count) {
        const size_t head = path ? prefix : (count + 1) / 2;
        const size_t tail = path ? count : count / 2;
        return text.substr(0, safeEnd(text, head)) + dots + text.substr(safeStart(text, text.size() - tail));
    };
    size_t lo = 0, hi = text.size() - prefix;
    while (lo < hi) {
        const size_t n = (hi + lo + 1) / 2;
        if (measure(candidate(n)) <= width)
            lo = n;
        else
            hi = n - 1;
    }
    return candidate(lo);
}
} // namespace abser
