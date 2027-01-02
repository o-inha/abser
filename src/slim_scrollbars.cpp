#include "localization.h"
#include "slim_scrollbars.h"
#include "theme.h"

#include <windowsx.h>
#include <commctrl.h>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <limits>
#include <utility>

namespace abser {
namespace {
constexpr UINT kRefreshMessage = WM_APP + 0x60;
constexpr UINT_PTR kSubclassId = 0x6A14;
constexpr UINT_PTR kAnimationTimer = 0x6A15;

struct Bitmap {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
    int width = 0, height = 0;
    Bitmap() = default;
    ~Bitmap() { reset(); }
    Bitmap(const Bitmap&) = delete;
    Bitmap& operator=(const Bitmap&) = delete;
    Bitmap(Bitmap&& other) noexcept { swap(other); }
    Bitmap& operator=(Bitmap&& other) noexcept { if(this != &other) {reset();swap(other);}return *this; }
    void swap(Bitmap& other) noexcept {
        std::swap(dc,other.dc);std::swap(bitmap,other.bitmap);std::swap(previous,other.previous);
        std::swap(width,other.width);std::swap(height,other.height);
    }
    void reset() {
        if(dc && previous)SelectObject(dc,previous);
        if(bitmap)DeleteObject(bitmap);
        if(dc)DeleteDC(dc);
        dc=nullptr;bitmap=nullptr;previous=nullptr;width=height=0;
    }
    bool create(HDC reference,int w,int h) {
        reset();if(w<=0||h<=0)return false;
        dc=CreateCompatibleDC(reference);if(!dc)return false;
        bitmap=CreateCompatibleBitmap(reference,w,h);if(!bitmap){reset();return false;}
        previous=SelectObject(dc,bitmap);width=w;height=h;return true;
    }
};
void fill(HDC dc,const RECT& rect,COLORREF color) {
    const HBRUSH brush=CreateSolidBrush(color);FillRect(dc,&rect,brush);DeleteObject(brush);
}
int boundedInt(int64_t value) {
    return static_cast<int>(std::clamp<int64_t>(value,std::numeric_limits<int>::min(),std::numeric_limits<int>::max()));
}
} // namespace

struct SlimScrollbars::Impl {
    struct Rail {
        Impl* owner = nullptr;
        HWND window = nullptr;
        bool vertical = false, hot = false, dragging = false, visible = false;
        int dragOffset = 0, minimum = 0, maximum = 0, position = 0, page = 0;
        int extent = 0, thumbStart = 0, thumbLength = 0;
        RECT bounds{};
        Bitmap canvas;
    };

    HWND list = nullptr, parent = nullptr, clip = nullptr, overlay = nullptr;
    RECT originalRect{}, area{};
    Rail vertical{}, horizontal{};
    unsigned dpi = 96;
    int width = 0, height = 0, bodyTop = 0;
    bool editor = false;
    bool refreshing = false, refreshPosted = false, scrolling = false;
    std::function<void()> changed;
    using Clock = std::chrono::steady_clock;
    Clock::time_point lastTick{}, lastWheel{};
    bool animating = false;
    double position = 0, targetRow = 0;
    Bitmap composedFrame;
    SlimScrollbars::PaintRows paintRows;

