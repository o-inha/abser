#pragma once
#include "catalog.h"
#include <ctime>
#include <string_view>

namespace abser {
struct Stamp {
    int day = 0; // local YYYYMMDD
    int minute = -1;
};
inline int monthDays(int y, int m) {
    static constexpr int lengths[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12)
        return 0;
    return lengths[m] + int(m == 2 && y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
}
inline bool validDay(int n) {
    const int y = n / 10000, m = n / 100 % 100, d = n % 100;
    return y >= 1601 && y <= 9999 && d >= 1 && d <= monthDays(y, m);
}
inline bool digit(wchar_t c) {
    return c >= L'0' && c <= L'9';
}
inline int digits(std::wstring_view s, size_t i, size_t n) {
    if (i + n > s.size())
        return -1;
    int v = 0;
    for (; n; --n, ++i) {
        if (!digit(s[i]))
            return -1;
        v = v * 10 + (s[i] - L'0');
    }
    return v;
}
inline int parseDay(std::wstring_view s) {
    if (s.empty())
        return 0;
    int v = -1;
    if (s.size() == 8)
        v = digits(s, 0, 8);
    else if (s.size() == 10 && (s[4] == L'-' || s[4] == L'.' || s[4] == L'/') && s[7] == s[4]) {
        int y = digits(s, 0, 4), m = digits(s, 5, 2), d = digits(s, 8, 2);
        if (m > 0 && d > 0)
            v = y * 10000 + m * 100 + d;
    }
    return validDay(v) ? v : -1;
}
inline int parseClock(std::wstring_view s) {
    if (s.empty())
        return -1;
    auto sep = s.find_first_of(L":.-");
    int h = -1, m = 0;
    if (sep != s.npos && (sep == 1 || sep == 2) && s.size() == sep + 3) {
        h = digits(s, 0, sep);
        m = digits(s, sep + 1, 2);
    } else if (s.size() == 4) {
        h = digits(s, 0, 2);
        m = digits(s, 2, 2);
    } else if (s.size() <= 2)
        h = digits(s, 0, s.size());
    return h >= 0 && h < 24 && m >= 0 && m < 60 ? h * 60 + m : -2;
}
inline Stamp filenameStamp(std::wstring_view s) {
    for (size_t i = 0; i + 8 <= s.size(); ++i) {
        if (!digit(s[i]) || (i && digit(s[i - 1])))
            continue;
        size_t len = digit(s[i + 4]) ? 8 : 10;
        int day = parseDay(s.substr(i, len));
        if (day <= 0)
            continue;
        size_t p = i + len;
        while (p < s.size() && std::wstring_view(L" Tt_-").find(s[p]) != s.npos)
            ++p;
        int minute = -1;
        if (p + 4 <= s.size() && digit(s[p]) && digit(s[p + 1])) {
            minute = parseClock(s.substr(p, digit(s[p + 2]) ? 4 : 5));
        }
        return {day, minute < 0 ? -1 : minute};
    }
    return {};
}
inline Stamp localStamp(int64_t seconds) {
    std::time_t t = static_cast<std::time_t>(seconds);
    std::tm tm{};
#ifdef _WIN32
    if (seconds < 0 || localtime_s(&tm, &t))
        return {};
#else
    if (!localtime_r(&t, &tm))
        return {};
#endif
    return {(tm.tm_year + 1900) * 10000 + (tm.tm_mon + 1) * 100 + tm.tm_mday, tm.tm_hour * 60 + tm.tm_min};
}
struct DateFilter {
    enum Source { Created, Modified, Filename } source = Modified;
    int first = 0, last = 0, from = -1, to = -1;
    bool active() const { return first || last || from >= 0 || to >= 0; }
    bool accepts(Stamp stamp) const {
        if (!active())
            return true;
        if (!stamp.day || stamp.day < first || (last && stamp.day > last))
            return false;
        if (from < 0 && to < 0)
            return true;
        if (stamp.minute < 0)
            return false;
        if (to >= 0 && from > to)
            return stamp.minute >= from || stamp.minute <= to;
        return stamp.minute >= from && (to < 0 || stamp.minute <= to);
    }
    bool matches(const FileEntry& f) const {
        if (!active() || f.directory)
            return true;
        return accepts(source == Filename ? filenameStamp(f.name)
                                          : localStamp(source == Created ? f.created : f.modified));
    }
};
} // namespace abser
