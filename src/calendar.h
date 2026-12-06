#pragma once
#include "dates.h"
#include <windows.h>
#include <functional>

namespace abser {
class Calendar {
  public:
    void show(HWND owner, HWND restore, POINT origin, int dpi, HFONT font, HFONT smallFont, const DateFilter& initial,
              std::function<void(DateFilter)> apply);
    void close(bool focus = true);
    HWND handle() const { return popup; }

  private:
    HWND popup{}, previous{}, fields[4]{};
    int dpi = 96, year = 0, month = 0, active = 0;
    HFONT font{}, caption{};
    DateFilter draft;
    std::function<void(DateFilter)> apply;
    std::wstring warning;
    int scale(int x) const { return MulDiv(x, dpi, 96); }
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK fieldProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    void paint(HDC);
    void click(int, int);
    void step(int);
    void submit();
    void select(int);
    int firstWeekday() const;
    std::wstring read(int i) const;
};
} // namespace abser