    int scale(int value) const { return std::max(1,MulDiv(value,static_cast<int>(dpi),96)); }
    int railSize() const { return scale(8); }
    int bodyHeight() const { return std::max(0,height-bodyTop); }
    int rowHeight() const {
        RECT rect{};const int count=ListView_GetItemCount(list);
        if(count>0&&ListView_GetItemRect(list,std::max(0,ListView_GetTopIndex(list)),&rect,LVIR_BOUNDS))
            return std::max(1,static_cast<int>(rect.bottom-rect.top));
        return scale(29);
    }
    static bool registerClasses() {
        const auto registerOne=[](const wchar_t* name,WNDPROC procedure) {
            WNDCLASSEXW wc{};wc.cbSize=sizeof(wc);wc.hInstance=GetModuleHandleW(nullptr);
            wc.lpszClassName=name;wc.lpfnWndProc=procedure;wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
            return RegisterClassExW(&wc)!=0||GetLastError()==ERROR_CLASS_ALREADY_EXISTS;
        };
        return registerOne(HostClass,HostProc)&&registerOne(ThumbClass,RailProc)&&registerOne(AnimationClass,OverlayProc);
    }
    bool attach(HWND nativeList,HWND originalParent,bool isEditor = false) {
        detach();if(!IsWindow(nativeList)||!IsWindow(originalParent)||!registerClasses())return false;
        list=nativeList;parent=originalParent;editor=isEditor;
        const int idOffset = editor ? 0x10 : 0;
        GetWindowRect(list,&originalRect);MapWindowPoints(HWND_DESKTOP,parent,reinterpret_cast<POINT*>(&originalRect),2);
        clip=CreateWindowExW(WS_EX_CONTROLPARENT,HostClass,editor ? tr::notepad() : tr::listViewport(),WS_CHILD|WS_VISIBLE|WS_CLIPCHILDREN|WS_CLIPSIBLINGS,
            originalRect.left,originalRect.top,std::max(1,static_cast<int>(originalRect.right-originalRect.left)),
            std::max(1,static_cast<int>(originalRect.bottom-originalRect.top)),parent,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(HostId + idOffset)),GetModuleHandleW(nullptr),this);
        if(!clip){list=nullptr;parent=nullptr;return false;}
        SetParent(list,clip);
        SetWindowLongPtrW(list,GWL_STYLE,GetWindowLongPtrW(list,GWL_STYLE)|WS_CLIPSIBLINGS);
        if(!SetWindowSubclass(list,ListProc,kSubclassId,reinterpret_cast<DWORD_PTR>(this))){detach();return false;}
        if (!editor) overlay=CreateWindowExW(WS_EX_NOACTIVATE,AnimationClass,tr::smoothScroll(),WS_CHILD|WS_CLIPSIBLINGS,
            0,0,0,0,clip,reinterpret_cast<HMENU>(static_cast<INT_PTR>(AnimationId)),GetModuleHandleW(nullptr),this);
        vertical.owner=this;vertical.vertical=true;
        horizontal.owner=this;horizontal.vertical=false;
        vertical.window=createRail(vertical,VerticalId + idOffset,tr::verticalScroll());
        horizontal.window=createRail(horizontal,HorizontalId + idOffset,tr::horizontalScroll());
        if((!editor && !overlay)||!vertical.window||!horizontal.window){detach();return false;}
        area=originalRect;refresh();return true;
    }
    HWND createRail(Rail& rail,int id,const wchar_t* name) {
        return CreateWindowExW(WS_EX_NOACTIVATE,ThumbClass,name,WS_CHILD|WS_CLIPSIBLINGS,
            0,0,0,0,clip,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),&rail);
    }
    void detach() {
        cancelAnimation();
        if(IsWindow(list)) {
            RemoveWindowSubclass(list,ListProc,kSubclassId);
            if(IsWindow(parent)){
                SetParent(list,parent);
                SetWindowPos(list,nullptr,originalRect.left,originalRect.top,
                    std::max(1,static_cast<int>(originalRect.right-originalRect.left)),
                    std::max(1,static_cast<int>(originalRect.bottom-originalRect.top)),SWP_NOZORDER|SWP_NOACTIVATE);
            }
        }
        if(IsWindow(clip))DestroyWindow(clip);
        list=parent=clip=overlay=nullptr;vertical=Rail{};horizontal=Rail{};
        refreshing=refreshPosted=false;width=height=bodyTop=0;
    }
    void layout(const RECT& rect,unsigned newDpi) {
        if(!IsWindow(clip))return;
        settleVisualPosition();dpi=newDpi?newDpi:96;area=rect;
        SetWindowPos(clip,nullptr,rect.left,rect.top,std::max(0,static_cast<int>(rect.right-rect.left)),
            std::max(0,static_cast<int>(rect.bottom-rect.top)),SWP_NOZORDER|SWP_NOACTIVATE);
        refresh();
    }
    void scheduleRefresh() {
        if(refreshing||refreshPosted||!IsWindow(clip))return;
        refreshPosted=PostMessageW(clip,kRefreshMessage,0,0)!=FALSE;
    }
    void queryRail(Rail& rail) {
        SCROLLINFO info{};info.cbSize=sizeof(info);info.fMask=SIF_RANGE|SIF_PAGE|SIF_POS;
        const int bar=rail.vertical?SB_VERT:SB_HORZ;
        const LONG_PTR style=GetWindowLongPtrW(list,GWL_STYLE);
        const bool nativeVisible=(style&(rail.vertical?WS_VSCROLL:WS_HSCROLL))!=0;
        if (editor && rail.vertical) {
            // Native EDIT scroll info can be expressed in percentages. Use
            // actual display lines so wrapped text and font changes match.
            RECT text{};
            SendMessageW(list, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&text));
            const auto dc = GetDC(list);
            const auto old = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(list, WM_GETFONT, 0, 0)));
            TEXTMETRICW tm{};
            GetTextMetricsW(dc, &tm);
            SelectObject(dc, old);
            ReleaseDC(list, dc);
            rail.minimum = 0;
            rail.page = std::max(1, int(text.bottom - text.top) / std::max(1, int(tm.tmHeight)));
            rail.maximum = std::max(0, int(SendMessageW(list, EM_GETLINECOUNT, 0, 0)) - rail.page);
            rail.position = int(SendMessageW(list, EM_GETFIRSTVISIBLELINE, 0, 0));
            rail.visible = rail.maximum > 0;
            return;
        }
        const bool hasInfo=GetScrollInfo(list,bar,&info)!=FALSE;
        rail.minimum=hasInfo?info.nMin:0;
        rail.maximum=hasInfo?std::max(info.nMin,boundedInt(static_cast<int64_t>(info.nMax)-std::max<UINT>(info.nPage,1)+1)):0;
        rail.page=hasInfo?boundedInt(info.nPage):0;
        rail.position=hasInfo?std::clamp(info.nPos,rail.minimum,rail.maximum):0;
        rail.visible=nativeVisible&&hasInfo&&rail.maximum>rail.minimum;
    }
    void geometry(Rail& rail) {
        const RECT oldBounds=rail.bounds;
        const int oldStart=rail.thumbStart,oldLength=rail.thumbLength;
        const int inset=scale(3),size=railSize();
        if(rail.vertical)rail.bounds={width-size,bodyTop+inset,width,height-(horizontal.visible?size:0)-inset};
        else rail.bounds={inset,height-size,width-(vertical.visible?size:0)-inset,height};
        rail.extent=std::max(0,static_cast<int>(rail.vertical?rail.bounds.bottom-rail.bounds.top:rail.bounds.right-rail.bounds.left));
        const int64_t total=static_cast<int64_t>(rail.maximum)-rail.minimum+std::max(rail.page,1);
        rail.thumbLength=std::min(rail.extent,std::max(scale(22),static_cast<int>(std::lround(static_cast<double>(rail.extent)*std::max(rail.page,1)/std::max<int64_t>(1,total)))));
        double pos=rail.vertical&&animating?position:rail.position;
        const double fraction=rail.maximum>rail.minimum?std::clamp((pos-rail.minimum)/(rail.maximum-rail.minimum),0.0,1.0):0;
        rail.thumbStart=static_cast<int>(std::lround(fraction*std::max(0,rail.extent-rail.thumbLength)));
        if(!rail.visible||rail.extent<=0){ShowWindow(rail.window,SW_HIDE);return;}
        SetWindowPos(rail.window,HWND_TOP,rail.bounds.left,rail.bounds.top,
            std::max(0,static_cast<int>(rail.bounds.right-rail.bounds.left)),std::max(0,static_cast<int>(rail.bounds.bottom-rail.bounds.top)),SWP_NOACTIVATE|SWP_SHOWWINDOW);
        if(oldStart!=rail.thumbStart||oldLength!=rail.thumbLength||!EqualRect(&oldBounds,&rail.bounds))InvalidateRect(rail.window,nullptr,FALSE);
    }
    void refresh() {
        if(refreshing||!IsWindow(list)||!IsWindow(clip))return;
        refreshing=true;
        RECT client{};GetClientRect(clip,&client);width=static_cast<int>(client.right);height=static_cast<int>(client.bottom);
        if(width>0&&height>0){
            // Keep the native *client* exactly as large as the visible viewport.
            // Its auto-added nonclient bars then live beyond the parent's clip.
            // Recheck because adding one native bar can cause the other to appear.
            for(int attempt=0;attempt<5;++attempt){
                RECT outer{},inside{};GetWindowRect(list,&outer);GetClientRect(list,&inside);
                const int extraW=std::max(0,static_cast<int>((outer.right-outer.left)-inside.right));
                const int extraH=std::max(0,static_cast<int>((outer.bottom-outer.top)-inside.bottom));
                // Leave room for the editor caret at the end of a full line.
                const bool noWrap = editor && (GetWindowLongPtrW(list, GWL_STYLE) & ES_AUTOHSCROLL);
                const int desiredW=std::max(1,width-(editor?railSize():0))+extraW;
                const int desiredH=std::max(1,height-(noWrap?railSize():0))+extraH;
                POINT origin{0,0};ClientToScreen(clip,&origin);
                if(outer.left==origin.x&&outer.top==origin.y&&outer.right-outer.left==desiredW&&outer.bottom-outer.top==desiredH)break;
                SetWindowPos(list,HWND_BOTTOM,0,0,desiredW,desiredH,SWP_NOACTIVATE);
                if (editor) {
                    // Mask the native border even when our rail is hidden.
                    RECT text{};
                    GetClientRect(list, &text);
                    HRGN region = CreateRectRgn(0, 0, text.right, text.bottom);
                    if (region && !SetWindowRgn(list, region, TRUE)) DeleteObject(region);
                }
            }
            RECT header{};const HWND headerWindow=editor ? nullptr : ListView_GetHeader(list);
            if(IsWindow(headerWindow)&&IsWindowVisible(headerWindow)){
                GetWindowRect(headerWindow,&header);MapWindowPoints(HWND_DESKTOP,list,reinterpret_cast<POINT*>(&header),2);
                bodyTop=std::clamp(static_cast<int>(header.bottom),0,height);
            }else bodyTop=0;
            queryRail(vertical);queryRail(horizontal);geometry(vertical);geometry(horizontal);
        }
        refreshing=false;
        if(changed)changed();
    }
    void scrollTo(Rail& rail,int requested) {
        if(!IsWindow(list))return;
        queryRail(rail);const int target=std::clamp(requested,rail.minimum,rail.maximum);
        scrolling=true;
        if (editor) {
            if (rail.vertical) SendMessageW(list, EM_LINESCROLL, 0, target - rail.position);
            else SendMessageW(list, WM_HSCROLL, MAKEWPARAM(SB_THUMBPOSITION, target), 0);
        } else if(rail.vertical){
            const int current=ListView_GetTopIndex(list);
            const int64_t pixels=(static_cast<int64_t>(target)-current)*rowHeight();
            ListView_Scroll(list,0,boundedInt(pixels));
        }else ListView_Scroll(list,target-rail.position,0);
        scrolling=false;refresh();
    }
    void paintBufferedAnimation(HDC destination) {
        if (!animating || !composedFrame.dc || !paintRows) return;
        const int h = rowHeight();
        const int first = int(position);
        const int y = -int(std::lround((position - first) * h));
        const RECT viewport{0, 0, composedFrame.width, composedFrame.height};
        fill(composedFrame.dc, viewport, ui::PANEL);
        paintRows(composedFrame.dc, viewport, first, y, h);
        BitBlt(destination, 0, 0, viewport.right, viewport.bottom, composedFrame.dc, 0, 0, SRCCOPY);
    }
    void cancelAnimation() {
        if (!animating) return;
        KillTimer(clip, kAnimationTimer);
        animating = false;
        composedFrame.reset();
        if (IsWindow(overlay)) ShowWindow(overlay, SW_HIDE);
    }
    void settleVisualPosition(int pointerY = -1) {
        if (!animating) return;
        // The report control only accepts whole rows. Commit once, behind
        // the overlay, so it never flashes a future row between wheel events.
        int row = int(std::lround(position));
        if (pointerY >= bodyTop) {
            const int h = rowHeight(), y = pointerY - bodyTop;
            // Keep the same file under the pointer when the native list
            // snaps to whole rows just before hit testing a click or drag.
            row = int(position) + (y % h + int(std::lround((position - int(position)) * h))) / h;
        }
        scrollTo(vertical, row);
        cancelAnimation();
        refresh();
        RedrawWindow(list, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    }
    void smoothTo(double target) {
        if (!animating) refresh();
        if (!vertical.visible) return;
        targetRow = std::clamp(target, double(vertical.minimum), double(vertical.maximum));
        lastWheel = Clock::now();
        // Keep the same buffer, timer and displayed position across a burst.
        if (animating) return;
        position = ListView_GetTopIndex(list);
        if (position == targetRow) return;
        HDC reference = GetDC(list);
        const bool buffered = paintRows && composedFrame.create(reference, width, bodyHeight());
        ReleaseDC(list, reference);
        if (!buffered || !SetTimer(clip, kAnimationTimer, 15, nullptr)) {
            composedFrame.reset();
            scrollTo(vertical, int(std::lround(targetRow)));
            return;
        }
        lastTick = lastWheel;
        animating = true;
        SetWindowPos(overlay, HWND_TOP, 0, bodyTop, width, bodyHeight(), SWP_NOACTIVATE | SWP_SHOWWINDOW);
        geometry(vertical);
        geometry(horizontal);
        InvalidateRect(overlay, nullptr, FALSE);
        UpdateWindow(overlay);
    }
    void wheel(WPARAM value) {
        UINT lines = 3;
        if (!SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0)) lines = 3;
        if (!lines) return;
        const int delta = GET_WHEEL_DELTA_WPARAM(value);
        if (editor) {
            auto& rail = (GET_KEYSTATE_WPARAM(value) & MK_SHIFT) ? horizontal : vertical;
            queryRail(rail);
            const int step = !rail.vertical ? scale(48) : lines == WHEEL_PAGESCROLL ? rail.page : boundedInt(lines);
            scrollTo(rail, rail.position - MulDiv(delta, step, WHEEL_DELTA));
            return;
        }
        if (GET_KEYSTATE_WPARAM(value) & MK_SHIFT) {
            settleVisualPosition();
            ListView_Scroll(list, -MulDiv(delta, scale(48), WHEEL_DELTA), 0);
            refresh();
            return;
        }
        const int step = lines == WHEEL_PAGESCROLL ? std::max(1, ListView_GetCountPerPage(list)) : boundedInt(lines);
        const double base = animating ? targetRow : ListView_GetTopIndex(list);
        smoothTo(base - double(delta) * step / WHEEL_DELTA);
    }
    void animationTick() {
        if (!animating) return;
        const auto now = Clock::now();
        const double dt = std::chrono::duration<double>(now - lastTick).count();
        lastTick = now;
        const auto idle = now - lastWheel;
        // Follow high-resolution wheel deltas continuously. Only align to a
        // native row after the wheel has gone quiet.
        const double goal = idle < std::chrono::milliseconds(65) ? targetRow : std::round(targetRow);
        position += (goal - position) * (1.0 - std::exp(-dt / .035));
        if (idle >= std::chrono::milliseconds(180) ||
            (idle >= std::chrono::milliseconds(65) && std::abs(goal - position) * rowHeight() < .5)) {
            position = goal;
            settleVisualPosition();
            return;
        }
        InvalidateRect(overlay, nullptr, FALSE);
        geometry(vertical);
        if (changed) changed();
    }
    void railPaint(Rail& rail,HDC dc) {
        RECT full{};GetClientRect(rail.window,&full);
        if(rail.canvas.width!=full.right||rail.canvas.height!=full.bottom)
            rail.canvas.create(dc,static_cast<int>(full.right),static_cast<int>(full.bottom));
        HDC destination=dc;if(rail.canvas.dc)dc=rail.canvas.dc;
        fill(dc,full,ui::PANEL);
        const int thickness=scale(rail.hot||rail.dragging?6:4);
        RECT thumb=full;
        if(rail.vertical){thumb.left=(full.right-thickness)/2;thumb.right=thumb.left+thickness;thumb.top=rail.thumbStart;thumb.bottom=thumb.top+rail.thumbLength;}
        else {thumb.top=(full.bottom-thickness)/2;thumb.bottom=thumb.top+thickness;thumb.left=rail.thumbStart;thumb.right=thumb.left+rail.thumbLength;}
        const HBRUSH brush=CreateSolidBrush(rail.hot||rail.dragging?ui::SCROLL_HOT:ui::SCROLL_THUMB);
        const HGDIOBJ oldBrush=SelectObject(dc,brush),oldPen=SelectObject(dc,GetStockObject(NULL_PEN));
        RoundRect(dc,thumb.left,thumb.top,thumb.right,thumb.bottom,thickness,thickness);
        SelectObject(dc,oldPen);SelectObject(dc,oldBrush);DeleteObject(brush);
        if(rail.canvas.dc)BitBlt(destination,0,0,full.right,full.bottom,dc,0,0,SRCCOPY);
    }
    void railDown(Rail& rail,int coordinate) {
        SetFocus(list);settleVisualPosition();refresh();
        if(coordinate>=rail.thumbStart&&coordinate<rail.thumbStart+rail.thumbLength){
            rail.dragging=true;rail.dragOffset=coordinate-rail.thumbStart;SetCapture(rail.window);InvalidateRect(rail.window,nullptr,FALSE);
        }else{
            const int direction=coordinate<rail.thumbStart?-1:1;
            const int target=boundedInt(static_cast<int64_t>(rail.position)+direction*std::max(rail.page,1));
            if(rail.vertical && !editor)smoothTo(target);else scrollTo(rail,target);
        }
    }
    void railMove(Rail& rail,int coordinate) {
        if(!rail.hot){rail.hot=true;TRACKMOUSEEVENT tracking{sizeof(tracking),TME_LEAVE,rail.window,0};TrackMouseEvent(&tracking);InvalidateRect(rail.window,nullptr,FALSE);}
        if(!rail.dragging)return;
        const int travel=std::max(0,rail.extent-rail.thumbLength);
        const double fraction=travel?std::clamp(static_cast<double>(coordinate-rail.dragOffset)/travel,0.0,1.0):0;
        const int target=rail.minimum+static_cast<int>(std::lround(fraction*(rail.maximum-rail.minimum)));
        scrollTo(rail,target);
    }

    static LRESULT CALLBACK ListProc(HWND hwnd,UINT message,WPARAM wParam,LPARAM lParam,UINT_PTR,DWORD_PTR data) {
        auto* self=reinterpret_cast<Impl*>(data);
        if(message==WM_NCDESTROY){RemoveWindowSubclass(hwnd,ListProc,kSubclassId);if(self->list==hwnd)self->list=nullptr;return DefSubclassProc(hwnd,message,wParam,lParam);}
        if (self->editor) {
            if (message == WM_MOUSEWHEEL && (GET_KEYSTATE_WPARAM(wParam) & MK_SHIFT)) {
                self->wheel(wParam);
                return 0;
            }
            const auto result = DefSubclassProc(hwnd,message,wParam,lParam);
            switch (message) {
            case WM_SIZE: case WM_SETFONT: case WM_SETTEXT: case WM_CHAR: case WM_KEYDOWN:
            case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: case WM_VSCROLL: case WM_HSCROLL:
            case EM_LINESCROLL: case EM_SCROLL: case EM_SCROLLCARET: case EM_REPLACESEL:
            case WM_CUT: case WM_PASTE: case WM_UNDO: case WM_CLEAR:
                self->scheduleRefresh();
            }
            return result;
        }
        if(message==WM_MOUSEWHEEL){self->wheel(wParam);return 0;}
        if(!self->scrolling){
            switch(message){
            case WM_LBUTTONDOWN:case WM_LBUTTONDBLCLK:case WM_RBUTTONDOWN:self->settleVisualPosition(GET_Y_LPARAM(lParam));break;
            case WM_KEYDOWN:case WM_MOUSEHWHEEL:case WM_VSCROLL:case WM_HSCROLL:
            case LVM_SCROLL:case LVM_ENSUREVISIBLE:case LVM_SETITEMSTATE:case LVM_SETCOLUMNWIDTH:
            case LVM_SETIMAGELIST:case WM_SETFONT:self->settleVisualPosition();break;
            case LVM_SETITEMCOUNT:self->cancelAnimation();break;
            default:break;
            }
        }
        const LRESULT result=DefSubclassProc(hwnd,message,wParam,lParam);
        switch(message){
        case WM_SIZE:case WM_WINDOWPOSCHANGED:case WM_STYLECHANGED:case WM_NCCALCSIZE:
        case WM_VSCROLL:case WM_HSCROLL:case WM_MOUSEHWHEEL:case WM_KEYDOWN:
        case LVM_SCROLL:case LVM_ENSUREVISIBLE:case LVM_SETITEMCOUNT:case LVM_SETCOLUMNWIDTH:
        case LVM_INSERTCOLUMNW:case LVM_INSERTCOLUMNA:case LVM_DELETECOLUMN:case LVM_SETIMAGELIST:case WM_SETFONT:
            self->scheduleRefresh();break;
        default:break;
        }
        return result;
    }
    static LRESULT CALLBACK HostProc(HWND hwnd,UINT message,WPARAM wParam,LPARAM lParam) {
        auto* self=reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(message==WM_NCCREATE){self=static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));}
        if(!self)return DefWindowProcW(hwnd,message,wParam,lParam);
        switch(message){
        case WM_COMMAND:
            if (self->editor && (HIWORD(wParam) == EN_CHANGE || HIWORD(wParam) == EN_VSCROLL ||
                                 HIWORD(wParam) == EN_HSCROLL)) self->scheduleRefresh();
            [[fallthrough]];
        case WM_NOTIFY:case WM_CTLCOLOREDIT:case WM_CTLCOLORSTATIC:case WM_CTLCOLORBTN:
            return IsWindow(self->parent)?SendMessageW(self->parent,message,wParam,lParam):0;
        case kRefreshMessage:self->refreshPosted=false;self->refresh();return 0;
        case WM_TIMER:if(wParam==kAnimationTimer){self->animationTick();return 0;}break;
        case WM_SIZE:self->scheduleRefresh();return 0;
        case WM_SETFOCUS:if(IsWindow(self->list))SetFocus(self->list);return 0;
        case WM_MOUSEWHEEL:self->wheel(wParam);return 0;
        case WM_MOUSEHWHEEL:if (self->editor) return 0; return SendMessageW(self->list,message,wParam,lParam);
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:{PAINTSTRUCT ps{};HDC dc=BeginPaint(hwnd,&ps);RECT rect{};GetClientRect(hwnd,&rect);fill(dc,rect,ui::PANEL);EndPaint(hwnd,&ps);return 0;}
        case WM_DESTROY:self->cancelAnimation();return 0;
        case WM_NCDESTROY:if(self->clip==hwnd)self->clip=nullptr;break;
        default:break;
        }
        return DefWindowProcW(hwnd,message,wParam,lParam);
    }
    static LRESULT CALLBACK RailProc(HWND hwnd,UINT message,WPARAM wParam,LPARAM lParam) {
        auto* rail=reinterpret_cast<Rail*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(message==WM_NCCREATE){rail=static_cast<Rail*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(rail));}
        if(!rail||!rail->owner)return DefWindowProcW(hwnd,message,wParam,lParam);
        auto* self=rail->owner;
        switch(message){
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:{PAINTSTRUCT ps{};HDC dc=BeginPaint(hwnd,&ps);self->railPaint(*rail,dc);EndPaint(hwnd,&ps);return 0;}
        case WM_PRINTCLIENT:self->railPaint(*rail,reinterpret_cast<HDC>(wParam));return 0;
        case WM_LBUTTONDOWN:case WM_LBUTTONDBLCLK:self->railDown(*rail,rail->vertical?GET_Y_LPARAM(lParam):GET_X_LPARAM(lParam));return 0;
        case WM_MOUSEMOVE:self->railMove(*rail,rail->vertical?GET_Y_LPARAM(lParam):GET_X_LPARAM(lParam));return 0;
        case WM_LBUTTONUP:if(rail->dragging){rail->dragging=false;ReleaseCapture();InvalidateRect(hwnd,nullptr,FALSE);}return 0;
        case WM_CAPTURECHANGED:rail->dragging=false;InvalidateRect(hwnd,nullptr,FALSE);return 0;
        case WM_MOUSELEAVE:rail->hot=false;InvalidateRect(hwnd,nullptr,FALSE);return 0;
        case WM_MOUSEWHEEL:self->wheel(wParam);return 0;
        case WM_MOUSEHWHEEL:if (self->editor) return 0; return SendMessageW(self->list,message,wParam,lParam);
        case WM_NCDESTROY:rail->window=nullptr;break;
        default:break;
        }
        return DefWindowProcW(hwnd,message,wParam,lParam);
    }
    static LRESULT CALLBACK OverlayProc(HWND hwnd,UINT message,WPARAM wParam,LPARAM lParam) {
        auto* self=reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(message==WM_NCCREATE){self=static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));}
        if(!self)return DefWindowProcW(hwnd,message,wParam,lParam);
        switch(message){
        case WM_NCHITTEST:return HTTRANSPARENT;
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:{PAINTSTRUCT ps{};HDC dc=BeginPaint(hwnd,&ps);self->paintBufferedAnimation(dc);EndPaint(hwnd,&ps);return 0;}
        case WM_PRINTCLIENT:self->paintBufferedAnimation(reinterpret_cast<HDC>(wParam));return 0;
        case WM_NCDESTROY:if(self->overlay==hwnd)self->overlay=nullptr;break;
        default:break;
        }
        return DefWindowProcW(hwnd,message,wParam,lParam);
    }
};

SlimScrollbars::SlimScrollbars():impl_(std::make_unique<Impl>()){}
SlimScrollbars::~SlimScrollbars(){impl_->detach();}
bool SlimScrollbars::attach(HWND list,HWND parent){return impl_->attach(list,parent);}
bool SlimScrollbars::attachEditor(HWND edit,HWND parent){return impl_->attach(edit,parent,true);}
void SlimScrollbars::scrollEditorTo(int firstLine, int left) {
    if (!impl_->editor) return;
    impl_->scrollTo(impl_->vertical,firstLine);
    if (impl_->horizontal.visible) impl_->scrollTo(impl_->horizontal,left);
}
void SlimScrollbars::layout(const RECT& area,unsigned dpi){impl_->layout(area,dpi);}
void SlimScrollbars::refresh(){impl_->refresh();}
void SlimScrollbars::detach(){impl_->detach();}
void SlimScrollbars::onScroll(std::function<void()> callback){impl_->changed=std::move(callback);}
void SlimScrollbars::onPaintRows(PaintRows paint){impl_->paintRows=std::move(paint);}
bool SlimScrollbars::scrolling()const{return impl_->animating || impl_->vertical.dragging;}
double SlimScrollbars::topRow()const{return impl_->animating?impl_->position:ListView_GetTopIndex(impl_->list);}
int SlimScrollbars::bodyOffset()const{return impl_->bodyTop;}
int SlimScrollbars::itemHeight()const{return impl_->rowHeight();}
HWND SlimScrollbars::host()const{return impl_->clip;}
} // namespace abser
