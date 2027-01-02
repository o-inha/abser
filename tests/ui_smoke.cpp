// Exercises the shipped executable and its real message loop on Windows.
#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "theme.h"
#include "clip.h"
#include <commctrl.h>
#include <ole2.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <shellapi.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iomanip>
#include <iterator>
#include <vector>
#include <stdexcept>
#include <sstream>
#include <string>
#include <thread>

namespace {
constexpr int kPath = 101, kList = 103, kVolume = 104, kPlay = 105, kFilter = 200;
constexpr int kFixtureCount = 64, kVerticalRail = 0x6A11, kHorizontalRail = 0x6A12;
constexpr wchar_t kWindowClass[] = L"AbserWindow";

void require(bool condition, const char* error) {
    if (!condition) throw std::runtime_error(error);
}

void pumpMessages() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
}

template<class Predicate> void waitFor(Predicate predicate, const char* error, int timeoutMs = 5000) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    do {
        pumpMessages();
        if (predicate()) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    } while (std::chrono::steady_clock::now() < until);
    throw std::runtime_error(error);
}

void put16(std::ostream& output, uint16_t n) {
    output.put(static_cast<char>(n)); output.put(static_cast<char>(n >> 8));
}
void put32(std::ostream& output, uint32_t n) {
    put16(output, static_cast<uint16_t>(n)); put16(output, static_cast<uint16_t>(n >> 16));
}
void makeWave(const std::filesystem::path& file) {
    constexpr uint32_t frames = 16000, rate = 8000, dataBytes = frames * 2;
    std::ofstream output(file, std::ios::binary);
    output.write("RIFF", 4); put32(output, 36 + dataBytes); output.write("WAVEfmt ", 8);
    put32(output, 16); put16(output, 1); put16(output, 1); put32(output, rate);
    put32(output, rate * 2); put16(output, 2); put16(output, 16);
    output.write("data", 4); put32(output, dataBytes);
    for (uint32_t i = 0; i < frames; ++i) {
        const double envelope = 0.2 + 0.8 * (1.0 - static_cast<double>(i) / frames);
        put16(output, static_cast<uint16_t>(static_cast<int16_t>(std::sin(i * 0.17) * 1000 * envelope)));
    }
    require(static_cast<bool>(output), "Could not create smoke-test WAV fixture");
}

struct Process {
    PROCESS_INFORMATION info{};
    HWND window{};
    ~Process() {
        if (!info.hProcess) return;
        if (WaitForSingleObject(info.hProcess, 0) == WAIT_TIMEOUT) {
            if (window) PostMessageW(window, WM_CLOSE, 0, 0);
            if (WaitForSingleObject(info.hProcess, 5000) == WAIT_TIMEOUT) {
                TerminateProcess(info.hProcess, 91);
                WaitForSingleObject(info.hProcess, 1000);
            }
        }
        if (info.hThread)
            CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
    }
    bool alive() const { return WaitForSingleObject(info.hProcess, 0) == WAIT_TIMEOUT; }
};

void focusControl(HWND window, HWND control);
void key(HWND window, UINT code);
void clickScreen(POINT point);
void captureWindow(HWND window, const std::filesystem::path& filename);

struct ChildLookup { int id; HWND result{}; };
BOOL CALLBACK findChild(HWND window, LPARAM parameter) {
    auto& lookup = *reinterpret_cast<ChildLookup*>(parameter);
    if (GetDlgCtrlID(window) != lookup.id) return TRUE;
    lookup.result = window; return FALSE;
}
HWND childControl(HWND parent, int id) {
    if (const auto direct = GetDlgItem(parent, id)) return direct;
    ChildLookup lookup{id}; EnumChildWindows(parent, findChild, reinterpret_cast<LPARAM>(&lookup));
    return lookup.result;
}

RECT remoteRect(const Process& process, HWND control, UINT message, WPARAM parameter, RECT initial = {}) {
    void* remote = VirtualAllocEx(process.info.hProcess, nullptr, sizeof(RECT), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    require(remote != nullptr, "Could not allocate native-control test data");
    SIZE_T copied = 0;
    const BOOL written = WriteProcessMemory(process.info.hProcess, remote, &initial, sizeof(initial), &copied);
    if (!written || copied != sizeof(initial)) { VirtualFreeEx(process.info.hProcess, remote, 0, MEM_RELEASE); throw std::runtime_error("Could not write native-control test data"); }
    SendMessageW(control, message, parameter, reinterpret_cast<LPARAM>(remote));
    RECT result{};
    const BOOL read = ReadProcessMemory(process.info.hProcess, remote, &result, sizeof(result), &copied);
    VirtualFreeEx(process.info.hProcess, remote, 0, MEM_RELEASE);
    require(read && copied == sizeof(result), "Could not read native-control rectangle");
    return result;
}

void moveScreen(POINT point) {
    const int left = GetSystemMetrics(SM_XVIRTUALSCREEN), top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN), height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    INPUT event{}; event.type = INPUT_MOUSE;
    event.mi.dx = MulDiv(point.x - left, 65535, width - 1);
    event.mi.dy = MulDiv(point.y - top, 65535, height - 1);
    event.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    require(SendInput(1, &event, sizeof(event)) == 1, "Could not move native test pointer");
}
void mouseButton(DWORD flags) {
    INPUT event{}; event.type = INPUT_MOUSE; event.mi.dwFlags = flags;
    require(SendInput(1, &event, sizeof(event)) == 1, "Could not change native test mouse button");
}
UINT_PTR audioState(const Process& process) {
    return static_cast<UINT_PTR>(SendMessageW(process.window, WM_APP + 5, 0, 0));
}
void waitAudioState(const Process& process, UINT_PTR expected, const char* message) {
    waitFor([&] { require(process.alive(), "App exited while checking playback state"); return audioState(process) == expected; }, message, 1500);
}
struct DragShift {
    INPUT event{};
    explicit DragShift(bool hold) {
        if (!hold) return;
        event.type = INPUT_KEYBOARD;
        event.ki.wVk = VK_SHIFT;
        require(SendInput(1, &event, sizeof(event)) == 1, "Could not hold Shift during drag");
    }
    ~DragShift() {
        if (event.type != INPUT_KEYBOARD) return;
        event.ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(1, &event, sizeof(event));
    }
};

void inputKey(WORD code) {
    INPUT input[2]{};
    input[0].type = INPUT_KEYBOARD; input[0].ki.wVk = code;
    input[1].type = INPUT_KEYBOARD; input[1].ki.wVk = code; input[1].ki.dwFlags = KEYEVENTF_KEYUP;
    require(SendInput(2, input, sizeof(INPUT)) == 2, "Could not inject native drag cancellation key");
}
void pumpFor(int milliseconds) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    while (std::chrono::steady_clock::now() < until) {
        pumpMessages(); std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

class DropTarget final : public IDropTarget {
public:
    ULONG references = 1;
    bool enterCalled = false, entered = false, dropped = false, matchedSource = false;
    HRESULT queryResult = E_PENDING;
    DWORD offeredEffects = DROPEFFECT_NONE, effect = DROPEFFECT_NONE, requestedEffect = DROPEFFECT_COPY;
    DWORD dropKeys = 0;
    std::wstring path, error;
    std::filesystem::path destination, expectedSource;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, IID_IDropTarget)) { *object = static_cast<IDropTarget*>(this); AddRef(); return S_OK; }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override { const ULONG result = --references; if (!result) delete this; return result; }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD, POINTL, DWORD* allowed) override {
        FORMATETC format{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        enterCalled = true; offeredEffects = *allowed;
        queryResult = data ? data->QueryGetData(&format) : E_POINTER;
        entered = queryResult == S_OK;
        *allowed = entered && (*allowed & requestedEffect) ? requestedEffect : DROPEFFECT_NONE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD* allowed) override {
        *allowed = entered && (*allowed & requestedEffect) ? requestedEffect : DROPEFFECT_NONE; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override { entered = false; return S_OK; }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD keys, POINTL, DWORD* allowed) override {
        dropKeys = keys;
        FORMATETC format{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}; STGMEDIUM medium{};
        *allowed = DROPEFFECT_NONE;
        if (!data || FAILED(data->GetData(&format, &medium))) return DV_E_FORMATETC;
        const HDROP files = reinterpret_cast<HDROP>(medium.hGlobal);
        if (DragQueryFileW(files, 0xffffffffu, nullptr, 0) == 1) {
            const UINT length = DragQueryFileW(files, 0, nullptr, 0);
            path.resize(static_cast<size_t>(length) + 1);
            DragQueryFileW(files, 0, path.data(), length + 1); path.resize(length);
            std::error_code identityError;
            matchedSource = std::filesystem::equivalent(std::filesystem::path(path), expectedSource, identityError) && !identityError;
            if (!matchedSource)
                std::wcerr << L"Native drop expected " << expectedSource << L", got " << path << std::endl;
            bool complete = matchedSource;
            if (complete && requestedEffect == DROPEFFECT_MOVE) {
                complete = CopyFileW(path.c_str(), destination.c_str(), TRUE) != FALSE;
                if (!complete) error = L"Target copy failed: " + std::to_wstring(GetLastError());
                if (complete) {
                    // A real shell move target writes the performed effect only
                    // after the original bytes are safely present at destination.
                    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
                    if (!memory) complete = false;
                    else {
                        void* locked = GlobalLock(memory);
                        if (!locked) { GlobalFree(memory); complete = false; }
                        else {
                            *static_cast<DWORD*>(locked) = DROPEFFECT_MOVE; GlobalUnlock(memory);
                            FORMATETC performed{static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"Performed DropEffect")), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
                            STGMEDIUM stored{}; stored.tymed = TYMED_HGLOBAL; stored.hGlobal = memory;
                            const HRESULT accepted = data->SetData(&performed, &stored, TRUE);
                            if (FAILED(accepted)) { GlobalFree(memory); complete = false; error = L"Source rejected performed MOVE: " + std::to_wstring(accepted); }
                        }
                    }
                }
            }
            if (complete) { dropped = true; effect = requestedEffect; *allowed = requestedEffect; }
        }
        ReleaseStgMedium(&medium); return dropped ? S_OK : DV_E_FORMATETC;
    }
};

class DropWindow {
public:
    HWND window{}; DropTarget* target = new DropTarget;
    explicit DropWindow(const RECT& source, DWORD effect, const std::filesystem::path& destination, const std::filesystem::path& expected) {
        target->requestedEffect = effect; target->destination = destination; target->expectedSource = expected;
        WNDCLASSW cls{}; cls.lpfnWndProc = DefWindowProcW; cls.hInstance = GetModuleHandleW(nullptr);
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW); cls.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1); cls.lpszClassName = L"AbserSmokeDropTarget";
        RegisterClassW(&cls);
        RECT work{}; SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const int width = 230, height = 160;
        int x = source.right + 30; if (x + width > work.right) x = std::max(work.left, source.left - width - 30);
        window = CreateWindowExW(WS_EX_TOPMOST, cls.lpszClassName, L"Native file drop test", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                x, source.top + 90, width, height, nullptr, nullptr, cls.hInstance, nullptr);
        require(window && SUCCEEDED(RegisterDragDrop(window, target)), "Could not register native file-drop target");
        UpdateWindow(window);
    }
    ~DropWindow() { if (window) { RevokeDragDrop(window); DestroyWindow(window); } target->Release(); }
};

std::string readText(const std::filesystem::path& path);
void testFileDrag(Process& process, HWND list, const std::filesystem::path& expected,
                  DWORD effect = DROPEFFECT_COPY, const std::filesystem::path& destination = {}, bool cancel = false) {
    const std::string original = readText(expected);
    focusControl(process.window, list); key(list, VK_HOME);
    SendMessageW(list, LVM_ENSUREVISIBLE, 0, FALSE);
    waitFor([&] { return SendMessageW(list, LVM_GETNEXTITEM, static_cast<WPARAM>(-1), LVNI_SELECTED) == 0 && SendMessageW(list, LVM_GETTOPINDEX, 0, 0) == 0; },
            "Could not position first filename for drag");
    RECT sourceWindow{}; GetWindowRect(process.window, &sourceWindow); DropWindow sink(sourceWindow, effect, destination, expected);
    RECT row = remoteRect(process, list, LVM_GETITEMRECT, 0);
    require(row.bottom > row.top, "Could not locate native filename row for dragging");
    const int catWidth = static_cast<int>(SendMessageW(list, LVM_GETCOLUMNWIDTH, 0, 0));
    POINT source{catWidth + 35, (row.top + row.bottom) / 2}; ClientToScreen(list, &source);
    RECT dropRect{}; GetClientRect(sink.window, &dropRect);
    POINT drop{(dropRect.left + dropRect.right) / 2, (dropRect.top + dropRect.bottom) / 2}; ClientToScreen(sink.window, &drop);
    require(WindowFromPoint(source) == list, "Filename drag start is covered by another native window");
    require(WindowFromPoint(drop) == sink.window, "File-drop target is covered by another native window");
    std::cout << "Native drag source=" << source.x << ',' << source.y << " target=" << drop.x << ',' << drop.y << '\n';
    focusControl(process.window, list);
    // Retain the rapid-click gesture, then stop so the following held press
    // must itself start playback before its button-up or any drag movement.
    clickScreen(source); pumpFor(80);
    key(list, VK_DOWN);
    waitFor([&] { return SendMessageW(list, LVM_GETNEXTITEM, -1, LVNI_SELECTED) == 1; },
            "Could not select the different file before drag");
    key(list, VK_ESCAPE);
    waitAudioState(process, 1, "Could not stop audio before testing a held filename press");
    if (cancel) {
        moveScreen(source); mouseButton(MOUSEEVENTF_LEFTDOWN);
        try {
            waitAudioState(process, 3, "Internal drag did not start playback");
            pumpFor(220);
            const auto time = SendMessageW(process.window, WM_APP + 5, 18, 0);
            moveScreen({source.x + std::max(25, GetSystemMetrics(SM_CXDRAG) + 4), source.y + 2});
            waitAudioState(process, 4, "Internal drag did not pause playback");
            const auto paused = SendMessageW(process.window, WM_APP + 5, 18, 0);
            require(paused >= time - 40, "Drag pause reset playback position");
            mouseButton(MOUSEEVENTF_LEFTUP);
            waitAudioState(process, 3, "Releasing inside file area did not resume playback");
            require(SendMessageW(process.window, WM_APP + 5, 18, 0) >= paused - 40,
                    "Internal drag release restarted playback");
            clickScreen(source);
            pumpFor(70);
            require(SendMessageW(process.window, WM_APP + 5, 18, 0) >= paused - 40,
                    "Clicking current audio restarted playback");
        } catch (...) {
            mouseButton(MOUSEEVENTF_LEFTUP);
            throw;
        }
        key(list, VK_DOWN);
        waitFor([&] { return SendMessageW(list, LVM_GETNEXTITEM, -1, LVNI_SELECTED) == 1; },
                "Could not reselect the different file before drag");
        key(list, VK_ESCAPE);
        waitAudioState(process, 1, "Could not stop audio before external drag");
    }
    DragShift shift(effect == DROPEFFECT_MOVE || cancel);
    moveScreen(source); mouseButton(MOUSEEVENTF_LEFTDOWN);
    try {
        // A held click must already play; only crossing the drag threshold pauses.
        waitAudioState(process, 3, "Filename mouse-down did not start audio before release");
        pumpFor(70);
        require(audioState(process) == 3, "Holding a filename still paused playback before dragging");
        const int jitter = std::min(1, std::max(0, (GetSystemMetrics(SM_CXDRAG) - 1) / 2));
        POINT held{}; GetCursorPos(&held);
        require(SetCursorPos(held.x + jitter, held.y) != FALSE, "Could not apply sub-threshold pointer jitter");
        pumpFor(70);
        require(audioState(process) == 3, "Sub-threshold mouse jitter paused normal click playback");
        moveScreen({source.x + std::max(25, GetSystemMetrics(SM_CXDRAG) + 4), source.y + 2});
        waitFor([&] { return GetPropW(process.window, L"Abser.Smoke.DragActive") != nullptr; }, "Crossing drag threshold did not begin native drag", 2000);
        waitAudioState(process, 4, "Beginning a native drag did not pause the playing file");
        moveScreen(drop);

        waitFor([&] { require(process.alive(), "App exited starting file drag"); return sink.target->enterCalled; },
                "Dragged filename did not enter native CF_HDROP target", 4000);
        require(sink.target->entered, "Native file drag did not offer CF_HDROP");
        require((sink.target->offeredEffects & effect) != 0, "Native file drag did not offer requested copy/move effect");
        waitAudioState(process, 4, "Audio resumed while dragging over the native drop target");
        pumpFor(70);
        require(audioState(process) == 4, "Audio did not remain paused while a file was being dragged");
        if (cancel) {
            inputKey(VK_ESCAPE);
            waitFor([&] { return GetPropW(process.window, L"Abser.Smoke.DragActive") == nullptr; }, "Escape did not cancel the native file drag", 4000);
            mouseButton(MOUSEEVENTF_LEFTUP);
        } else {
            mouseButton(MOUSEEVENTF_LEFTUP);
            waitFor([&] { return sink.target->dropped; }, "Native file drop was not completed", 3000);
            waitFor([&] {
                require(process.alive(), "App exited completing native file drag");
                return GetPropW(process.window, L"Abser.Smoke.DragActive") == nullptr;
            }, "Source OLE drag loop did not return after the drop", 4000);
        }
    } catch (...) {
        mouseButton(MOUSEEVENTF_LEFTUP);
        try {
            if (IsWindow(process.window)) captureWindow(process.window, L"ui-smoke-drag-source-failed.bmp");
            if (IsWindow(sink.window)) captureWindow(sink.window, L"ui-smoke-drag-target-failed.bmp");
        } catch (...) { /* Preserve the original drag failure if capture is unavailable. */ }
        POINT cursor{}; GetCursorPos(&cursor);
        GUITHREADINFO sourceGui{sizeof(sourceGui)};
        GetGUIThreadInfo(GetWindowThreadProcessId(process.window, nullptr), &sourceGui);
        std::wcerr << L"Native drop error: " << sink.target->error
                   << L"; entered=" << sink.target->enterCalled << L"; formatHRESULT=" << sink.target->queryResult
                   << L"; offeredEffects=" << sink.target->offeredEffects
                   << L"; dragSerial=" << reinterpret_cast<UINT_PTR>(GetPropW(process.window, L"Abser.Smoke.DragSerial"))
                   << L"; dragActive=" << reinterpret_cast<UINT_PTR>(GetPropW(process.window, L"Abser.Smoke.DragActive"))
                   << L"; dragHRESULT=" << reinterpret_cast<UINT_PTR>(GetPropW(process.window, L"Abser.Smoke.DragResult"))
                   << L"; audioState=" << audioState(process)
                   << L"; cursor=" << cursor.x << L',' << cursor.y
                   << L"; capture=" << sourceGui.hwndCapture << L"; focus=" << sourceGui.hwndFocus << L'\n';
        throw;
    }
    if (cancel) {
        require(!sink.target->dropped, "Cancelled drag unexpectedly dropped a file");
        require(reinterpret_cast<UINT_PTR>(GetPropW(process.window, L"Abser.Smoke.DragResult")) == static_cast<UINT_PTR>(DRAGDROP_S_CANCEL), "Native drag did not report cancellation");
        waitAudioState(process, 4, "Cancelled drag automatically resumed playback");
        require(std::filesystem::is_regular_file(expected) && readText(expected) == original, "Cancelled drag changed the original file");
        std::cout << "Native drag cancellation kept audio paused and source unchanged.\n";
        return;
    }
    require(sink.target->matchedSource, "File drag supplied a different original file");
    require(sink.target->effect == effect, "File drag did not honor native target effect");
    require(bool(sink.target->dropKeys & MK_SHIFT) == (effect == DROPEFFECT_MOVE),
            "Native target did not receive the expected Shift state");
    if (effect == DROPEFFECT_MOVE) {
        waitFor([&] {
            std::error_code error;
            const bool exists = std::filesystem::exists(expected, error);
            return !error && !exists;
        }, "Completed native MOVE did not remove original file");
        require(std::filesystem::is_regular_file(destination) && readText(destination) == original, "Native MOVE destination bytes do not match original");
        waitFor([&] { return SendMessageW(list, LVM_GETITEMCOUNT, 0, 0) == kFixtureCount - 1; }, "File list did not refresh after a native move");
        std::cout << "Native CF_HDROP MOVE passed with exact destination bytes.\n";
    } else {
        require(std::filesystem::is_regular_file(expected) && readText(expected) == original, "Copy drag removed or changed source file");
        waitAudioState(process, 4, "Successful COPY drag automatically resumed playback");
        std::cout << "Native CF_HDROP COPY passed with audio remaining paused.\n";
    }
}

BOOL CALLBACK findWindow(HWND window, LPARAM parameter) {
    auto& process = *reinterpret_cast<Process*>(parameter);
    DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
    if (pid != process.info.dwProcessId) return TRUE;
    wchar_t name[128]{}; GetClassNameW(window, name, 128);
    if (std::wstring(name) != kWindowClass || !IsWindowVisible(window)) return TRUE;
    process.window = window; return FALSE;
}

struct PopupMenu { DWORD processId; HWND window{}; HMENU menu{}; };
BOOL CALLBACK findPopupMenu(HWND window, LPARAM parameter) {
    auto& popup = *reinterpret_cast<PopupMenu*>(parameter);
    DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
    if (pid != popup.processId || !IsWindowVisible(window)) return TRUE;
    wchar_t name[64]{}; GetClassNameW(window, name, 64);
    if (std::wstring(name) != L"Abser.Popup") return TRUE;
    popup.window = window;return FALSE;
}

void clickScreen(POINT point) {
    const int left = GetSystemMetrics(SM_XVIRTUALSCREEN), top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN), height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    require(width > 1 && height > 1, "Native test desktop has invalid dimensions");
    INPUT input[3]{};
    for (auto& event : input) event.type = INPUT_MOUSE;
    input[0].mi.dx = MulDiv(point.x - left, 65535, width - 1);
    input[0].mi.dy = MulDiv(point.y - top, 65535, height - 1);
    input[0].mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    input[1].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    input[2].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    require(SendInput(3, input, sizeof(INPUT)) == 3, "Could not click the native category menu");
}

void captureWindow(HWND window, const std::filesystem::path& filename) {
    RECT rect{}; GetWindowRect(window, &rect);
    const int width = rect.right - rect.left, height = rect.bottom - rect.top;
    HDC screen = GetDC(nullptr), memory = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
    HGDIOBJ old = SelectObject(memory, bitmap);
    const BOOL printed = PrintWindow(window, memory, 2);
    SelectObject(memory, old);
    BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width; info.bmiHeader.biHeight = height;
    info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
    std::vector<unsigned char> pixels(static_cast<size_t>(width) * height * 4);
    const int copied = GetDIBits(memory, bitmap, 0, height, pixels.data(), &info, DIB_RGB_COLORS);
    DeleteObject(bitmap); DeleteDC(memory); ReleaseDC(nullptr, screen);
    require(printed && copied == height, "Could not capture native UI screenshot");
    BITMAPFILEHEADER header{}; header.bfType = 0x4d42; header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
    header.bfSize = header.bfOffBits + static_cast<DWORD>(pixels.size());
    std::ofstream output(filename, std::ios::binary);
    output.write(reinterpret_cast<const char*>(&header), sizeof(header));
    output.write(reinterpret_cast<const char*>(&info.bmiHeader), sizeof(info.bmiHeader));
    output.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
    require(static_cast<bool>(output), "Could not write native UI screenshot");
}

bool renderedWaveform(HWND window) {
    RECT client{}; GetClientRect(window, &client); const UINT dpi = GetDpiForWindow(window);
    const int width = client.right, height = client.bottom;
    if (width <= 0 || height <= MulDiv(150, dpi, 96)) return false;
    BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height; info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr), memory = CreateCompatibleDC(screen); void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &pixels, nullptr, 0); ReleaseDC(nullptr, screen);
    if (!memory || !bitmap || !pixels) { if (bitmap) DeleteObject(bitmap); if (memory) DeleteDC(memory); return false; }
    HGDIOBJ old = SelectObject(memory, bitmap); const BOOL printed = PrintWindow(window, memory, PW_CLIENTONLY | 2); GdiFlush();
    const int x1 = MulDiv(12, dpi, 96), x2 = width - x1;
    const int middle = height - MulDiv(121, dpi, 96), y = middle - MulDiv(5, dpi, 96);
    int columns = 0;
    if (printed && y >= 0 && y < height) {
        const auto* row = static_cast<const uint32_t*>(pixels) + static_cast<size_t>(y) * width;
        for (int x = x1; x < x2; ++x) {
            const uint32_t rgb = row[x] & 0xffffffu;
            if (abser::ui::hex(rgb) == abser::ui::WAVEFORM || abser::ui::hex(rgb) == abser::ui::ACCENT) ++columns;
        }
    }
    SelectObject(memory, old); DeleteObject(bitmap); DeleteDC(memory);
    return columns > (x2 - x1) / 2;
}

void focusControl(HWND window, HWND control) {
    const DWORD targetThread = GetWindowThreadProcessId(window, nullptr);
    const DWORD currentThread = GetCurrentThreadId();
    MSG message{}; PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE); // Create our input queue.
    require(AttachThreadInput(currentThread, targetThread, TRUE) != FALSE, "Could not attach smoke-test input queue");
    SetForegroundWindow(window); SetFocus(control);
    AttachThreadInput(currentThread, targetThread, FALSE);
    waitFor([&] { GUITHREADINFO state{sizeof(state)}; return GetGUIThreadInfo(targetThread, &state) && state.hwndFocus == control; },
            "Could not focus native control", 2000);
}

void key(HWND window, UINT code) {
    require(PostMessageW(window, WM_KEYDOWN, code, 1) != FALSE, "Could not post test key");
    PostMessageW(window, WM_KEYUP, code, static_cast<LPARAM>(0xc0000001u));
}

void openByEnter(Process& process, HWND path, HWND list, const std::filesystem::path& folder, int expectedCount,
                 HWND browser = nullptr) {
    require(SendMessageW(path, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(folder.c_str())) != FALSE, "Could not set address field");
    wchar_t entered[32768]{};
    SendMessageW(path, WM_GETTEXT, 32768, reinterpret_cast<LPARAM>(entered));
    require(folder.wstring() == entered, "Address field did not retain the entered path");
    focusControl(process.window, path); key(path, VK_RETURN);
    try {
        waitFor([&] { require(process.alive(), "App exited while changing folders");
                      return SendMessageW(list, LVM_GETITEMCOUNT, 0, 0) == expectedCount; },
                "Address Enter did not load expected folder");
    } catch (...) {
        wchar_t actual[32768]{};
        SendMessageW(path, WM_GETTEXT, 32768, reinterpret_cast<LPARAM>(actual));
        std::wcerr << L"Expected folder: " << folder.wstring() << L"; address text: " << actual
                   << L"; list count: " << SendMessageW(list, LVM_GETITEMCOUNT, 0, 0) << L'\n';
        throw;
    }
    const DWORD thread = GetWindowThreadProcessId(process.window, nullptr);
    waitFor(
        [&] {
            GUITHREADINFO state{sizeof(state)};
            return GetGUIThreadInfo(thread, &state) && state.hwndFocus == (browser ? browser : list);
        },
        "Opening a folder did not return focus to file list");
}

std::string readText(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

void testFolderShortcuts(HWND window, HWND path);

int testShutdown(const std::filesystem::path& executable) {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / (L"Abser exit " + std::to_wstring(GetCurrentProcessId()) +
                                                   L"-" + std::to_wstring(GetTickCount64()));
    require(fs::create_directory(root), "Cannot create shutdown test folder");
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { std::error_code ec; fs::remove_all(dir, ec); }
    } cleanup{root};
    for (int i = 0; i < 32; ++i) makeWave(root / (std::to_wstring(i) + L".wav"));
    for (int i = 0; i < 4; ++i) makeVideo(root / (std::to_wstring(i) + L".mp4"));
    const auto metadata = root / L"settings.txt";
    enum Scenario { startup, audio, animation, drag, folderDialogs };
    for (auto scenario : {startup, audio, animation, drag, folderDialogs}) {
        const char* names[] = {"startup", "audio playback", "frame extraction", "native drag", "folder picker test"};
        std::cout << "Closing during " << names[scenario] << std::endl;
        std::ofstream(metadata) << "ABSER 1\nS mode " << (scenario == animation ? 1 : 0) << '\n';
        Process child;
        STARTUPINFOW startupInfo{sizeof(startupInfo)};
        auto command = L"\"" + executable.wstring() + L"\" --smoke-test-data \"" +
                       metadata.wstring() + L"\" \"" + root.wstring() + L"\"";
        require(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                               nullptr, nullptr, &startupInfo, &child.info), "Shutdown launch failed");
        waitFor([&] {
            require(child.alive(), "Abser exited during shutdown setup");
            EnumWindows(findWindow, reinterpret_cast<LPARAM>(&child));
            return child.window != nullptr;
        }, "Missing shutdown test window");
        auto list = childControl(child.window, kList);
        if (scenario == animation) {
            focusControl(child.window, childControl(child.window, 112));
            waitFor([&] { return SendMessageW(child.window, WM_APP + 5, 34, 0); },
                    "No animated frame extraction started", 10000);
        } else if (scenario == folderDialogs) {
            waitFor([&] { return SendMessageW(list, LVM_GETITEMCOUNT, 0, 0) == 32; }, "Missing folder fixtures");
            focusControl(child.window, list);
            testFolderShortcuts(child.window, childControl(child.window, kPath));
        } else if (scenario != startup) {
            waitFor([&] { return SendMessageW(list, LVM_GETITEMCOUNT, 0, 0) == 32; }, "Missing audio fixtures");
            focusControl(child.window, list);
            key(list, VK_DOWN);
            waitAudioState(child, 3, "Playback never started before close");
        }
        auto close = [&] {
            require(PostMessageW(child.window, WM_CLOSE, 0, 0), "Could not request exit");
            if (scenario == drag) {
                pumpFor(100);
                inputKey(VK_ESCAPE);
                mouseButton(MOUSEEVENTF_LEFTUP);
            }
            // Wait on the process handle, not the HWND. The destructor's
            // fallback termination on failure must never count as a pass.
            waitFor([&] { return WaitForSingleObject(child.info.hProcess, 0) == WAIT_OBJECT_0; },
                    "Abser process remained alive after close", 5000);
            DWORD status = STILL_ACTIVE;
            require(GetExitCodeProcess(child.info.hProcess, &status), "Missing Abser exit code");
            if (status) {
                std::cerr << "Abser exit code 0x" << std::hex << status << std::dec << std::endl;
                throw std::runtime_error("Abser exited abnormally during shutdown");
            }
        };
        if (scenario == drag) {
            RECT window{}, target{};
            GetWindowRect(child.window, &window);
            DropWindow sink(window, DROPEFFECT_COPY, {}, root / L"0.wav");
            GetWindowRect(sink.window, &target);
            focusControl(child.window, list);
            const auto row = remoteRect(child, list, LVM_GETITEMRECT, 0);
            POINT point{int(SendMessageW(list, LVM_GETCOLUMNWIDTH, 0, 0)) + 35, (row.top + row.bottom) / 2};
            ClientToScreen(list, &point);
            moveScreen(point);
            mouseButton(MOUSEEVENTF_LEFTDOWN);
            try {
                pumpFor(70);
                moveScreen({(target.left + target.right) / 2, (target.top + target.bottom) / 2});
                waitFor([&] { return sink.target->entered; }, "Drag did not reach test target");
                close();
            } catch (...) { mouseButton(MOUSEEVENTF_LEFTUP); throw; }
        } else close();
    }
    std::cout << "Clean process exit at startup, during audio, animated frame extraction and a native drag.\n";
    return 0;
}

std::wstring controlText(HWND control) {
    std::wstring text(SendMessageW(control, WM_GETTEXTLENGTH, 0, 0) + 1, 0);
    text.resize(SendMessageW(control, WM_GETTEXT, text.size(), reinterpret_cast<LPARAM>(text.data())));
    return text;
}

void controlKey(WORD code) {
    INPUT keys[4]{};
    for (int i = 0; i < 4; ++i) {
        keys[i].type = INPUT_KEYBOARD;
        keys[i].ki.wVk = (i == 0 || i == 3) ? VK_CONTROL : code;
        if (i >= 2) keys[i].ki.dwFlags = KEYEVENTF_KEYUP;
    }
    require(SendInput(4, keys, sizeof(INPUT)) == 4, "Ctrl shortcut failed");
}

// Read the real system clipboard in the test process, outside the app.
struct Clipboard {
    explicit Clipboard(DWORD before) {
        waitFor([&] { return GetClipboardSequenceNumber() != before && OpenClipboard(nullptr); },
                "Clipboard did not receive new data");
    }
    ~Clipboard() { CloseClipboard(); }
    std::wstring text() const {
        auto handle = GetClipboardData(CF_UNICODETEXT);
        auto* p = static_cast<const wchar_t*>(GlobalLock(handle));
        require(p != nullptr && !IsClipboardFormatAvailable(CF_HDROP), "Expected plain text alone");
        std::wstring value(p);
        GlobalUnlock(handle);
        return value;
    }
    std::filesystem::path file() const {
        auto drop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
        wchar_t value[4096]{};
        require(drop && DragQueryFileW(drop, 0xffffffffu, nullptr, 0) == 1 && DragQueryFileW(drop, 0, value, 4096),
                "Missing clipboard file");
        auto effect = GetClipboardData(RegisterClipboardFormatW(L"Preferred DropEffect"));
        auto* mode = static_cast<const DWORD*>(GlobalLock(effect));
        require(mode && *mode == DROPEFFECT_COPY, "File paste did not request a copy");
        GlobalUnlock(effect);
        return value;
    }
    void checkAudio(const std::filesystem::path& expected) const {
        require(file() == expected, "Copied a different audio file");
        auto wave = GetClipboardData(CF_WAVE);
        const auto data = readText(expected);
        auto* p = GlobalLock(wave);
        require(p && GlobalSize(wave) >= data.size() && std::memcmp(p, data.data(), data.size()) == 0,
                "Clipboard PCM did not match the whole test WAV");
        GlobalUnlock(wave);
    }
    std::vector<DWORD> videoPixels() const {
        auto dib = GetClipboardData(CF_DIBV5);
        auto* info = static_cast<const BITMAPV5HEADER*>(GlobalLock(dib));
        require(info && info->bV5Width == 160 && info->bV5Height == 90 && info->bV5BitCount == 32 &&
                GlobalSize(dib) >= sizeof(*info) + 160 * 90 * 4 && !IsClipboardFormatAvailable(CF_HDROP),
                "Copy frame must supply original-size image pixels alone");
        auto* bits = reinterpret_cast<const DWORD*>(info + 1);
        std::vector<DWORD> pixels(160 * 90);
        for (int y = 0; y < 90; ++y)
            std::copy_n(bits + (89 - y) * 160, 160, pixels.data() + y * 160);
        GlobalUnlock(dib);
        require(GetClipboardData(CF_DIB) && GetClipboardData(CF_BITMAP), "Frame is not pasteable as a bitmap");
        return pixels;
    }
    void checkImage() const {
        auto dib = GetClipboardData(CF_DIBV5);
        auto* info = static_cast<const BITMAPV5HEADER*>(GlobalLock(dib));
        require(info && info->bV5Width == 128 && info->bV5Height == 80 && info->bV5BitCount == 32 &&
                    GlobalSize(dib) >= sizeof(*info) + 128 * 80 * 4, "Clipboard lost the original image size");
        auto* pixels = reinterpret_cast<const DWORD*>(info + 1);
        require(((pixels[0] >> 8) & 255) == 60 && ((pixels[100] >> 8) & 255) == 160 &&
                (pixels[128] >> 16 & 255) == (pixels[0] >> 16 & 255) + 1, "Clipboard image pixels incorrect");
        GlobalUnlock(dib);
        require(GetClipboardData(CF_DIB) && GetClipboardData(CF_BITMAP), "Standard bitmap paste is unavailable");
    }
};

BOOL CALLBACK findFormat(HWND window, LPARAM data) {
    wchar_t name[64]{};
    GetClassNameW(window, name, 64);
    if (std::wstring(name) == L"ComboBox" && IsWindowVisible(window) &&
        SendMessageW(window, CB_GETCOUNT, 0, 0) == 2) {
        *reinterpret_cast<HWND*>(data) = window;
        return FALSE;
    }
    return TRUE;
}

void checkFrameSave(HWND owner, const std::filesystem::path& directory, const std::vector<DWORD>& expected, bool png) {
    HWND dialog = nullptr, formats = nullptr;
    waitFor([&] {
        dialog = GetLastActivePopup(owner);
        if (!IsWindowVisible(dialog) || IsWindowEnabled(owner)) return false;
        EnumChildWindows(dialog, findFormat, reinterpret_cast<LPARAM>(&formats));
        return formats != nullptr;
    }, "Save frame as did not open a two-format dialog", 6000);
    require(SendMessageW(formats, CB_GETCURSEL, 0, 0) == 0, "JPEG should be selected by default");
    if (png) {
        // The shell can return keyboard focus to the filename as the dialog
        // finishes opening. Open the list and choose the actual second row.
        pumpFor(200);
        SendMessageW(formats, CB_SHOWDROPDOWN, TRUE, 0);
        COMBOBOXINFO info{sizeof(info)};
        waitFor([&] { return GetComboBoxInfo(formats, &info) && IsWindowVisible(info.hwndList); },
                "File format list did not open");
        RECT row{};
        require(SendMessageW(info.hwndList, LB_GETITEMRECT, 1, reinterpret_cast<LPARAM>(&row)) != LB_ERR,
                "PNG format row missing");
        POINT point{(row.left + row.right) / 2, (row.top + row.bottom) / 2};
        ClientToScreen(info.hwndList, &point);
        clickScreen(point);
        waitFor([&] { return SendMessageW(formats, CB_GETCURSEL, 0, 0) == 1; }, "Could not select PNG");
    }
    pumpFor(100);
    PostMessageW(GetDlgItem(dialog, IDOK), BM_CLICK, 0, 0);
    waitFor([&] { return !IsWindow(dialog) && IsWindowEnabled(owner); }, "Save As did not close");
    std::filesystem::path output;
    waitFor([&] {
        for (const auto& entry : std::filesystem::directory_iterator(directory))
            if (entry.path().extension() == (png ? L".png" : L".jpg")) output = entry.path();
        return !output.empty();
    }, "Frame export did not create an image with the selected extension");
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapSource> bgra;
    GUID format{};
    UINT width = 0, height = 0;
    std::vector<DWORD> pixels(expected.size());
    require(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateDecoderFromFilename(output.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder)) &&
            SUCCEEDED(decoder->GetContainerFormat(&format)) && format == (png ? GUID_ContainerFormatPng : GUID_ContainerFormatJpeg) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&width, &height)) &&
            width == 160 && height == 90 && SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &bgra)) &&
            SUCCEEDED(bgra->CopyPixels(nullptr, width * 4, UINT(pixels.size() * 4), reinterpret_cast<BYTE*>(pixels.data()))),
            "Saved frame did not decode at native size in the selected format");
    if (png) require(pixels == expected, "PNG differs from the copied paused frame");
    else {
        long long difference = 0;
        for (size_t i = 0; i < pixels.size(); ++i)
            for (int channel : {0, 8, 16})
                difference += std::abs(int(BYTE(pixels[i] >> channel)) - int(BYTE(expected[i] >> channel)));
        require(difference < 3LL * 3 * width * height, "JPEG did not match the copied frame");
    }
}

std::vector<std::string> locationsIn(const std::filesystem::path& data, const std::string& kind) {
    std::istringstream input(readText(data));
    std::vector<std::string> values;
    std::string line, prefix = "S " + kind + " ";
    while (std::getline(input, line)) {
        if (line.find(prefix) != 0) continue;
        std::string path;
        if (std::istringstream(line.substr(prefix.size())) >> std::quoted(path)) values.push_back(path);
    }
    return values;
}

void testLocations(HWND window, HWND menu, UINT dpi, const std::filesystem::path& metadata,
                   const std::filesystem::path& audio, const std::filesystem::path& empty) {
    auto px = [dpi](int n) { return MulDiv(n, dpi, 96); };
    const int row = px(23), section = 2 * px(8) + px(20);
    const int savedY = px(4) + 2 * row + section + row / 2;
    const int recentY = savedY + 2 * row + section;
    auto at = [&](int right, int y) {
        RECT r{};
        require(GetWindowRect(menu, &r), "Locations menu closed unexpectedly");
        return POINT{r.right - px(right), r.top + y};
    };
    auto expect = [&](bool reversed, bool bothRecent = true) {
        std::vector<std::string> saved{audio.u8string(), empty.u8string()}, recent = saved;
        if (reversed) std::reverse(saved.begin(), saved.end());
        if (!bothRecent) recent.pop_back();
        waitFor([&] { return locationsIn(metadata, "saved") == saved && locationsIn(metadata, "recent") == recent; },
                "Saved order or independent history did not persist");
        require(IsWindow(menu) && controlText(childControl(window, kPath)) == audio.wstring(),
                "Managing a location navigated away or dismissed the menu");
    };
    captureWindow(menu, L"ui-smoke-locations.bmp");
    // Initially there is just one saved folder. The last recent folder
    // should stay put in history even when Shift is held on the star.
    moveScreen(at(43, recentY));
    pumpFor(80);
    captureWindow(menu, L"ui-smoke-recent-star.bmp");
    {
        DragShift shift(true);
        clickScreen(at(43, recentY));
        pumpFor(80);
    }
    expect(false);
    moveScreen(at(43, recentY + row));
    pumpFor(80);
    captureWindow(menu, L"ui-smoke-recent-saved.bmp");
    clickScreen(at(43, recentY + row)); // already starred
    pumpFor(80);
    RECT bounds{};
    GetClientRect(menu, &bounds);
    require(bounds.bottom == 2 * px(4) + 6 * row + 2 * section, "Duplicate star or unexpected menu spacing");

    auto drag = [&](int right, int from, int to, bool cancel = false) {
        moveScreen(at(right, from));
        pumpFor(60);
        if (right == 15) captureWindow(menu, L"ui-smoke-saved-trash.bmp");
        DragShift shift(true);
        pumpFor(80); // Shift must switch the icon even with the mouse still.
        if (right == 15) captureWindow(menu, L"ui-smoke-saved-grip.bmp");
        mouseButton(MOUSEEVENTF_LEFTDOWN);
        try {
            waitFor([&] {
                GUITHREADINFO state{sizeof(state)};
                return GetGUIThreadInfo(GetWindowThreadProcessId(window, nullptr), &state) && state.hwndCapture == menu;
            }, "Shift-drag did not capture the saved row");
            moveScreen(at(90, to));
            pumpFor(80);
            if (right == 15) captureWindow(menu, L"ui-smoke-reordering.bmp");
            if (cancel) inputKey(VK_ESCAPE);
        } catch (...) { mouseButton(MOUSEEVENTF_LEFTUP); throw; }
        mouseButton(MOUSEEVENTF_LEFTUP);
        pumpFor(80);
        require(IsWindow(menu), "Shift-drag opened a directory or dismissed the menu");
    };
    drag(135, savedY, savedY + row);
    expect(true);
    drag(15, savedY + row, savedY);
    expect(false);
    drag(135, savedY, savedY + row, true);
    drag(135, savedY, recentY);
    {
        DragShift shift(true);
        clickScreen(at(15, recentY + row));
        pumpFor(80);
    }
    expect(false, false);
    drag(135, savedY, savedY + row);
    expect(true, false);
    clickScreen(at(135, savedY + row));
}

void testFolderShortcuts(HWND window, HWND path) {
    DWORD pid{};
    const auto thread = GetWindowThreadProcessId(window, &pid);
    auto focused = [&] {
        GUITHREADINFO state{sizeof(state)};
        return GetGUIThreadInfo(thread, &state) ? state.hwndFocus : nullptr;
    };
    auto popup = [&] {
        PopupMenu menu{pid};
        EnumWindows(findPopupMenu, reinterpret_cast<LPARAM>(&menu));
        return menu.window;
    };
    auto picker = [&] {
        HWND dialog = nullptr;
        waitFor([&] {
            dialog = GetLastActivePopup(window);
            wchar_t name[32]{};
            GetClassNameW(dialog, name, 32);
            return IsWindowVisible(dialog) && std::wstring(name) == L"#32770" && !IsWindowEnabled(window);
        }, "Folder picker did not open", 6000);
        require(!popup(), "Locations menu stayed over the folder picker");
        PostMessageW(dialog, WM_CLOSE, 0, 0);
        waitFor([&] { return !IsWindow(dialog) && IsWindowEnabled(window); }, "Folder picker did not close");
        pumpFor(80);
    };
    RECT r{};
    GetWindowRect(path, &r);
    const POINT middle{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
    const auto original = controlText(path);
    const std::wstring sample = L"C:\\Editing\\Notes";
    SendMessageW(path, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(sample.c_str()));
    moveScreen({r.left + 12, middle.y});
    mouseButton(MOUSEEVENTF_LEFTDOWN);
    try {
        waitFor([&] { return popup() && focused() == path; }, "Mouse-down did not open the menu with edit focus");
        const auto caret = SendMessageW(path, EM_GETSEL, 0, 0);
        require(LOWORD(caret) == HIWORD(caret) && LOWORD(caret) > 0 && LOWORD(caret) < sample.size(),
                "The path click did not position the caret");
        moveScreen({r.left + 56, middle.y});
        waitFor([&] {
            const auto sel = SendMessageW(path, EM_GETSEL, 0, 0);
            return LOWORD(sel) != HIWORD(sel) && popup() && focused() == path;
        }, "Opening the menu interrupted drag selection");
    } catch (...) { mouseButton(MOUSEEVENTF_LEFTUP); throw; }
    mouseButton(MOUSEEVENTF_LEFTUP);
    controlKey('A');
    waitFor([&] { return SendMessageW(path, EM_GETSEL, 0, 0) == MAKELONG(0, sample.size()); },
            "Ctrl+A did not select the path");
    const auto copied = GetClipboardSequenceNumber();
    controlKey('C');
    require(Clipboard(copied).text() == sample, "Ctrl+C stole the path selection");
    inputKey('X');
    waitFor([&] { return controlText(path) == L"x" && popup() && focused() == path; },
            "Typing with the locations menu open did not edit the path");
    inputKey(VK_ESCAPE);
    waitFor([&] { return !popup() && focused() == path && controlText(path) == L"x"; },
            "Escape should dismiss the menu and keep the typed path");
    inputKey(VK_ESCAPE);
    waitFor([&] { return controlText(path) == original && focused() != path; }, "Escape did not restore the folder");

    clickScreen(middle);
    waitFor([&] { return popup() && focused() == path; }, "Path click did not reopen the dropdown");
    clickScreen({middle.x + 22, middle.y});
    waitFor([&] { return !popup() && focused() == path; }, "Second click should close the menu and keep edit focus");
    clickScreen({middle.x - 20, middle.y});
    waitFor([&] { return popup() && focused() == path; }, "Third click did not reopen the menu");
    controlKey('A');
    inputKey(VK_DELETE);
    waitFor([&] { return controlText(path).empty(); }, "Could not clear the path while editing");
    focusControl(window, GetDlgItem(window, 110));
    waitFor([&] { return !popup() && controlText(path) == original; }, "Empty path did not revert on blur");
    clickScreen(middle);
    waitFor([&] { return popup() && focused() == path; }, "Path menu did not reopen after blur");
    RECT bounds{};
    GetWindowRect(popup(), &bounds);
    require(bounds.top >= r.bottom || bounds.bottom <= r.top, "Locations menu covered the path");
    moveScreen({bounds.left + 18, bounds.top + MulDiv(42, GetDpiForWindow(window), 96)});
    pumpFor(50);
    inputKey(VK_DOWN);
    waitFor([&] { return popup() && focused() == popup(); }, "Down did not focus the menu");
    inputKey(VK_DOWN);
    inputKey(VK_UP);
    inputKey(VK_RETURN);
    picker();

    // Click a different part of the same field so Windows starts a new gesture.
    const POINT end{r.right - 10, middle.y};
    clickScreen(end);
    pumpFor(60);
    clickScreen(end);
    picker();
}

const std::wstring sampleNote =
    L"Editing notes 日本語\r\n"
    L"Opening shot. Keep the wide angle for a little longer, then cut to the close-up when the coffee starts to drip.\r\n"
    L"Try the second take of the kitchen scene with the original sound and bring the piano in a little later.\r\n"
    L"Check subtitles.";

void testNotepad(HWND window, HWND list, const std::filesystem::path& metadata) {
    auto editor = [&] { return childControl(window, 128); };
    HWND clear = childControl(window, 127);
    HWND wrap = childControl(window, 126);
    focusControl(window, list);
    key(list, '4');
    waitFor([&] { return IsWindowVisible(editor()); }, "4 did not open Notepad");
    require(!IsWindowVisible(list) && !IsWindowVisible(childControl(window, 110)) &&
                !IsWindowEnabled(clear) && IsWindowVisible(wrap), "Empty Notepad toolbar is incorrect");
    require(SendMessageW(editor(), EM_GETLIMITTEXT, 0, 0) == 200000, "Insufficient UTF-16 storage for notes");
    const std::wstring excess(100001, L'x');
    require(!SendMessageW(editor(), WM_SETTEXT, 0, reinterpret_cast<LPARAM>(excess.c_str())) &&
            controlText(editor()).empty(), "Oversize text was accepted");
    key(editor(), 'W');
    waitFor([&] { return controlText(editor()) == L"w"; }, "W interrupted typing in Notepad");
    SendMessageW(editor(), EM_SETSEL, 0, -1);
    SendMessageW(editor(), EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(sampleNote.c_str()));
    require(controlText(editor()) == sampleNote && IsWindowEnabled(clear) &&
                SendMessageW(editor(), EM_GETLINECOUNT, 0, 0) > 4, "Notepad did not wrap by default");
    waitFor([&] { return readText(metadata).find("S note ") != std::string::npos; }, "Note did not autosave");
    captureWindow(window, L"ui-smoke-notepad.bmp");
    SendMessageW(editor(), EM_SETSEL, 0, 7);
    const auto copied = GetClipboardSequenceNumber();
    controlKey('C');
    require(Clipboard(copied).text() == L"Editing", "Ctrl+C stole the note selection");
    HWND margin = childControl(window, 129);
    HDC dc = GetDC(margin);
    auto stripe = [&](size_t offset) {
        const auto pos = SendMessageW(editor(), EM_POSFROMCHAR, offset, 0);
        return GetPixel(dc, 1, short(HIWORD(pos)) + 4);
    };
    const auto background = stripe(0), first = stripe(sampleNote.find(L"Opening")), second = stripe(sampleNote.find(L"Try"));
    const auto tail = stripe(sampleNote.find(L"drip."));
    ReleaseDC(margin, dc);
    if (first == background || second == background || first != tail || first == second)
        std::cerr << "Wrap pixels " << background << ", " << first << ", " << tail << ", " << second << '\n';
    require(first != background && second != background && first == tail && first != second,
            "Wrap markers were missing or did not distinguish consecutive paragraphs");
    key(editor(), VK_ESCAPE);
    key(childControl(window, 125), 'W');
    pumpFor(80);
    require(controlText(wrap) == L"Word wrap" && SendMessageW(editor(), EM_GETLINECOUNT, 0, 0) > 4,
            "The old Word wrap shortcut or label survived");
    SendMessageW(wrap, BM_CLICK, 0, 0);
    require(SendMessageW(editor(), EM_GETLINECOUNT, 0, 0) == 4, "Checkbox did not turn wrapping off");
    waitFor([&] { return IsWindowVisible(childControl(window, 0x6A22)); }, "No slim horizontal note scrollbar");
    captureWindow(window, L"ui-smoke-unwrapped-note.bmp");
    SendMessageW(wrap, BM_CLICK, 0, 0);
    require(controlText(editor()) == sampleNote && SendMessageW(editor(), EM_GETLINECOUNT, 0, 0) > 4,
            "Changing wrap lost the text or hard line breaks");
    auto lineHeight = [&] { return short(HIWORD(SendMessageW(editor(), EM_POSFROMCHAR, sampleNote.find(L"Opening"), 0))); };
    const int original = lineHeight();
    SendMessageW(childControl(window, 131), BM_CLICK, 0, 0);
    require(lineHeight() >= original + 4 && controlText(editor()) == sampleNote, "Plus made too small a change");
    SendMessageW(childControl(window, 130), BM_CLICK, 0, 0);
    require(lineHeight() == original, "Minus did not return to the original font size");
    SendMessageW(clear, BM_CLICK, 0, 0);
    require(controlText(editor()).empty() && IsWindowEnabled(clear) && controlText(clear) == L"Undo",
            "Clear did not offer Undo");
    SendMessageW(childControl(window, 108), BM_CLICK, 0, 0);
    SendMessageW(childControl(window, 125), BM_CLICK, 0, 0);
    SendMessageW(clear, BM_CLICK, 0, 0);
    require(controlText(editor()) == sampleNote && controlText(clear) == L"Clear", "Undo did not restore the note");
    SendMessageW(childControl(window, 108), BM_CLICK, 0, 0);
    require(IsWindowVisible(list) && !IsWindowVisible(editor()), "Notepad covered the audio browser");
}

void pasteNote(HWND window, HWND editor, const std::wstring& value, bool reject = false) {
    const auto bytes = (value.size() + 1) * sizeof(wchar_t);
    auto block = GlobalAlloc(GMEM_MOVEABLE, bytes);
    auto data = GlobalLock(block);
    require(data != nullptr, "Could not allocate note clipboard");
    std::memcpy(data, value.c_str(), bytes);
    GlobalUnlock(block);
    waitFor([&] { return OpenClipboard(window); }, "Cannot open clipboard to paste note");
    const bool ready = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, block);
    CloseClipboard();
    require(ready, "Cannot set clipboard for note test");
    // Avoid reattaching input queues mid-shortcut. Let the previous key-up
    // events finish before sending the next paste.
    const auto thread = GetWindowThreadProcessId(window, nullptr);
    GUITHREADINFO state{sizeof(state)};
    if (!GetGUIThreadInfo(thread, &state) || state.hwndFocus != editor || GetForegroundWindow() != window)
        focusControl(window, editor);
    pumpFor(100);
    controlKey('V');
    if (reject) {
        HWND dialog = nullptr;
        waitFor([&] {
            dialog = GetLastActivePopup(window);
            wchar_t name[32]{};
            GetClassNameW(dialog, name, 32);
            return !IsWindowEnabled(window) && IsWindowVisible(dialog) && std::wstring(name) == L"#32770";
        }, "Oversize paste did not warn");
        // A one-button Windows message box need not expose an IDOK control.
        PostMessageW(dialog, WM_CLOSE, 0, 0);
        waitFor([&] { return !IsWindow(dialog) && IsWindowEnabled(window); }, "Note warning did not close");
    }
}

int testViews(const std::filesystem::path& executable) {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / (L"Abser views " + std::to_wstring(GetCurrentProcessId()) +
                                                  L"-" + std::to_wstring(GetTickCount64()));
    const auto media = root / L"Media テスト", nested = media / L"A" / L"Nested", other = media / L"B";
    fs::create_directories(nested);
    fs::create_directories(other);
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { std::error_code ec; fs::remove_all(dir, ec); }
    } cleanup{root};
    const auto metadata = root / L"settings.txt";
    std::ofstream(metadata) << "ABSER 1\nS showFolders 1\nS width 280\nS height 520\nS col1 480\nS grid 1\n"
                            << "S perRow 2\nS animatedThumbnails 0\nS folder " << std::quoted(media.u8string()) << '\n';
    for (int i = 0; i < 48; ++i) {
        const auto name = std::to_wstring(100 + i);
        makeWave(nested / (name + L".wav"));
        if (i < 26) makeVideo(nested / (name + L".mp4"));
        // Uncompressed one-pixel BMP. The Image tab opens a different branch.
        std::ofstream image(other / (name + L".bmp"), std::ios::binary);
        image.write("BM", 2);
        for (auto v : {58, 0, 54, 40, 1, 1, 0x180001, 0, 4, 0, 0, 0, 0, 0x553322}) put32(image, v);
    }
    std::wstring fullNote;
    for (int i = 0; i < 1000; ++i) fullNote += std::wstring(98, L'a') + L"😀\r\n";
    int top = 0, left = 0, videoY = 0, imageY = 0, noteTop = 0;
    for (int pass = 0; pass < 2; ++pass) {
        Process process;
        STARTUPINFOW startup{sizeof(startup)};
        auto command = L"\"" + executable.wstring() + L"\" --smoke-test-data \"" + metadata.wstring() + L"\"";
        require(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                               &startup, &process.info), "View test launch failed");
        waitFor([&] {
            EnumWindows(findWindow, reinterpret_cast<LPARAM>(&process));
            return process.window && IsWindowVisible(process.window);
        }, "View test window missing");
        auto control = [&](int id) { return childControl(process.window, id); };
        auto button = [&](int id) { SendMessageW(control(id), BM_CLICK, 0, 0); };
        auto query = [&](int id, int index = 0) { return int(SendMessageW(process.window, WM_APP + 5, id, index)); };
        const HWND list = control(kList), grid = control(112);
        const int dpi = GetDpiForWindow(process.window);
        auto count = [&] { return int(SendMessageW(list, LVM_GETITEMCOUNT, 0, 0)); };
        auto expect = [&](int n) {
            waitFor([&] { return !query(14) && count() == n; }, "Incorrect expanded folder tree");
        };
        auto heading = [&](int row) {
            const bool tiles = IsWindowVisible(grid);
            POINT pt{MulDiv(42, dpi, 96), 0};
            if (tiles) pt.y = query(32, row) + MulDiv(16, dpi, 96);
            else {
                const auto r = remoteRect(process, list, LVM_GETITEMRECT, row);
                pt.y = (r.top + r.bottom) / 2;
            }
            ClientToScreen(tiles ? grid : list, &pt);
            clickScreen(pt);
            pumpFor(90);
        };
        auto topRow = [&] { return int(SendMessageW(list, LVM_GETTOPINDEX, 0, 0)); };
        auto wheel = [&](int clicks) {
            SendMessageW(grid, WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(-clicks * WHEEL_DELTA)), 0);
            pumpFor(300);
        };
        if (!pass) {
            expect(2);
            focusControl(process.window, list);
            heading(0); expect(3);
            heading(1); expect(51);
            SendMessageW(list, LVM_SCROLL, 56, MulDiv(320, dpi, 96));
            pumpFor(100);
            top = topRow();
            left = GetScrollPos(list, SB_HORZ);
            require(top > 3 && left > 0, "Audio view did not scroll");
            button(109); expect(2);
            heading(0); expect(3);
            heading(1); expect(29);
            wheel(2);
            videoY = query(32, 2);
            require(videoY < 0, "Video grid did not scroll");
            button(120); expect(2);
            heading(1); expect(50);
            wheel(4);
            imageY = query(32, 2);
            require(imageY < 0, "Image grid did not scroll");
            button(125);
            std::wstring sample;
            for (int i = 0; i < 462; ++i) sample += std::wstring(20, L'x') + L"\r\n";
            sample += std::wstring(18, L'y');
            pasteNote(process.window, control(128), sample);
            waitFor([&] { return controlText(control(128)) == sample; }, "9,720-character paste was rejected");
            SendMessageW(control(128), EM_SETSEL, 0, -1);
            pasteNote(process.window, control(128), fullNote);
            waitFor([&] { return controlText(control(128)) == fullNote; }, "100,000-character paste was truncated");
            const auto replace = fullNote.size() - 5;
            SendMessageW(control(128), EM_SETSEL, replace, replace + 1);
            pasteNote(process.window, control(128), L"xx", true);
            require(controlText(control(128)) == fullNote, "Oversize paste changed the note");
            SendMessageW(control(128), EM_SETSEL, replace, replace + 1);
            pasteNote(process.window, control(128), L"文");
            fullNote[replace] = L'文';
            waitFor([&] { return controlText(control(128)) == fullNote; }, "Selection did not free space at limit");
            button(127);
            require(controlText(control(128)).empty(), "Could not clear a full note");
            button(127);
            require(controlText(control(128)) == fullNote, "Undo lost a full note");
            button(126);
            require(controlText(control(128)) == fullNote, "Disabling wrap truncated a full note");
            button(126);
            require(controlText(control(128)) == fullNote, "Enabling wrap truncated a full note");
            button(131);
            auto rail = control(0x6A21);
            waitFor([&] { return IsWindowVisible(rail); }, "No slim vertical note scrollbar");
            RECT r{};
            GetClientRect(rail, &r);
            require(r.right > 0 && r.right <= MulDiv(9, dpi, 96), "Note rail too wide");
            auto editor = control(128);
            auto first = [&] { return int(SendMessageW(editor, EM_GETFIRSTVISIBLELINE, 0, 0)); };
            SendMessageW(editor, EM_SETSEL, 0, 0);
            SendMessageW(editor, EM_LINESCROLL, 0, -first());
            pumpFor(60);
            SendMessageW(rail, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(2, 4));
            SendMessageW(rail, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(2, r.bottom / 3));
            SendMessageW(rail, WM_LBUTTONUP, 0, MAKELPARAM(2, r.bottom / 3));
            noteTop = first();
            require(noteTop > 5 && noteTop < SendMessageW(editor, EM_GETLINECOUNT, 0, 0) / 2, "Thumb drag did not scroll the note");
            captureWindow(process.window, L"ui-smoke-note-narrow.bmp");
        } else {
            expect(50);
            require(IsWindowVisible(control(128)) && readText(metadata).find("S noteSize 17\n") != std::string::npos,
                    "Active notepad or text size lost on restart");
            require(controlText(control(128)) == fullNote, "Full note lost on restart");
            require(SendMessageW(control(128), EM_GETFIRSTVISIBLELINE, 0, 0) == noteTop,
                    "Notepad scroll position did not survive restart");
            button(120); expect(50);
            require(query(32, 2) == imageY, "Image scroll position did not survive restart");
            button(109); expect(29);
            require(query(32, 2) == videoY, "Video scroll position did not survive restart");
            button(108); expect(52);
            require(topRow() == top + 1 && GetScrollPos(list, SB_HORZ) == left,
                    "Audio view did not follow its top filename and horizontal position");
            require(audioState(process) != 3, "Restoring views triggered playback");
        }
        PostMessageW(process.window, WM_CLOSE, 0, 0);
        require(WaitForSingleObject(process.info.hProcess, 5000) == WAIT_OBJECT_0, "View test did not exit");
        if (!pass) makeWave(nested / L"001-new.wav");
    }
    return 0;
}

int run(const std::filesystem::path& executable) {
    wchar_t tempPath[32768]{};
    require(GetTempPathW(32768, tempPath) > 0, "Could not locate temporary directory");
    const auto root = std::filesystem::path(tempPath) /
        (L"Abser UI smoke " + std::to_wstring(GetCurrentProcessId()) + L" " + std::to_wstring(GetTickCount64()));
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code error; std::filesystem::remove_all(path, error); } } cleanup{root};
    const auto audio = root / L"Audio files \u65e5\u672c\u8a9e";
    const auto empty = root / L"Empty folder";
    const auto metadata = root / L"App data" / L"metadata.txt";
    std::filesystem::create_directories(audio); std::filesystem::create_directories(empty);
    for (int i = 0; i < kFixtureCount; ++i) makeWave(audio / (L"take" + std::to_wstring(i + 1) + L".wav"));

    Process process;
    std::wstring command = L"\"" + executable.wstring() + L"\" --smoke-test-data \"" + metadata.wstring() + L"\" \"" + audio.wstring() + L"\"";
    STARTUPINFOW startup{sizeof(startup)};
    require(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process.info) != FALSE,
            "Could not launch Abser executable");
    // A top-level HWND exists before WM_CREATE finishes. Wait for the visible,
    // fully created window and its children rather than assuming enumeration
    // means that initialization has completed.
    WaitForInputIdle(process.info.hProcess, 5000);
    waitFor([&] { require(process.alive(), "Abser exited during startup"); EnumWindows(findWindow, reinterpret_cast<LPARAM>(&process)); return process.window != nullptr; },
            "Abser did not create its visible main window");
    HWND path = nullptr, list = nullptr;
    waitFor([&] {
        require(process.alive(), "Abser exited creating native controls");
        path = childControl(process.window, kPath); list = childControl(process.window, kList);
        if (!path || !list || !GetDlgItem(process.window, kFilter + 10)) return false;
        const HWND header = reinterpret_cast<HWND>(SendMessageW(list, LVM_GETHEADER, 0, 0));
        return header && SendMessageW(header, HDM_GETITEMCOUNT, 0, 0) == 4;
    }, "Required native controls were not created");
    waitFor([&] { require(process.alive(), "Abser exited loading initial folder"); return SendMessageW(list, LVM_GETITEMCOUNT, 0, 0) == kFixtureCount; },
            "Initial folder was not loaded");
    HWND header = reinterpret_cast<HWND>(SendMessageW(list, LVM_GETHEADER, 0, 0));
    require(header && SendMessageW(header, HDM_GETITEMCOUNT, 0, 0) == 4, "File list must have four columns");
    RECT windowRect{}; GetWindowRect(process.window, &windowRect);
    const UINT dpi = GetDpiForWindow(process.window);
    require(windowRect.right - windowRect.left <= MulDiv(600, dpi, 96), "Default window is unexpectedly wide");
    captureWindow(process.window, L"ui-smoke-default.bmp");
    RECT pathRect{}, playRect{}, volumeRect{};
    GetWindowRect(path, &pathRect);
    RECT modes{}, gear{}, searchRect{}, calendarRect{};
    GetWindowRect(childControl(process.window, 125), &modes);
    GetWindowRect(childControl(process.window, 111), &gear);
    require(!childControl(process.window, 107), "The old Open button is still present");
    GetWindowRect(childControl(process.window, 110), &searchRect);
    GetWindowRect(childControl(process.window, 102), &calendarRect);
    require(modes.right <= pathRect.left && pathRect.right <= gear.left &&
                gear.left - pathRect.right <= MulDiv(14, dpi, 96) &&
                searchRect.top >= pathRect.bottom && searchRect.right <= calendarRect.left,
            "Unexpected toolbar order");
    require(pathRect.bottom - pathRect.top <= MulDiv(24, dpi, 96), "Address field is not compact");
    require((GetWindowLongPtrW(path, GWL_EXSTYLE) & WS_EX_CLIENTEDGE) == 0 &&
                (GetWindowLongPtrW(path, GWL_STYLE) & WS_BORDER) == 0,
            "Address field still has a native border");
    HWND play = childControl(process.window, kPlay), volume = childControl(process.window, kVolume);
    require(play && volume, "Transport or volume control is missing");
    GetWindowRect(play, &playRect); GetWindowRect(volume, &volumeRect);
    require(volumeRect.top - playRect.bottom >= MulDiv(10, dpi, 96), "Transport and volume need a visible margin");
    // Start far from the desired point so a native five-step page change cannot pass.
    SendMessageW(volume, TBM_SETPOS, TRUE, 5);
    const RECT channel = remoteRect(process, volume, TBM_GETCHANNELRECT, 0);
    require(channel.right > channel.left, "Volume channel rectangle is invalid");
    POINT volumeClick{channel.left + (channel.right - channel.left) * 3 / 4, (channel.top + channel.bottom) / 2};
    ClientToScreen(volume, &volumeClick); clickScreen(volumeClick);
    waitFor([&] { const auto value = SendMessageW(volume, TBM_GETPOS, 0, 0); return value >= 71 && value <= 79; },
            "Volume track click did not jump to the clicked position");

    // Native Down travels through the application's outer keyboard loop.
    focusControl(process.window, list); key(list, VK_DOWN);
    waitFor([&] { return SendMessageW(list, LVM_GETNEXTITEM, static_cast<WPARAM>(-1), LVNI_SELECTED) == 0; }, "Down did not select the first file");
    waitFor([&] { return renderedWaveform(process.window); }, "Audio waveform was not rendered in the footer", 4000);
    pumpFor(100); captureWindow(process.window, L"ui-smoke-waveform.bmp");
    key(list, VK_SPACE);
    waitAudioState(process, 4, "Could not pause before scrubbing");
    RECT waveArea{};
    GetClientRect(process.window, &waveArea);
    int waveY = waveArea.bottom - MulDiv(121, dpi, 96);
    auto seekPoint = [&](int percent) {
        const int edge = MulDiv(10, dpi, 96);
        return MAKELPARAM(edge + (waveArea.right - 2 * edge - 1) * percent / 100, waveY);
    };
    auto audioMillis = [&] { return SendMessageW(process.window, WM_APP + 5, 18, 0); };
    SendMessageW(process.window, WM_LBUTTONDOWN, MK_LBUTTON, seekPoint(75));
    require(std::abs(audioMillis() - 1500) < 15, "Waveform press did not seek immediately");
    for (int p = 74; p >= 42; --p) SendMessageW(process.window, WM_MOUSEMOVE, MK_LBUTTON, seekPoint(p));
    SendMessageW(process.window, WM_LBUTTONUP, 0, seekPoint(20));
    pumpFor(80);
    require(audioState(process) == 4 && std::abs(audioMillis() - 400) < 15, "Paused scrub lost its final position");
    key(list, VK_SPACE);
    waitFor([&] { return audioMillis() > 435; }, "Could not resume scrubbed audio");
    key(list, VK_END);
    waitFor([&] { return SendMessageW(list, LVM_GETNEXTITEM, static_cast<WPARAM>(-1), LVNI_SELECTED) == kFixtureCount - 1; }, "End did not select the final file");
    key(list, VK_SPACE); key(list, VK_SPACE);

    // Previously selected final index must not be used against the new empty model.
    openByEnter(process, path, list, empty, 0);
    openByEnter(process, path, list, audio, kFixtureCount);
    require(SendMessageW(list, LVM_GETNEXTITEM, -1, LVNI_SELECTED) < 0,
            "An old selection leaked through a different folder");

    // With no tags yet, both ends of the all-colours toggle show the entire folder.
    HWND allColors = GetDlgItem(process.window, kFilter);
    auto check = [&](int index) { return SendMessageW(GetDlgItem(process.window, kFilter + index), BM_GETCHECK, 0, 0); };
    require(allColors && controlText(allColors) == L"Toggle all categories" && check(0) == BST_CHECKED,
            "The first checkbox is not the all-categories control");
    SendMessageW(allColors, BM_CLICK, 0, 0);
    for (int i = 0; i <= 10; ++i) require(check(i) == BST_UNCHECKED, "Clear all left a colour selected");
    require(SendMessageW(list, LVM_GETITEMCOUNT, 0, 0) == kFixtureCount, "Clear all hid uncategorized files");
    SendMessageW(allColors, BM_CLICK, 0, 0);
    for (int i = 0; i <= 10; ++i) require(check(i) == BST_CHECKED, "Select all missed a colour");
    require(SendMessageW(list, LVM_GETITEMCOUNT, 0, 0) == kFixtureCount, "Select all hid uncategorized files");

    auto button = [&](int id) {
        HWND handle = childControl(process.window, id);
        require(handle != nullptr, "Expected a toolbar button");
        SendMessageW(handle, BM_CLICK, 0, 0);
    };
    auto getPopup = [&] {
        PopupMenu menu{process.info.dwProcessId};
        waitFor(
            [&] {
                EnumWindows(findPopupMenu, reinterpret_cast<LPARAM>(&menu));
                return menu.window != nullptr;
            },
            "Dark popup not found",
            2500);
        require(!(GetWindowLongPtrW(menu.window, GWL_STYLE) & (WS_BORDER | WS_DLGFRAME)),
                "Popup has a native white border");
        pumpFor(60);
        return menu.window;
    };
    auto dismiss = [&](HWND menu) {
        key(menu, VK_ESCAPE);
        waitFor([&] { return !IsWindow(menu); }, "Popup did not dismiss");
    };
    auto contextClick = [&](HWND menu, int row, int dividers = 0) {
        RECT r{};
        GetWindowRect(menu, &r);
        const int h = MulDiv(23, dpi, 96);
        const int y = MulDiv(4, dpi, 96) + row * h + dividers * 2 * MulDiv(8, dpi, 96) + h / 2;
        require(y < r.bottom - r.top, "Context menu target was out of bounds");
        clickScreen({(r.left + r.right) / 2, r.top + y});
        pumpFor(70);
    };
    auto menuClick = [&](HWND menu, int row, int pct = 50) {
        RECT r{};
        GetWindowRect(menu, &r);
        const int rowHeight = MulDiv(28, dpi, 96);
        int y = row * rowHeight + rowHeight / 2;
        for (int section : {6, 12, 16, 22})
            if (row > section) y += 2 * MulDiv(8, dpi, 96) + MulDiv(20, dpi, 96) - rowHeight;
        int wheels = 0;
        while (y >= r.bottom - r.top) {
            SendMessageW(menu, WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(-WHEEL_DELTA)), 0);
            y -= 3 * rowHeight;
            ++wheels;
        }
        clickScreen({r.left + (r.right - r.left) * pct / 100, r.top + y});
        pumpFor(70);
        while (wheels-- && IsWindow(menu))
            SendMessageW(menu, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    };
    auto count = [&] { return static_cast<int>(SendMessageW(list, LVM_GETITEMCOUNT, 0, 0)); };
    auto query = [&](int id, int index = 0) { return SendMessageW(process.window, WM_APP + 5, id, index); };
    auto testRefresh = [&](int active, const std::filesystem::path& source) {
        for (int id : {108, 109, 120}) {
            wchar_t caption[80]{};
            SendMessageW(childControl(process.window, id), WM_GETTEXT, 80, reinterpret_cast<LPARAM>(caption));
            require((std::wstring(caption).find(L"Refresh") == 0) == (active == id),
                    "Only the selected mode should offer refresh");
        }
        int before = count();
        auto added = source.parent_path() / (L"Refresh test" + source.extension().wstring());
        std::filesystem::copy_file(source, added);
        button(active);
        waitFor([&] { return count() == before + 1 && !query(14); }, "Active mode did not refresh the listing");
        std::filesystem::remove(added);
        button(active);
        waitFor([&] { return count() == before && !query(14); }, "Refresh retained a deleted file");
    };
    require(query(11, 0), "All-colors tooltip missing");
    SendMessageW(allColors, WM_RBUTTONUP, 0, MAKELPARAM(8, 9));
    PopupMenu unexpected{process.info.dwProcessId};
    EnumWindows(findPopupMenu, reinterpret_cast<LPARAM>(&unexpected));
    require(!unexpected.window, "The all-colors checkbox still offers category renaming");
    testNotepad(process.window, list, metadata);
    testRefresh(108, audio / L"take1.wav");
    focusControl(process.window, list);
    for (auto test : {std::pair<int, int>{'D', 4}, {'D', -4}, {'N', 2}, {'N', -2}, {'N', 2}}) {
        key(list, test.first);
        waitFor([&] { return query(20) == test.second; }, "Sort shortcut did not match heading behaviour");
    }
    focusControl(process.window, list);
    key(list, 'P');
    waitFor([&] { return !query(28); }, "P did not disable auto-pause");
    key(list, 'P');
    waitFor([&] { return query(28); }, "P did not restore auto-pause");
    key(list, 'C');
    waitFor([&] { return !IsWindowVisible(allColors) && SendMessageW(header, HDM_GETITEMCOUNT, 0, 0) == 3; },
            "C did not hide both the category row and column");
    key(list, 'C');
    waitFor([&] { return IsWindowVisible(allColors) && SendMessageW(header, HDM_GETITEMCOUNT, 0, 0) == 4; },
            "C did not restore categories");
    HWND filter = childControl(process.window, 110);
    HWND clearSearch = childControl(process.window, 122);
    HWND dateChip = childControl(process.window, 124);
    require(dateChip && !IsWindowVisible(dateChip), "Date chip appeared without a filter");
    require(filter && clearSearch && !IsWindowVisible(clearSearch), "Empty search box should hide its clear button");
    focusControl(process.window, filter);
    key(filter, 'C');
    waitFor([&] { return SendMessageW(filter, WM_GETTEXTLENGTH, 0, 0) == 1 && IsWindowVisible(allColors); },
            "Category shortcut intercepted text in the search box");
    SendMessageW(filter, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"x"));
    require(count() == kFixtureCount && IsWindowVisible(clearSearch), "One character should show X without filtering");
    SendMessageW(filter, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"KE63"));
    require(count() == 1, "Immediate case-insensitive search failed");
    RECT clearRect{};
    GetWindowRect(clearSearch, &clearRect);
    GetWindowRect(filter, &searchRect);
    require(clearRect.left >= searchRect.right && clearRect.right <= calendarRect.left, "Clear overlaps search or dates");
    captureWindow(process.window, L"ui-smoke-search.bmp");
    clickScreen({(clearRect.left + clearRect.right) / 2, (clearRect.top + clearRect.bottom) / 2});
    waitFor([&] { return count() == kFixtureCount && !IsWindowVisible(clearSearch) &&
                          !SendMessageW(filter, WM_GETTEXTLENGTH, 0, 0); }, "Clicking X did not clear the search");
    HWND red = childControl(process.window, kFilter + 1);
    auto redCaption = [&] {
        wchar_t name[256]{};
        SendMessageW(red, WM_GETTEXT, 256, reinterpret_cast<LPARAM>(name));
        return std::wstring(name);
    };
    auto rename = [&](const wchar_t* label, bool cancel = false) {
        SendMessageW(red, WM_RBUTTONUP, 0, MAKELPARAM(8, 9));
        HWND popup = getPopup(), input = GetDlgItem(popup, 301);
        require(input && IsWindowVisible(input), "Missing category label editor");
        SendMessageW(input, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(label));
        if (!cancel)
            captureWindow(popup, L"ui-smoke-rename.bmp");
        key(input, cancel ? VK_ESCAPE : VK_RETURN);
        waitFor([&] { return !IsWindow(popup); }, "Rename editor did not close");
    };
    rename(L"Favourites");
    require(redCaption() == L"Show Favourites category", "Right-click rename did not change the label");
    require(query(11, 1), "Hover text did not use the new category name");
    rename(L"Cancelled", true);
    require(redCaption() == L"Show Favourites category", "Escape committed an unwanted rename");
    openByEnter(process, path, list, empty, 0);
    require(redCaption() == L"Show Red category", "Custom label leaked into a different folder");
    rename(L"Temporary");
    rename(L"");
    require(redCaption() == L"Show Red category" && query(11, 1), "Clearing a name did not restore the default label");
    openByEnter(process, path, list, audio, kFixtureCount);
    require(redCaption() == L"Show Favourites category", "Custom label was not restored for this folder");
    button(106);
    require(query(12), "Mute failed");
    button(106);
    require(!query(12), "Unmute failed");
    focusControl(process.window, list);
    key(list, 'M');
    waitFor([&] { return query(12); }, "M did not mute");
    key(list, 'M');
    waitFor([&] { return !query(12); }, "M did not restore audio");
    require(!query(40), "Loop media should default to off");
    key(list, 'L');
    waitFor([&] { return query(40); }, "L did not enable looping");
    key(list, 'L');
    waitFor([&] { return !query(40); }, "L did not disable looping");
    INPUT saveKeys[4]{};
    for (int i = 0; i < 4; ++i) {
        saveKeys[i].type = INPUT_KEYBOARD;
        saveKeys[i].ki.wVk = (i == 0 || i == 3) ? VK_CONTROL : 'D';
        saveKeys[i].ki.dwFlags = i >= 2 ? KEYEVENTF_KEYUP : 0;
    }
    require(SendInput(4, saveKeys, sizeof(INPUT)) == 4, "Could not press Ctrl+D");
    waitFor([&] { return query(29); }, "Ctrl+D did not save current location");
    require(SendInput(4, saveKeys, sizeof(INPUT)) == 4, "Could not repeat Ctrl+D");
    pumpFor(100);
    require(query(29), "Ctrl+D removed a saved location");
    clickScreen({(pathRect.left + pathRect.right) / 2, (pathRect.top + pathRect.bottom) / 2});
    HWND locations = getPopup();
    RECT locationRect{}, client{};
    GetClientRect(locations, &locationRect);
    GetClientRect(process.window, &client);
    require(locationRect.right == client.right, "Locations popup should span the app");
    const auto oldScan = query(45);
    testLocations(process.window, locations, dpi, metadata, audio, empty);
    waitFor([&] { return !IsWindow(locations) && query(45) > oldScan && !query(14) &&
                         controlText(path) == audio.wstring() && count() == kFixtureCount; },
            "Clicking a saved folder must open the original path");
    const auto cacheDir = metadata.parent_path() / L"Thumbnails";
    std::filesystem::create_directories(cacheDir);
    const auto marker = cacheDir / L"0123456789abcdef0123456789abcdef.duration";
    std::ofstream(marker, std::ios::binary) << "12345678";
    const auto otherFrames = cacheDir / (std::wstring(32, L'f') + L"-" + std::wstring(32, L'a') + L".frames");
    std::ofstream(otherFrames, std::ios::binary) << "another folder's animation";
    const auto beforeClear = query(45);
    SendMessageW(childControl(process.window, 108), WM_RBUTTONUP, 0, MAKELPARAM(8, 9));
    HWND refreshMenu = getPopup();
    captureWindow(refreshMenu, L"ui-smoke-clear-folder.bmp");
    contextClick(refreshMenu, 0);
    waitFor([&] { return query(45) > beforeClear && !query(14) && count() == kFixtureCount; },
            "Folder cache refresh failed");
    require(std::filesystem::exists(marker) && std::filesystem::exists(otherFrames),
            "Folder clear deleted an unrelated preview or animation");
    for (WORD modifier : {VK_CONTROL, VK_SHIFT}) {
        focusControl(process.window, list);
        const auto generation = query(45);
        INPUT chord[4]{};
        for (int i = 0; i < 4; ++i) {
            chord[i].type = INPUT_KEYBOARD;
            chord[i].ki.wVk = (i == 0 || i == 3) ? modifier : VK_F5;
            if (i >= 2) chord[i].ki.dwFlags = KEYEVENTF_KEYUP;
        }
        require(SendInput(4, chord, sizeof(INPUT)) == 4, "Could not send cache shortcut");
        waitFor([&] { return query(45) > generation && !query(14) && count() == kFixtureCount; },
                "Modified F5 did not refresh the folder");
        require(query(46) == generation && std::filesystem::exists(marker),
                "Modified F5 skipped cache clearing or cleared another folder");
    }
    button(111);
    HWND settings = getPopup();
    captureWindow(settings, L"ui-smoke-settings.bmp");
    RECT settingsRect{};
    GetClientRect(settings, &settingsRect);
    require(settingsRect.right <= MulDiv(320, dpi, 96) && !query(44), "Settings width or default language");
    const auto oldSort = query(20);
    const int oldCount = count();
    auto settingsCaption = [&] {
        wchar_t text[64]{};
        SendMessageW(childControl(process.window, 111), WM_GETTEXT, 64, reinterpret_cast<LPARAM>(text));
        return std::wstring(text);
    };
    menuClick(settings, 1, 86);
    require(IsWindow(settings) && query(44) && settingsCaption() == L"設定" &&
            redCaption().find(L"Favourites") != std::wstring::npos, "Live Japanese switch or custom category failed");
    captureWindow(settings, L"ui-smoke-settings-ja.bmp");
    SendMessageW(settings, WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(-WHEEL_DELTA * 5)), 0);
    pumpFor(80);
    captureWindow(settings, L"ui-smoke-cloud-ja.bmp");
    SendMessageW(settings, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA * 5), 0);
    dismiss(settings);
    captureWindow(process.window, L"ui-smoke-browser-ja.bmp");
    button(102);
    HWND jaCalendar{};
    waitFor([&] {
        jaCalendar = FindWindowW(L"Abser.Calendar", nullptr);
        return jaCalendar && IsWindowVisible(jaCalendar);
    }, "Japanese calendar popup missing");
    pumpFor(80);
    captureWindow(jaCalendar, L"ui-smoke-calendar-ja.bmp");
    dismiss(jaCalendar);
    button(111);
    settings = getPopup();
    menuClick(settings, 1, 45);
    require(!query(44) && settingsCaption() == L"Settings" && redCaption() == L"Show Favourites category" &&
            query(20) == oldSort && count() == oldCount, "English switch changed the browser state");
    SendMessageW(settings, WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(-WHEEL_DELTA * 5)), 0);
    pumpFor(80);
    captureWindow(settings, L"ui-smoke-cloud-en.bmp");
    // Up from no selection focuses the last actionable row, Clear.
    SendMessageW(settings, WM_MOUSELEAVE, 0, 0);
    SendMessageW(settings, WM_KEYDOWN, VK_UP, 0);
    SendMessageW(settings, WM_KEYDOWN, VK_RETURN, 0);
    waitFor([&] { return !std::filesystem::exists(marker) && !std::filesystem::exists(otherFrames); },
            "Global cache clear left a preview or animation on disk");
    pumpFor(80);
    SendMessageW(settings, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA * 5), 0);
    require(!query(22) && !query(27) && query(26) == 0 && query(31), "Cloud or preview defaults changed");
    require(query(47) == 3, "Date and resolution should default to visible");
    menuClick(settings, 14, 78);
    require(query(47) == 1 && query(31), "Resolution affected the animation setting");
    menuClick(settings, 14, 78);
    require(query(47) == 3, "Could not restore resolution");
    require(query(37) && !query(36) && !query(38) && !query(39), "Playback defaults changed");
    menuClick(settings, 21);
    require(query(40), "Loop setting did not enable");
    menuClick(settings, 21);
    require(!query(40), "Loop setting did not disable");
    menuClick(settings, 15, 15);
    require(!query(37), "Could not disable the inactivity timeout");
    menuClick(settings, 15, 15);
    require(query(37), "Could not restore the inactivity timeout");
    menuClick(settings, 14);
    require(!query(31), "Animated thumbnails setting did not disable");
    menuClick(settings, 24);
    require(query(27), "Folder auto-sync did not enable");
    menuClick(settings, 24);
    require(!query(27), "Folder auto-sync did not disable");
    menuClick(settings, 25);
    require(query(22), "Temporary thumbnail retrieval did not enable");
    menuClick(settings, 25);
    require(!query(22), "Temporary thumbnail retrieval did not disable");
    menuClick(settings, 5);
    require(!IsWindowVisible(allColors) && SendMessageW(header, HDM_GETITEMCOUNT, 0, 0) == 3,
            "Settings failed to hide categories");
    menuClick(settings, 5);
    require(IsWindowVisible(allColors) && SendMessageW(header, HDM_GETITEMCOUNT, 0, 0) == 4,
            "Settings failed to restore categories");
    dismiss(settings);
    focusControl(process.window, list);
    key(list, VK_DOWN);
    waitAudioState(process, 3, "Down did not audition after filter changes");
    SendMessageW(process.window, WM_ACTIVATEAPP, FALSE, 0);
    waitAudioState(process, 4, "Switching apps did not pause the audio");
    RECT firstRect = remoteRect(process, list, LVM_GETITEMRECT, 0, {LVIR_BOUNDS, 0, 0, 0});
    POINT firstCat{MulDiv(16, dpi, 96), (firstRect.top + firstRect.bottom) / 2};
    ClientToScreen(list, &firstCat);
    clickScreen(firstCat);
    HWND popup = getPopup();
    captureWindow(popup, L"ui-smoke-menu.bmp");
    contextClick(popup, 0);
    waitFor([&] { return !IsWindow(popup); }, "Category click did not dismiss menu");
    button(kFilter + 1);
    try {
        waitFor([&] { return SendMessageW(list, LVM_GETITEMCOUNT, 0, 0) == 1; },
                "Red assignment was not applied by the native menu");
    } catch (...) {
        captureWindow(process.window, L"ui-smoke-category-failed.bmp");
        std::cerr << "After Red click, visible file count=" << SendMessageW(list, LVM_GETITEMCOUNT, 0, 0)
                  << "; saved metadata=" << readText(metadata) << '\n';
        throw;
    }
    RedrawWindow(process.window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    captureWindow(process.window, L"ui-smoke-category.bmp");
    button(kFilter + 1);
    waitFor([&] { return SendMessageW(list, LVM_GETITEMCOUNT, 0, 0) == kFixtureCount; },
            "Assigned and unassigned files did not restore together");

    // After choosing red once, a plain click on another swatch must reuse
    // red without changing the file being auditioned.
    const int prior = static_cast<int>(SendMessageW(list, LVM_GETNEXTITEM, -1, LVNI_SELECTED));
    RECT otherRow = remoteRect(process, list, LVM_GETITEMRECT, prior == 1 ? 2 : 1, {LVIR_BOUNDS, 0, 0, 0});
    POINT cat{MulDiv(16, dpi, 96), (otherRow.top + otherRow.bottom) / 2};
    ClientToScreen(list, &cat);
    clickScreen(cat);
    pumpFor(80);
    require(SendMessageW(list, LVM_GETNEXTITEM, -1, LVNI_SELECTED) == prior, "Tagging started a different file");
    button(kFilter + 1);
    require(count() == 2 && check(0) == BST_INDETERMINATE, "Left-click did not reuse the most recent category");
    button(kFilter + 1);
    clickScreen(cat);
    waitFor([&] { return query(21, 1) == 0; }, "Tagged swatch did not clear to unassigned");
    clickScreen(cat);
    waitFor([&] { return query(21, 1) == 1; }, "Clearing a swatch forgot the last colour");
    SendMessageW(list, WM_RBUTTONUP, 0, MAKELPARAM(MulDiv(65, dpi, 96), (otherRow.top + otherRow.bottom) / 2));
    HWND categoryMenu = getPopup();
    contextClick(categoryMenu, 10, 1);
    waitFor([&] { return query(21, 1) == 0; }, "Remove category did not clear the tag");
    clickScreen(cat);
    waitFor([&] { return query(21, 1) == 1; }, "Removing a tag forgot the last color");
    for (int i = 0; i < 3; ++i) {
        const auto rect = remoteRect(process, list, LVM_GETITEMRECT, 1, {LVIR_BOUNDS, 0, 0, 0});
        SendMessageW(list, WM_RBUTTONUP, 0, MAKELPARAM(MulDiv(65, dpi, 96), (rect.top + rect.bottom) / 2));
        HWND menu = getPopup();
        auto before = GetClipboardSequenceNumber();
        contextClick(menu, 12 + i, 1);
        Clipboard clip(before);
        if (!i) clip.checkAudio(audio / L"take2.wav");
        else require(clip.text() == (i == 1 ? L"take2.wav" : (audio / L"take2.wav").wstring()),
                     "Copy filename or Copy path did not use the clicked file");
        require(SendMessageW(list, LVM_GETNEXTITEM, -1, LVNI_SELECTED) == prior && query(21, 1) == 1,
                "Context copy changed selection or category");
    }
    auto renameFile = [&](const wchar_t* name, bool cancel, bool collision = false) {
        RECT cell = remoteRect(process, list, LVM_GETITEMRECT, 1, {LVIR_BOUNDS, 0, 0, 0});
        SendMessageW(list, WM_RBUTTONUP, 0, MAKELPARAM(MulDiv(65, dpi, 96), (cell.top + cell.bottom) / 2));
        HWND menu = getPopup();
        captureWindow(menu, L"ui-smoke-file-menu.bmp");
        contextClick(menu, 11, 1);
        HWND edit = nullptr;
        waitFor([&] { edit = GetDlgItem(process.window, 121); return edit && IsWindowVisible(edit); },
                "Rename did not open an inline editor");
        captureWindow(process.window, L"ui-smoke-rename-file.bmp");
        SendMessageW(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(name));
        key(edit, cancel ? VK_ESCAPE : VK_RETURN);
        if (collision) {
            pumpFor(110);
            require(IsWindowVisible(edit) && std::filesystem::exists(audio / L"take2.wav"), "Rename overwrote a file");
            key(edit, VK_ESCAPE);
        }
        waitFor([&] { return !IsWindowVisible(edit); }, "Inline editor did not close");
        require(query(21, 1) == 1, "Rename lost its category");
    };
    renameFile(L"cancel.wav", true);
    renameFile(L"take1.wav", false, true);
    renameFile(L"take2 renamed.wav", false);
    require(std::filesystem::exists(audio / L"take2 renamed.wav") && !std::filesystem::exists(audio / L"take2.wav"),
            "Inline rename did not update the disk");
    renameFile(L"take2.wav", false);
    auto modifierClick = [&](WORD keyCode, HWND control) {
        RECT bounds{};
        GetWindowRect(control, &bounds);
        INPUT keyEvent{};
        keyEvent.type = INPUT_KEYBOARD;
        keyEvent.ki.wVk = keyCode;
        SendInput(1, &keyEvent, sizeof(keyEvent));
        clickScreen({(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2});
        keyEvent.ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(1, &keyEvent, sizeof(keyEvent));
        pumpFor(90);
    };
    auto orange = childControl(process.window, kFilter + 2);
    auto plainClick = [&](HWND target) {
        RECT bounds{};
        GetWindowRect(target, &bounds);
        clickScreen({(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2});
        pumpFor(80);
    };
    plainClick(allColors);
    require(count() == kFixtureCount - 2 && !query(5) && check(0) == BST_UNCHECKED,
            "Clearing all colors should leave only the uncategorized rows");
    captureWindow(process.window, L"ui-smoke-uncategorized.bmp");
    plainClick(red);
    require(count() == 2 && query(5) == 2 && check(0) == BST_INDETERMINATE,
            "Normal click did not isolate red");
    plainClick(red);
    require(count() == kFixtureCount - 2 && !query(5), "Second click did not restore uncategorized only");
    plainClick(allColors);
    require(count() == kFixtureCount && check(0) == BST_CHECKED, "Select all missed tagged or untagged files");
    modifierClick(VK_SHIFT, orange);
    const auto partial = query(5);
    require(count() == 2 && partial == (2046 ^ 4) && check(0) == BST_INDETERMINATE &&
            check(1) == BST_CHECKED && check(2) == BST_UNCHECKED,
            "Shift-click did not exclude just orange and hide untagged files");
    captureWindow(process.window, L"ui-smoke-partial-categories.bmp");
    plainClick(orange);
    require(!count() && query(5) == 4, "An empty color unexpectedly showed uncategorized files");
    plainClick(red);
    plainClick(red);
    require(count() == 2 && query(5) == partial, "Switching solo lost the prior combination");
    modifierClick(VK_SHIFT, orange);
    require(count() == kFixtureCount && check(0) == BST_CHECKED, "Rechecking the last color hid untagged files");
    plainClick(red);
    modifierClick(VK_SHIFT, orange);
    require(query(5) == 6 && count() == 2, "Shift did not extend the isolated set");
    plainClick(allColors);
    require(count() == kFixtureCount && check(0) == BST_CHECKED, "Clicking the dash did not restore all colors");
    for (WORD modifier : {VK_CONTROL, VK_MENU}) {
        modifierClick(modifier, red);
        require(count() == 2 && query(5) == 2, "Existing Ctrl/Alt color shortcut broke");
        modifierClick(modifier, red);
        require(count() == kFixtureCount && check(0) == BST_CHECKED, "Ending solo did not restore all colors");
    }

    HWND vertical = nullptr;
    waitFor(
        [&] {
            vertical = childControl(process.window, kVerticalRail);
            return vertical && IsWindowVisible(vertical);
        },
        "Custom vertical scrollbar is missing");
    HWND smooth = childControl(process.window, 0x6A13);
    require(smooth != nullptr, "Smooth-scroll compositor is missing");
    const auto startRow = SendMessageW(list, LVM_GETTOPINDEX, 0, 0);
    auto detailsWheel = [&](int delta) { SendMessageW(list, WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(delta)), 0); };
    detailsWheel(-WHEEL_DELTA);
    require(IsWindowVisible(smooth), "Wheel scrolling did not start the smooth compositor");
    waitFor([&] { return query(43) > startRow * 1000; }, "Smooth scrolling never advanced");
    auto previousPosition = query(43);
    for (int step = 0; step < 3; ++step) {
        detailsWheel(-WHEEL_DELTA / 2);
        pumpFor(20);
        const auto position = query(43);
        require(position >= previousPosition && IsWindowVisible(smooth) &&
                SendMessageW(list, LVM_GETTOPINDEX, 0, 0) == startRow,
                "Repeated wheel input flashed or reversed the native list");
        previousPosition = position;
    }
    captureWindow(process.window, L"ui-smoke-smooth-scroll.bmp");
    detailsWheel(2 * WHEEL_DELTA);
    waitFor([&] { return query(43) < previousPosition; }, "Reversing the wheel kept moving toward the old target");
    waitFor([&] { return !IsWindowVisible(smooth); }, "Smooth-scroll compositor did not settle", 2000);
    require(SendMessageW(list, LVM_GETTOPINDEX, 0, 0) > 0, "Wheel scroll did not change the file list position");
    // Interrupt a partial-row movement. A point near the bottom of the
    // native row now belongs to the next visible file.
    const auto topBeforeClick = SendMessageW(list, LVM_GETTOPINDEX, 0, 0);
    const auto hit = remoteRect(process, list, LVM_GETITEMRECT, int(topBeforeClick + 2));
    const auto hitPoint = MAKELPARAM(MulDiv(72, dpi, 96), hit.bottom - 3);
    detailsWheel(-WHEEL_DELTA / 4);
    waitFor([&] { return query(43) > topBeforeClick * 1000 + 200; }, "Partial wheel movement was lost");
    SendMessageW(list, WM_LBUTTONDOWN, MK_LBUTTON, hitPoint);
    SendMessageW(list, WM_LBUTTONUP, 0, hitPoint);
    require(!IsWindowVisible(smooth) &&
            SendMessageW(list, LVM_GETNEXTITEM, -1, LVNI_SELECTED) == topBeforeClick + 3,
            "Interrupting a scroll selected a different row from the one under the pointer");
    RECT verticalRect{};
    GetWindowRect(vertical, &verticalRect);
    require(verticalRect.right - verticalRect.left <= MulDiv(10, dpi, 96), "Vertical scrollbar is not slim");
    clickScreen({(verticalRect.left + verticalRect.right) / 2,
                 verticalRect.top + (verticalRect.bottom - verticalRect.top) * 4 / 5});
    waitFor([&] { return SendMessageW(list, LVM_GETTOPINDEX, 0, 0) > 0; },
            "Custom vertical scrollbar did not move the file list");
    captureWindow(process.window, L"ui-smoke-vertical-scroll.bmp");
    testFileDrag(process, list, audio / L"take1.wav", DROPEFFECT_COPY, {}, true);
    testFileDrag(process, list, audio / L"take1.wav");
    const auto moved = root / L"Moved file \u65e5\u672c\u8a9e.wav";
    testFileDrag(process, list, audio / L"take1.wav", DROPEFFECT_MOVE, moved);

    // Exercise native header clicks and resizable columns on the shipped control.
    const int catWidth = static_cast<int>(SendMessageW(list, LVM_GETCOLUMNWIDTH, 0, 0));
    const int nameWidth = static_cast<int>(SendMessageW(list, LVM_GETCOLUMNWIDTH, 1, 0));
    auto dragHeading = [&](int from, int to) {
        RECT r{};
        GetWindowRect(header, &r);
        const auto y = (r.top + r.bottom) / 2;
        moveScreen({r.left + from, y});
        pumpFor(30);
        mouseButton(MOUSEEVENTF_LEFTDOWN);
        for (int i = 1; i <= 8; ++i) {
            moveScreen({r.left + from + (to - from) * i / 8, y});
            pumpFor(22);
        }
        mouseButton(MOUSEEVENTF_LEFTUP);
        pumpFor(100);
    };
    const auto sortBeforeDrag = query(20);
    dragHeading(catWidth / 2, catWidth + nameWidth - 10);
    captureWindow(process.window, L"ui-smoke-header-drag.bmp");
    require(query(19, 0) == 1 && query(19, 1) == 0 && query(20) == sortBeforeDrag,
            "Dragging a heading failed to move the column or sorted the list");
    require(SendMessageW(list, LVM_GETCOLUMNWIDTH, 0, 0) == nameWidth, "Column width did not follow its heading");
    dragHeading(nameWidth + catWidth / 2, 9);
    require(query(19, 0) == 0 && query(19, 1) == 1, "Reverse column drag did not restore order");
    const int x = catWidth + 15;
    SendMessageW(header, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, 8));
    SendMessageW(header, WM_LBUTTONUP, 0, MAKELPARAM(x, 8));
    SendMessageW(list, LVM_SETCOLUMNWIDTH, 1, 177);
    require(SendMessageW(list, LVM_GETCOLUMNWIDTH, 1, 0) == 177, "Filename column is not resizable");
    SendMessageW(header, WM_LBUTTONDOWN, MK_LBUTTON | MK_CONTROL, MAKELPARAM(x, 8));
    SendMessageW(header, WM_LBUTTONUP, MK_CONTROL, MAKELPARAM(x, 8));
    const int desiredWidth = MulDiv(310, dpi, 96);
    SetWindowPos(process.window,
                 nullptr,
                 windowRect.left,
                 windowRect.top,
                 desiredWidth,
                 windowRect.bottom - windowRect.top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    GetWindowRect(process.window, &windowRect);
    require(windowRect.right - windowRect.left == desiredWidth, "Window cannot be resized to a narrow portrait width");
    require(process.alive(), "App exited during list interactions");
    RedrawWindow(process.window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    captureWindow(process.window, L"ui-smoke-narrow.bmp");
    HWND horizontal = nullptr;
    waitFor(
        [&] {
            horizontal = childControl(process.window, kHorizontalRail);
            return horizontal && IsWindowVisible(horizontal);
        },
        "Custom horizontal scrollbar is missing at narrow width");
    RECT horizontalRect{};
    GetWindowRect(horizontal, &horizontalRect);
    require(horizontalRect.bottom - horizontalRect.top <= MulDiv(10, dpi, 96), "Horizontal scrollbar is not slim");
    clickScreen({horizontalRect.left + (horizontalRect.right - horizontalRect.left) * 4 / 5,
                 (horizontalRect.top + horizontalRect.bottom) / 2});
    waitFor([&] { return GetScrollPos(list, SB_HORZ) > 0; }, "Custom horizontal scrollbar did not move the columns");
    captureWindow(process.window, L"ui-smoke-horizontal-scroll.bmp");
    HWND extraSort = childControl(process.window, 123);
    waitFor([&] { return extraSort && IsWindowVisible(extraSort); }, "Offscreen heading lost its sort indicator");

    // The same virtual selection must drive thumbnails and Details, including
    // after the number of columns changes or a search temporarily hides it.
    SendMessageW(header, WM_RBUTTONUP, 0, MAKELPARAM(18, 9));
    HWND cols = getPopup();
    captureWindow(cols, L"ui-smoke-columns.bmp");
    contextClick(cols, 0);
    require(!IsWindowVisible(allColors) && SendMessageW(header, HDM_GETITEMCOUNT, 0, 0) == 3,
            "Column menu did not hide Cat");
    contextClick(cols, 0);
    dismiss(cols);
    auto videos = root / L"Video files";
    std::filesystem::create_directories(videos);
    for (int i = 1; i <= 14; ++i)
        makeVideo(videos / (L"Example long video filename with a number " + std::to_wstring(i) + L".mp4"), i == 13);
    openByEnter(process, path, list, videos, 0);
    button(109);
    HWND grid = childControl(process.window, 112), surface = childControl(process.window, 113);
    waitFor([&] { return grid && IsWindowVisible(grid) && count() == 14; }, "Video grid did not load");
    testRefresh(109, videos / L"Example long video filename with a number 1.mp4");
    waitFor([&] { return query(30, 0) > 0; }, "Video duration missing in thumbnail mode", 6000);
    waitFor([&] { return query(48) == MAKELONG(160, 90); }, "Original video dimensions missing", 6000);
    focusControl(process.window, grid);
    // Undo the simulated app deactivation from the earlier audio checks.
    SendMessageW(process.window, WM_ACTIVATEAPP, TRUE, 0);
    POINT resPoint{LOWORD(query(49)), HIWORD(query(49))};
    const auto lower = resPoint.y;
    ClientToScreen(grid, &resPoint);
    captureWindow(process.window, L"ui-smoke-resolution.bmp");
    require(SetCursorPos(resPoint.x, resPoint.y) && WindowFromPoint(resPoint) == grid,
            "Resolution label not visible in active grid");
    pumpFor(80);
    require(!query(50), "Resolution tip appeared without a delay");
    waitFor([&] { return query(50); }, "Resolution hover did not show a tooltip");
    SetCursorPos(resPoint.x - 100, resPoint.y);
    waitFor([&] { return !query(50); }, "Resolution tooltip stayed over the list");
    button(111);
    settings = getPopup();
    menuClick(settings, 13, 75);
    require(query(47) == 2 && HIWORD(query(49)) < lower, "Resolution did not move to the filename row");
    dismiss(settings);
    captureWindow(process.window, L"ui-smoke-resolution-inline.bmp");
    button(111);
    settings = getPopup();
    menuClick(settings, 13, 75);
    dismiss(settings);
    focusControl(process.window, grid);
    key(grid, 'A');
    waitFor([&] { return query(31) && query(33, 0); }, "A did not start animated previews", 10000);
    auto cachedAnimation = [&] {
        for (const auto& file : std::filesystem::directory_iterator(cacheDir))
            if (file.path().extension() == L".frames") return true;
        return false;
    };
    waitFor(cachedAnimation, "Animation frames were not saved to the app cache", 6000);
    SendMessageW(process.window, WM_ACTIVATEAPP, FALSE, 0);
    require(query(35) && query(31) && query(33, 0), "Default blur did not freeze the cached thumbnail");
    SendMessageW(process.window, WM_ACTIVATEAPP, TRUE, 0);
    require(!query(35) && query(33, 0), "Activation did not resume thumbnails");
    button(111);
    settings = getPopup();
    HWND secondsField = GetDlgItem(settings, 302);
    require(secondsField && IsWindowVisible(secondsField), "Missing thumbnail timeout field");
    focusControl(settings, secondsField);
    SendMessageW(secondsField, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"1"));
    key(secondsField, VK_RETURN);
    waitFor([&] { return query(36) == 1 && query(10) == 320; }, "Timeout field altered the player height");
    dismiss(settings);
    SendMessageW(process.window, WM_ACTIVATEAPP, FALSE, 0);
    pumpFor(250);
    require(!query(35), "Inactivity timeout fired too early");
    waitFor([&] { return query(35) && query(31); }, "Inactivity timeout did not expire", 2000);
    SendMessageW(process.window, WM_ACTIVATEAPP, TRUE, 0);
    require(!query(35) && query(33, 0), "Returning to app failed to restore cached animation");
    // Both toggle paths must immediately reuse the existing in-memory frames.
    button(111);
    settings = getPopup();
    menuClick(settings, 14);
    require(!query(31) && !query(33, 0), "Disabling animations left the animated frame visible");
    menuClick(settings, 14);
    require(query(31) && query(33, 0), "Settings discarded the cached preview");
    dismiss(settings);
    focusControl(process.window, grid);
    key(grid, 'A');
    waitFor([&] { return !query(31); }, "A did not disable animated previews");
    key(grid, 'A');
    waitFor([&] { return query(31); }, "A did not re-enable animated previews");
    require(query(33, 0), "Shortcut did not immediately restore cached frames");
    key(grid, 'A');
    waitFor([&] { return !query(31); }, "A did not restore the previous preference");
    SendMessageW(process.window, WM_ACTIVATEAPP, FALSE, 0);
    SendMessageW(process.window, WM_ACTIVATEAPP, TRUE, 0);
    require(!query(31) && query(35), "Activation overrode a manual animation disable");
    const auto beforeFrameClear = query(45);
    SendMessageW(childControl(process.window, 109), WM_RBUTTONUP, 0, MAKELPARAM(8, 9));
    contextClick(getPopup(), 0);
    waitFor([&] { return query(45) > beforeFrameClear && !query(14) && count() == 14 && !cachedAnimation(); },
            "Clear cache and refresh left current video animations on disk");
    button(111);
    settings = getPopup();
    SendMessageW(settings, WM_MOUSEMOVE, 0, MAKELPARAM(MulDiv(50,dpi,96), MulDiv(9*28+14+8,dpi,96)));
    key(settings, VK_RIGHT);
    waitFor([&] { return query(26) == 1; }, "Preview dimension dropdown keyboard selection failed");
    dismiss(settings);
    require(!IsWindowVisible(list) && query(1) == 1, "Narrow thumbnail mode did not default to one per row");
    require(IsWindowVisible(childControl(process.window, 114)) && IsWindowVisible(childControl(process.window, 115)),
            "Thumbnail sort controls missing");
    button(115);
    button(114);
    button(114);
    RECT full{}, transport{}, picture{}, viewport{};
    GetWindowRect(grid, &full);
    GetWindowRect(play, &transport);
    require(!IsWindowVisible(surface) && !query(8) && transport.top - full.bottom <= MulDiv(22, dpi, 96),
            "Empty player reserved space before the first video");
    captureWindow(process.window, L"ui-smoke-idle.bmp");
    auto wheel = [&](int ticks) {
        SendMessageW(grid, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(ticks * WHEEL_DELTA)), 0);
        pumpFor(230);
    };
    focusControl(process.window, grid);
    // Sorting can leave the top of the first tile above the viewport. The
    // pixel probe and simulated press both use offsets from the tile top.
    wheel(5);
    require(query(32, 0) == 0 && query(32, 1) + MulDiv(32, dpi, 96) < full.bottom - full.top,
            "The two video press targets must be in view");
    static_assert(abser::ui::VIDEO_SELECTED != abser::ui::ACCENT);
    auto tileColor = [&](int row) {
        const int y = int(query(32, row)) + MulDiv(5, dpi, 96);
        HDC dc = GetDC(grid);
        const auto color = GetPixel(dc, MulDiv(9, dpi, 96), y);
        ReleaseDC(grid, dc);
        return color;
    };
    auto pressTile = [&](int row) {
        const auto point = MAKELPARAM(MulDiv(50, dpi, 96), query(32, row) + MulDiv(32, dpi, 96));
        SendMessageW(grid, WM_LBUTTONDOWN, MK_LBUTTON, point);
        // Read live pixels before releasing the mouse. A forced repaint or
        // waiting for the decoder here would hide delayed click feedback.
        const COLORREF pressedColor = tileColor(row);
        if (pressedColor != abser::ui::VIDEO_SELECTED) {
            std::cerr << "Pressed row " << row << " at " << int(short(HIWORD(point)))
                      << ", selected " << SendMessageW(list, LVM_GETNEXTITEM, -1, LVNI_SELECTED)
                      << ", color " << std::hex << pressedColor << std::dec << std::endl;
            captureWindow(process.window, L"ui-smoke-press-failure.bmp");
            throw std::runtime_error("Video tile was not cyan on mouse-down");
        }
        SendMessageW(grid, WM_LBUTTONUP, 0, point);
        require(tileColor(row) == abser::ui::VIDEO_SELECTED, "Mouse-up cleared the video highlight");
    };
    pressTile(1);
    pressTile(0);
    require(tileColor(1) == abser::ui::SELECTED, "Rapid selection left the previous tile active");
    waitFor([&] {
        require(tileColor(0) == abser::ui::VIDEO_SELECTED, "Video highlight flickered while opening");
        return query(3) && audioState(process) == 3;
    }, "Selecting a video did not start native preview", 6000);
    waitFor([&] { return surface && IsWindowVisible(surface); }, "Preview surface never became visible");
    pumpFor(400);
    require(tileColor(0) == abser::ui::VIDEO_SELECTED, "Playback changed the selection color");
    captureWindow(process.window, L"ui-smoke-video.bmp");
    {
        const auto beforeCopy = GetClipboardSequenceNumber();
        controlKey('C');
        Clipboard clip(beforeCopy);
        const auto file = clip.file();
        require(file.parent_path() == videos && file.extension() == L".mp4" &&
                    !IsClipboardFormatAvailable(CF_WAVE) && !IsClipboardFormatAvailable(CF_DIBV5),
                "Ctrl+C should offer the video as a file only");
    }
    GetWindowRect(surface, &picture);
    GetWindowRect(grid, &viewport);
    require(!query(8) && picture.top >= viewport.top && picture.bottom < viewport.bottom &&
                viewport.bottom == full.bottom,
            "Video did not play inside its thumbnail");
    auto bodyPoint = POINT{(picture.left + picture.right) / 2, (picture.top + picture.bottom) / 2};
    auto videoContext = [&] {
        moveScreen(bodyPoint);
        mouseButton(MOUSEEVENTF_RIGHTDOWN);
        mouseButton(MOUSEEVENTF_RIGHTUP);
        HWND menu = getPopup();
        pumpFor(70);
        return menu;
    };
    HWND playingMenu = videoContext();
    RECT playingBounds{};
    GetClientRect(playingMenu, &playingBounds);
    captureWindow(playingMenu, L"ui-smoke-playing-menu.bmp");
    dismiss(playingMenu);
    require(audioState(process) == 3, "Right-click interrupted playback");
    const auto clickedPosition = query(9);
    clickScreen(bodyPoint);
    waitFor([&] { return query(13) && audioState(process) == 3 && query(9) > clickedPosition + 80; },
            "Inline Toggle Size failed or restarted playback");
    auto topmost = [](HWND w) { return (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; };
    HWND overflow = GetAncestor(surface, GA_ROOT);
    require(overflow != process.window && !topmost(overflow), "Enlarged video must start unpinned");
    auto setPinned = [&](bool enabled) {
        button(111);
        settings = getPopup();
        menuClick(settings, 11);
        dismiss(settings);
        waitFor([&] { return topmost(overflow) == enabled; }, "Always on top did not update the enlarged player");
        require(!topmost(process.window) && query(13) && IsWindowVisible(surface),
                "Pinning the preview changed the browser or collapsed playback");
    };
    setPinned(true);
    setPinned(false);
    auto clickVideo = [&] {
        RECT body{};
        GetWindowRect(surface, &body);
        clickScreen({(body.left + body.right) / 2, (body.top + body.bottom) / 2});
    };
    clickVideo();
    waitFor([&] { return !query(13); }, "Second size click did not collapse");
    button(111);
    settings = getPopup();
    menuClick(settings, 20, 25);
    require(query(39), "Could not select Toggle Pause");
    dismiss(settings);
    clickVideo();
    waitAudioState(process, 4, "Inline video did not pause on click");
    auto checkSelection = [&](int row, const char* message) {
        // Check a fresh paint as well as the immediate mouse-down pixels above.
        RedrawWindow(grid, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        require(SendMessageW(list, LVM_GETNEXTITEM, -1, LVNI_SELECTED) == row &&
                    tileColor(row) == abser::ui::VIDEO_SELECTED, message);
    };
    checkSelection(0, "Inline pause changed the selection highlight");
    const auto pausedPosition = query(9);
    {
        HWND menu = videoContext();
        RECT pausedBounds{};
        GetClientRect(menu, &pausedBounds);
        require(pausedBounds.bottom - playingBounds.bottom == 2 * (MulDiv(23, dpi, 96) + MulDiv(8, dpi, 96)),
                "Paused frame commands or menu spacing are missing");
        captureWindow(menu, L"ui-smoke-paused-menu.bmp");
        const auto beforeCopy = GetClipboardSequenceNumber();
        contextClick(menu, 0);
        const auto pixels = Clipboard(beforeCopy).videoPixels();
        for (bool png : {false, true}) {
            contextClick(videoContext(), 1);
            checkFrameSave(process.window, videos, pixels, png);
        }
        checkSelection(0, "Capture changed the selected video");
        require(audioState(process) == 4 && std::abs(query(9) - pausedPosition) < 30,
                "Frame export changed the paused position");
    }
    clickVideo();
    waitAudioState(process, 3, "Clicking paused thumbnail must resume");
    require(!query(13) && query(9) >= pausedPosition - 120, "Click resume reset time or enlarged video");
    button(111);
    settings = getPopup();
    menuClick(settings, 18, 75);
    require(query(38) && query(8), "Bottom location did not dock the visible video");
    dismiss(settings);
    clickVideo();
    waitAudioState(process, 4, "Bottom video did not pause on click");
    require(query(8) && IsWindowVisible(surface), "Click pause hid its resume target");
    clickVideo();
    waitAudioState(process, 3, "Bottom video did not resume on click");
    key(grid, VK_SPACE);
    waitAudioState(process, 4, "Could not pause for thumbnail resume");
    checkSelection(0, "Docked pause changed the selection highlight");
    pressTile(0);
    waitAudioState(process, 3, "Pressing the paused tile did not resume the video");
    button(111);
    settings = getPopup();
    menuClick(settings, 18, 25);
    menuClick(settings, 20, 75);
    require(!query(39) && !query(38) && !query(8), "Auto did not restore inline playback");
    dismiss(settings);
    GetWindowRect(surface, &picture);
    HWND bar = childControl(process.window, 116), zoom = childControl(process.window, 117);
    require(bar && IsWindowVisible(bar), "Missing inline seek bar");
    auto seekAbove = [&](int percent, int above, bool expanded, bool docked) {
        RECT track{};
        GetWindowRect(bar, &track);
        require(track.bottom - track.top == MulDiv(5, dpi, 96), "Visible seek bar changed height");
        clickScreen({track.left + MulDiv(track.right - track.left - 1, percent, 100),
                     track.top - MulDiv(above, dpi, 96)});
        const auto target = query(30, 0) * percent / 100;
        waitFor([&] { return query(9) >= target - 200 && query(9) <= target + 450; },
                "Click in invisible seek strip did not move the playhead", 1500);
        require(bool(query(13)) == expanded && bool(query(8)) == docked && audioState(process) == 3,
                "Seeking above the track changed preview size, docking or playback");
    };
    seekAbove(50, 20, false, false);
    SetCursorPos(picture.right - 18, picture.bottom - 22);
    waitFor([&] { return IsWindowVisible(zoom); }, "Inline enlarge button missing on hover");
    RECT original{}, large{}, after{};
    GetWindowRect(process.window, &original);
    auto clickControl = [&](HWND target) {
        RECT r{};
        GetWindowRect(target, &r);
        clickScreen({(r.left + r.right) / 2, (r.top + r.bottom) / 2});
        pumpFor(70);
    };
    captureWindow(process.window, L"ui-smoke-hover.bmp");
    clickControl(zoom);
    GetWindowRect(surface, &large);
    GetWindowRect(process.window, &after);
    require(query(13) && EqualRect(&original, &after) && large.right - large.left > picture.right - picture.left &&
                (large.right > original.right || large.left < original.left),
            "Enlarged video must overflow without resizing Abser");
    seekAbove(10, 12, true, false);
    auto dragEdge = [&](bool onLeft, int delta) {
        RECT before{}, resized{};
        GetWindowRect(surface, &before);
        POINT edge{onLeft ? before.left + 2 : before.right - 3, (before.top + before.bottom) / 2};
        moveScreen(edge);
        pumpFor(25);
        mouseButton(MOUSEEVENTF_LEFTDOWN);
        waitFor([&] {
            GUITHREADINFO state{sizeof(state)};
            return GetGUIThreadInfo(GetWindowThreadProcessId(surface, nullptr), &state) &&
                   (state.hwndCapture == surface || state.hwndCapture == GetParent(surface));
        }, "Video did not capture the resize press", 1500);
        moveScreen({edge.x + (onLeft ? -delta : delta), edge.y});
        pumpFor(55);
        mouseButton(MOUSEEVENTF_LEFTUP);
        waitFor([&] {
            GUITHREADINFO state{sizeof(state)};
            return GetGUIThreadInfo(GetWindowThreadProcessId(surface, nullptr), &state) && !state.hwndCapture;
        }, "Video did not finish resizing", 1500);
        GetWindowRect(surface, &resized);
        require(query(13) && (onLeft ? resized.right == before.right : resized.left == before.left),
                "Resizing moved the anchored edge or toggled the preview");
        require(std::abs(9 * (resized.right - resized.left) - 16 * (resized.bottom - resized.top)) <= 10,
                "Resizing distorted the video");
        return resized;
    };
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(process.window, MONITOR_DEFAULTTONEAREST), &monitor);
    const auto work = monitor.rcWork;
    if (work.right - work.left > large.right - large.left + MulDiv(50, dpi, 96)) {
        const int width = original.right - original.left;
        for (bool right : {false, true}) {
            SetWindowPos(process.window, nullptr, right ? work.right - width : work.left, original.top,
                         0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            GetWindowRect(surface, &large);
            GetWindowRect(process.window, &after);
            require(large.left >= work.left && large.right <= work.right &&
                        (right ? large.left < after.left : large.right > after.right),
                    "Preview did not expand away from screen edge");
            auto resized = dragEdge(right, -100);
            require(std::abs((large.right - large.left) - (resized.right - resized.left) - 100) <= 4,
                    "Dragging the outer edge did not resize the video");
            captureWindow(GetAncestor(surface, GA_ROOT), L"ui-smoke-resized.bmp");
            auto minimum = dragEdge(right, -480);
            require(std::abs((minimum.bottom - minimum.top) - (picture.bottom - picture.top)) <= 1,
                    "Player shrank below the default video size");
            auto maximum = dragEdge(right, 420);
            require(std::abs((maximum.bottom - maximum.top) - (large.bottom - large.top)) <= 1,
                    "Player exceeded its configured maximum height");
        }
        SetWindowPos(process.window, nullptr, original.left, original.top, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    clickControl(surface);
    require(!query(13) && IsWindowVisible(surface), "Inline collapse failed");
    RECT track{};
    GetClientRect(bar, &track);
    clickControl(bar);
    waitFor([&] { return query(9) > 2850 && query(9) < 3750; }, "Clicking the seek bar did not skip to the midpoint");
    SendMessageW(bar, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(track.right / 2, 1));
    SendMessageW(bar, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(track.right / 3, 1));
    SendMessageW(bar, WM_LBUTTONUP, 0, MAKELPARAM(track.right / 5, 1));
    waitFor([&] { return query(9) > 1050 && query(9) < 2000; }, "Scrub did not seek to the release position");
    const auto startTime = query(9);
    wheel(-1);
    RECT clipped{};
    GetWindowRect(GetParent(surface), &clipped);
    GetWindowRect(surface, &picture);
    require(!query(8) && clipped.top == viewport.top && picture.top < clipped.top && picture.bottom > clipped.top,
            "A partially visible video must move with its tile and clip below the toolbar");
    captureWindow(process.window, L"ui-smoke-partial.bmp");
    wheel(-3);
    GetWindowRect(surface, &picture);
    GetWindowRect(grid, &viewport);
    require(query(8) && picture.top >= viewport.bottom && viewport.bottom < full.bottom && IsWindowVisible(surface),
            "Video did not dock when scrolled out of view");
    require(IsWindowVisible(bar), "Docked seek bar missing");
    seekAbove(50, 16, false, true);
    const auto anchorBeforeLoop = query(2);
    const auto topBeforeLoop = query(32, anchorBeforeLoop);
    key(grid, 'L');
    waitFor([&] { return query(40); }, "Loop shortcut unavailable in video mode");
    seekAbove(90, 8, false, true);
    waitFor([&] {
        require(query(8) && query(3) && audioState(process) == 3 && query(32, anchorBeforeLoop) == topBeforeLoop,
                "Looping changed layout, scroll or playback");
        return query(9) < 1000;
    }, "Docked video did not loop", 3000);
    key(grid, 'L');
    waitFor([&] { return !query(40); }, "Could not disable video loop");
    seekAbove(50, 16, false, true);
    key(grid, 'P');
    waitFor([&] { return !query(28); }, "Auto-pause could not be disabled for native video drag");
    {
        require(query(20) == -2 && SendMessageW(list, LVM_GETNEXTITEM, -1, LVNI_SELECTED) == 0,
                "Docked drag fixture must be on the first video in descending name order");
        const auto playingFile = videos / L"Example long video filename with a number 14.mp4";
        RECT appRect{}; GetWindowRect(process.window, &appRect);
        const auto anchorRow = query(2);
        const auto anchorTop = query(32, anchorRow);
        DropWindow sink(appRect, DROPEFFECT_COPY, {}, playingFile);
        RECT target{}; GetWindowRect(sink.window, &target);
        POINT destination{(target.left + target.right) / 2, (target.top + target.bottom) / 2};
        RECT videoRect{}; GetWindowRect(surface, &videoRect);
        POINT source{(videoRect.left + videoRect.right) / 2, (videoRect.top + videoRect.bottom) / 2};
        focusControl(process.window, grid);
        moveScreen(source); mouseButton(MOUSEEVENTF_LEFTDOWN);
        try {
            moveScreen(destination);
            waitFor([&] { return sink.target->entered; }, "Could not drag the docked video to native drop target", 4000);
            // A paused decoder must allow Explorer to rename the source on a move.
            HANDLE movable = CreateFileW(playingFile.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            require(movable != INVALID_HANDLE_VALUE, "Preview locked the dragged video against moves");
            CloseHandle(movable);
            mouseButton(MOUSEEVENTF_LEFTUP);
            waitFor([&] { return sink.target->dropped && !GetPropW(process.window, L"Abser.Smoke.DragActive"); },
                    "Docked video drop did not complete", 4000);
            require(sink.target->matchedSource, "Docked player dragged the wrong video");
            require(query(8) && query(32, anchorRow) == anchorTop && count() == 14,
                    "Dragging the docked video shifted the file list");
            waitAudioState(process, 4, "Docked file drag did not pause");
        } catch (...) { mouseButton(MOUSEEVENTF_LEFTUP); throw; }
        focusControl(process.window, grid);
        key(grid, VK_SPACE);
        waitAudioState(process, 3, "Docked video did not resume after drag");
    }
    key(grid, 'P');
    waitFor([&] { return query(28); }, "Auto-pause could not be restored after native video drag");
    clickControl(surface);
    require(query(13), "Docked video did not enlarge");
    setPinned(true);
    SendMessageW(process.window, WM_ACTIVATEAPP, FALSE, 0);
    waitAudioState(process, 4, "Pinned video ignored auto-pause");
    require(topmost(overflow) && !topmost(process.window) && query(13) && IsWindowVisible(surface),
            "Auto-pause hid the pinned preview or raised the whole browser");
    SendMessageW(process.window, WM_ACTIVATEAPP, TRUE, 0);
    key(grid, VK_SPACE);
    waitAudioState(process, 3, "Could not resume a pinned player");
    setPinned(false);
    RECT dockedLarge{};
    GetWindowRect(surface, &dockedLarge);
    auto dockedCustom = dragEdge(dockedLarge.left < original.left, -52);
    require(dockedCustom.bottom - dockedCustom.top < dockedLarge.bottom - dockedLarge.top,
            "The docked player's outer edge did not resize it");
    key(grid,VK_SPACE);
    waitFor([&]{return !query(8)&&!IsWindowVisible(surface);},"Paused enlarged player did not hide");
    key(grid,VK_SPACE);
    waitFor([&]{return query(8)&&query(13)&&IsWindowVisible(surface);},"Resume forgot enlarged player size");
    GetWindowRect(surface, &after);
    require(EqualRect(&after, &dockedCustom), "Resume lost the custom docked dimensions");
    clickControl(surface);
    require(!query(13), "Docked video did not collapse");
    const auto dockTime = query(9);
    require(dockTime > startTime + 60 && audioState(process) == 3, "Playback restarted or stalled on docking");
    captureWindow(process.window, L"ui-smoke-docked.bmp");
    auto jumpToFile = [&] {
        RECT r{};
        GetClientRect(process.window, &r);
        POINT pt{MulDiv(72, dpi, 96), r.bottom - MulDiv(79, dpi, 96)};
        ClientToScreen(process.window, &pt);
        clickScreen(pt);
        pumpFor(120);
    };
    jumpToFile();
    GetWindowRect(surface, &picture);
    GetWindowRect(grid, &viewport);
    require(!query(8) && picture.top >= viewport.top && picture.bottom < viewport.bottom &&
                viewport.bottom == full.bottom,
            "Returning to the thumbnail did not restore the viewport");
    require(query(9) > dockTime + 60 && audioState(process) == 3,
            "Playback restarted or stalled on return to thumbnail");
    SendMessageW(filter, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"absent"));
    require(count() == 0 && query(8), "Filtering away the current file did not dock the video");
    jumpToFile();
    require(count() == 1 && !query(8) && SendMessageW(filter, WM_GETTEXTLENGTH, 0, 0) == 6,
            "Reveal failed to retain active search");
    SendMessageW(filter, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L""));
    require(!query(8) && SendMessageW(list, LVM_GETNEXTITEM, -1, LVNI_SELECTED) == 0 && query(9) > dockTime,
            "Restoring the current file did not preserve playback and selection");
    key(grid, VK_SPACE);
    waitAudioState(process, 4, "Space failed to pause video");
    key(grid, VK_SPACE);
    waitAudioState(process, 3, "Space failed to resume video");
    GetWindowRect(surface,&picture);
    SetCursorPos(picture.right-18,picture.bottom-22);
    waitFor([&]{return IsWindowVisible(zoom);},"Missing zoom after docking");
    clickControl(zoom);
    require(query(13),"Zoom did not engage");
    GetWindowRect(surface, &after);
    require(after.bottom - after.top == dockedCustom.bottom - dockedCustom.top,
            "The inline player forgot the custom height from the dock");
    key(grid,VK_ESCAPE);
    waitFor([&]{return !IsWindowVisible(surface);},"Stop did not hide enlarged player");
    checkSelection(0, "Stopping playback cleared the selection highlight");
    key(grid,VK_SPACE);
    waitFor([&]{return query(13)&&query(3)&&IsWindowVisible(surface);},"Restart forgot enlarged player size");
    const LONG customHeight = dockedCustom.bottom - dockedCustom.top;
    GetClientRect(surface, &after);
    require(after.bottom == customHeight, "Replaying the same file lost the dragged height");
    for (UINT shortcut : {VK_OEM_PLUS, VK_OEM_MINUS, VK_ADD, VK_SUBTRACT}) {
        key(grid, shortcut);
        waitFor([&] { return !query(13); }, "Size shortcut did not collapse the inline player");
        key(grid, shortcut);
        waitFor([&] { return query(13); }, "Size shortcut did not enlarge the inline player");
        GetClientRect(surface, &after);
        require(after.bottom == customHeight, "Size shortcut used maximum height instead of the dragged height");
    }
    SendMessageW(surface, WM_LBUTTONUP, 0, MAKELPARAM(12, 12));
    require(query(13), "A release without a player press collapsed the new video");
    key(grid, VK_DOWN);
    waitFor([&] { return SendMessageW(list, LVM_GETNEXTITEM, -1, LVNI_SELECTED) == 1 && query(3); },
            "Video arrow navigation failed");
    require(query(13),"Switching clips forgot enlarged player size");
    GetClientRect(surface, &after);
    require(after.bottom == customHeight && after.right < after.bottom,
            "Switching to portrait lost the chosen height or aspect ratio");
    clickControl(surface);
    require(!query(13),"Cannot restore normal size on a new video");
    RECT contained{};
    waitFor(
        [&] {
            GetClientRect(surface, &contained);
            return contained.bottom > contained.right && contained.right > 0;
        },
        "Portrait video did not fit inside the default preview");
    waitFor([&] { return tileColor(0) == abser::ui::SELECTED && tileColor(1) == abser::ui::VIDEO_SELECTED; },
            "Switching clips did not move the accent or retain the previous highlight");
    captureWindow(process.window, L"ui-smoke-playing-previous.bmp");
    SendMessageW(process.window, WM_ACTIVATEAPP, FALSE, 0);
    waitAudioState(process, 4, "Switching apps did not pause video");
    checkSelection(1, "Auto-pause changed the selection highlight");
    wheel(-6);
    require(!query(8) && audioState(process) == 4 && !IsWindowVisible(surface), "Paused video kept an empty dock");
    key(grid, VK_SPACE);
    waitFor([&] { return query(8) && audioState(process) == 3 && IsWindowVisible(surface); },
            "Resume did not restore the dock");
    key(grid, VK_SPACE);
    waitFor([&] { return !query(8) && !IsWindowVisible(surface); }, "Pausing the dock should reclaim the space");
    key(grid, VK_SPACE);
    waitFor([&] { return query(8) && audioState(process) == 3; }, "Missing dock on resume");
    button(111);
    settings = getPopup();
    HWND heightField = GetDlgItem(settings, 301);
    require(heightField && IsWindowVisible(heightField) && query(10) == 320, "Missing maximum-height field or default");
    menuClick(settings, 10, 13);
    require(query(10) < 260, "Height slider did not jump to the clicked position");
    auto setHeight = [&](const wchar_t* value, int expected) {
        focusControl(settings, heightField);
        SendMessageW(heightField, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(value));
        key(heightField, VK_RETURN);
        waitFor([&] { return query(10) == expected; }, "Typed height did not apply");
    };
    setHeight(L"189", 189);
    GetClientRect(surface, &picture);
    require(std::abs(int(picture.bottom) - MulDiv(189, dpi, 96)) <= 1, "Maximum height was ignored");
    setHeight(L"400", 400);
    dismiss(settings);
    RECT expanded{};
    GetClientRect(surface, &expanded);
    GetClientRect(process.window, &client);
    require(expanded.bottom > contained.bottom &&
                std::abs(expanded.right * 4 - expanded.bottom * 3) <= 4 &&
                expanded.bottom <= MulDiv(400, dpi, 96),
            "Portrait dock should fit its original aspect ratio and maximum height");
    captureWindow(process.window, L"ui-smoke-portrait.bmp");
    wheel(8);
    require(!query(8), "Visible portrait video stayed docked");
    SendMessageW(process.window, WM_ENTERSIZEMOVE, 0, 0);
    SetWindowPos(process.window, nullptr, 20, 20, MulDiv(640, dpi, 96), MulDiv(740, dpi, 96), SWP_NOZORDER);
    SendMessageW(process.window, WM_EXITSIZEMOVE, 0, 0);
    require(query(1) == 2 && query(2) < 4, "Grid resize lost the visible selection");
    SendMessageW(grid, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-4 * WHEEL_DELTA)), 0);
    pumpFor(240);
    int center = static_cast<int>(query(2));
    require(center > 3, "Grid scrolling did not move the viewport");
    SendMessageW(process.window, WM_ENTERSIZEMOVE, 0, 0);
    SetWindowPos(process.window, nullptr, 20, 20, MulDiv(420, dpi, 96), MulDiv(720, dpi, 96), SWP_NOZORDER);
    SendMessageW(process.window, WM_EXITSIZEMOVE, 0, 0);
    require(std::abs(int(query(2)) - center) <= 1, "Resizing jumped back to an offscreen selection");
    captureWindow(process.window, L"ui-smoke-grid.bmp");
    button(111);
    settings = getPopup();
    menuClick(settings, 13, 25);
    menuClick(settings, 13, 75);
    menuClick(settings, 8, 85);
    require(query(1) == 3, "Three thumbnails per row setting failed");
    menuClick(settings, 8, 50);
    require(query(1) == 2, "Fixed thumbnail count was not applied");
    captureWindow(process.window, L"ui-smoke-wrapped.bmp");
    menuClick(settings, 7, 20);
    require(!IsWindowVisible(grid) && IsWindowVisible(list) && SendMessageW(header, HDM_GETITEMCOUNT, 0, 0) == 5,
            "Video Details needs five columns in a local folder");
    dismiss(settings);
    focusControl(process.window, list);
    key(list, 'B');
    waitFor([&]{return IsWindowVisible(grid) && !IsWindowVisible(list);}, "B did not switch to Thumbnails");
    key(grid, 'B');
    waitFor([&]{return IsWindowVisible(list) && !IsWindowVisible(grid);}, "B did not switch to Details");
    captureWindow(process.window, L"ui-smoke-video-details.bmp");
    waitFor([&] { return query(4, 1) != 0; }, "Windows did not supply a thumbnail for local MP4", 5000);
    require(query(8) && IsWindowVisible(surface), "Details view did not show the active player");
    key(list, VK_ESCAPE);
    waitFor([&] { return !query(8) && !IsWindowVisible(surface); }, "Stop left an empty preview slot");
    button(108);
    waitFor([&] { return IsWindowVisible(list) && count() == 0 && !IsWindowVisible(surface) && !query(14); },
            "Audio mode did not hide video");
    // The native MOVE above took one file out of the audio folder.
    openByEnter(process, path, list, audio, kFixtureCount - 1);
    SendMessageW(list, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-4 * WHEEL_DELTA)), 0);
    pumpFor(230);
    const auto audioTabTop = SendMessageW(list, LVM_GETTOPINDEX, 0, 0);
    require(audioTabTop > 0, "Could not scroll Audio tab before switching");
    key(list, '2');
    waitFor([&] { return count() == 14; }, "2 did not jump to remembered Video path");
    key(grid, '1');
    waitFor([&] { return count() == kFixtureCount - 1 && !query(14); }, "1 did not jump to remembered Audio path");
    require(SendMessageW(list, LVM_GETTOPINDEX, 0, 0) == audioTabTop, "Audio tab lost its scroll position");
    // NTFS can represent an offline placeholder even on a runner with no
    // provider credentials. Test discovery, cache-only browsing and routing
    // status clicks independently from a live provider transfer.
    auto online = root / L"Offline test";
    std::filesystem::create_directory(online);
    auto placeholder = online / L"offline.wav";
    makeWave(placeholder);
    require(SetFileAttributesW(placeholder.c_str(), FILE_ATTRIBUTE_OFFLINE) != FALSE,
            "Could not mark test file offline");
    openByEnter(process, path, list, online, 1);
    require(SendMessageW(header, HDM_GETITEMCOUNT, 0, 0) == 5, "Status column did not appear for an offline file");
    require(query(6), "Offline status was not recognized");
    RECT status = remoteRect(process, list, LVM_GETSUBITEMRECT, 0, {LVIR_BOUNDS, 2, 0, 0});
    require(status.right > status.left, "Could not locate Status cell");
    captureWindow(process.window, L"ui-smoke-cloud.bmp");
    POINT statusPoint{(status.left + status.right) / 2, (status.top + status.bottom) / 2};
    ClientToScreen(list, &statusPoint);
    clickScreen(statusPoint);
    pumpFor(120);
    require(SendMessageW(list, LVM_GETNEXTITEM, -1, LVNI_SELECTED) == -1, "Status click selected the file");
    focusControl(process.window, list);
    key(list, VK_DOWN);
    waitFor([&] { return query(7) != 0; }, "Selecting a placeholder should wait for Play when auto-sync is off");
    SetFileAttributesW(placeholder.c_str(), FILE_ATTRIBUTE_NORMAL);
    waitFor([&] { return !query(6); }, "External change to local availability was missed", 4500);
    captureWindow(process.window, L"ui-smoke-synced.bmp");
    openByEnter(process, path, list, empty, 0);
    require(SendMessageW(header, HDM_GETITEMCOUNT, 0, 0) == 4, "Cloud Status column remained in a local folder");
    auto nested = root / L"Nested";
    std::filesystem::create_directories(nested / L"Child" / L"Grandchild");
    std::filesystem::create_directories(nested / L"Another");
    makeWave(nested / L"2024-04-28 13.41.03.wav");
    makeWave(nested / L"Child" / L"Grandchild" / L"20260417_183312.wav");
    for(int i=0;i<32;++i){
        makeWave(nested/L"Child"/L"Grandchild"/(L"Sound "+std::to_wstring(i)+L".wav"));
        makeWave(nested/L"Another"/(L"Audio "+std::to_wstring(i)+L".wav"));
    }
    openByEnter(process, path, list, nested, 1);
    button(111);
    settings = getPopup();
    menuClick(settings, 4);
    waitFor([&] { return count() == 3; }, "Show subfolders failed");
    dismiss(settings);
    require(SendMessageW(header,HDM_GETITEMCOUNT,0,0)==4,"Removed Path column is still visible");
    {
        const auto oldWidth = SendMessageW(list, LVM_GETCOLUMNWIDTH, 1, 0);
        SendMessageW(list, LVM_SETCOLUMNWIDTH, 1, MulDiv(460, dpi, 96));
        SendMessageW(list, LVM_SCROLL, -GetScrollPos(list, SB_HORZ), 0);
        pumpFor(100);
        const auto r = remoteRect(process, list, LVM_GETITEMRECT, 0, {LVIR_BOUNDS, 0, 0, 0});
        // Read the live pixels, since PrintWindow would force a clean repaint
        // and mask the horizontal scroll trails this test is looking for.
        auto folderStrip = [&] {
            HDC dc = GetDC(list);
            std::vector<COLORREF> strip;
            for (int x = 0; x < MulDiv(114, dpi, 96); ++x)
                strip.push_back(GetPixel(dc, x, (r.top + r.bottom) / 2));
            ReleaseDC(list, dc);
            return strip;
        };
        const auto before = folderStrip();
        require(std::any_of(before.begin(), before.end(), [&](auto c) { return c != before.front(); }),
                "Could not see folder icon on the live list");
        for (int dx : {100, -16, -23, -22, -19}) {
            SendMessageW(list, LVM_SCROLL, dx, 0);
            pumpFor(60);
            require(GetScrollPos(list, SB_HORZ) > 0 && folderStrip() == before,
                    "Folder row left duplicate pixels during horizontal scroll");
        }
        captureWindow(process.window, L"ui-smoke-folder-horizontal.bmp");
        SendMessageW(list, LVM_SCROLL, -GetScrollPos(list, SB_HORZ), 0);
        SendMessageW(list, LVM_SETCOLUMNWIDTH, 1, oldWidth);
        pumpFor(80);
    }
    auto folderClick=[&](int row){
        auto r=remoteRect(process,list,LVM_GETITEMRECT,row,{LVIR_BOUNDS,0,0,0});
        POINT pt{MulDiv(41,dpi,96),(r.top+r.bottom)/2};
        ClientToScreen(list,&pt);
        clickScreen(pt);
        pumpFor(80);
    };
    folderClick(0);
    waitFor([&]{return count()==4;},"Opening Child did not reveal Grandchild");
    folderClick(1);
    waitFor([&]{return count()==37 && query(15)==1;},"Nested folder did not expand under its parent");
    SendMessageW(list,WM_MOUSEWHEEL,MAKEWPARAM(0,static_cast<WORD>(-3*WHEEL_DELTA)),0);
    pumpFor(230);
    require(query(15)==1 && SendMessageW(list,LVM_GETTOPINDEX,0,0)>2,"Details headings did not stick");
    captureWindow(process.window,L"ui-smoke-pinned-details.bmp");
    const auto nestedTop = SendMessageW(list, LVM_GETTOPINDEX, 0, 0);
    makeWave(nested / L"Child" / L"Grandchild" / L"ZZ insert.wav");
    key(list, VK_F5);
    waitFor([&] { return count() == 38 && !query(14); }, "F5 did not reopen nested folders");
    require(SendMessageW(list, LVM_GETTOPINDEX, 0, 0) == nestedTop + 1 && query(15) == 1,
            "Refresh did not keep the same Details row anchored after inserting a file above");
    std::filesystem::remove(nested / L"Child" / L"Grandchild" / L"ZZ insert.wav");
    focusControl(process.window, list);
    INPUT refresh[4]{};
    for (auto& i : refresh) i.type = INPUT_KEYBOARD;
    refresh[0].ki.wVk = VK_CONTROL; refresh[1].ki.wVk = 'R';
    refresh[2].ki.wVk = 'R'; refresh[2].ki.dwFlags = KEYEVENTF_KEYUP;
    refresh[3].ki.wVk = VK_CONTROL; refresh[3].ki.dwFlags = KEYEVENTF_KEYUP;
    require(SendInput(4, refresh, sizeof(INPUT)) == 4, "Could not send Ctrl+R");
    waitFor([&] { return count() == 37 && !query(14); }, "Ctrl+R did not remove the nested file");
    require(SendMessageW(list, LVM_GETTOPINDEX, 0, 0) == nestedTop, "Ctrl+R refresh lost the Details anchor");
    key(list, VK_BACK);
    pumpFor(100);
    require(count() == 37 && !query(14), "Backspace accidentally navigated to parent folder");
    HWND headers=childControl(process.window,119);
    RECT fixed{};
    GetWindowRect(headers,&fixed);
    clickScreen({fixed.left+40, fixed.top+(fixed.bottom-fixed.top)*3/4});
    waitFor([&]{return count()==4;},"Pinned nested heading did not collapse");
    folderClick(1);
    waitFor([&]{return count()==37;},"Nested folder did not reopen");
    wchar_t unchanged[32768]{};
    SendMessageW(path,WM_GETTEXT,32768,reinterpret_cast<LPARAM>(unchanged));
    require(nested.wstring()==unchanged,"Expanding sections changed the address");
    captureWindow(process.window,L"ui-smoke-folder-details.bmp");
    auto openCalendar = [&](int id = 102) {
        button(id);
        HWND calendar{};
        waitFor(
            [&] {
                calendar = FindWindowW(L"Abser.Calendar", nullptr);
                return calendar && IsWindowVisible(calendar);
            },
            "Calendar popup missing");
        pumpFor(60);
        return calendar;
    };
    auto calendarClick = [&](HWND c, int x, int y) {
        POINT pt{MulDiv(x, dpi, 96), MulDiv(y, dpi, 96)};
        ClientToScreen(c, &pt);
        clickScreen(pt);
        pumpFor(70);
    };
    HWND calendar = openCalendar();
    calendarClick(calendar, 220, 21);
    SendMessageW(GetDlgItem(calendar, 412), WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"18:00"));
    RedrawWindow(calendar, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    pumpFor(60);
    captureWindow(calendar, L"ui-smoke-calendar.bmp");
    calendarClick(calendar, 220, 360);
    waitFor([&] { return count() == 4; }, "Daily filename time filter failed");
    require(IsWindowVisible(dateChip) && !IsWindowVisible(clearSearch), "Date-only filter needs only the chip");
    RECT chipOnly{}, combinedChip{};
    GetWindowRect(dateChip, &chipOnly);
    captureWindow(process.window, L"ui-smoke-date.bmp");
    SendMessageW(filter, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"20260417"));
    GetWindowRect(filter, &searchRect);
    GetWindowRect(clearSearch, &clearRect);
    GetWindowRect(dateChip, &combinedChip);
    require(EqualRect(&chipOnly, &combinedChip) && IsWindowVisible(clearSearch) &&
            searchRect.right <= clearRect.left && clearRect.right == combinedChip.left &&
            searchRect.right > searchRect.left, "Date chip moved or covered the text or X");
    captureWindow(process.window, L"ui-smoke-date-text.bmp");
    button(122);
    waitFor([&] { return count() == 4 && IsWindowVisible(dateChip) && !IsWindowVisible(clearSearch); },
            "Clearing text should retain the date filter");
    calendar = openCalendar(124);
    calendarClick(calendar, 60, 360);
    waitFor([&] { return count() == 37 && !IsWindowVisible(dateChip); }, "Clear date filter failed");
    {
        // Keep the existing descending order. Child and Grandchild precede Sound 31..0.
        require(query(20) == -2, "Nested drag fixture must be in descending name order");
        const int row = 16;
        const auto sourceFile = nested / L"Child" / L"Grandchild" / L"Sound 17.wav";
        const auto movedFile = root / L"Moved nested Sound 17.wav";
        SendMessageW(list, LVM_ENSUREVISIBLE, row, FALSE);
        pumpFor(100);
        RECT rowRect = remoteRect(process, list, LVM_GETITEMRECT, row);
        POINT source{MulDiv(100, dpi, 96), (rowRect.top + rowRect.bottom) / 2};
        ClientToScreen(list, &source);
        const auto topBefore = SendMessageW(list, LVM_GETTOPINDEX, 0, 0);
        RECT appRect{}; GetWindowRect(process.window, &appRect);
        DropWindow sink(appRect, DROPEFFECT_MOVE, movedFile, sourceFile);
        RECT target{}; GetWindowRect(sink.window, &target);
        POINT destination{(target.left + target.right) / 2, (target.top + target.bottom) / 2};
        focusControl(process.window, list);
        moveScreen(source); mouseButton(MOUSEEVENTF_LEFTDOWN);
        try {
            moveScreen(destination);
            waitFor([&] { return sink.target->entered; }, "Nested file did not enter native drop target", 4000);
            DragShift shift(true); // Press Shift only after reaching the target.
            mouseButton(MOUSEEVENTF_LEFTUP);
            waitFor([&] { return sink.target->dropped && count() == 36; }, "Nested MOVE did not remove only the moved file", 4000);
            require(sink.target->dropKeys & MK_SHIFT, "Shift change mid-drag did not reach the target");
            require(sink.target->matchedSource && std::filesystem::exists(movedFile) && !std::filesystem::exists(sourceFile),
                    "Nested file move supplied the wrong file");
            require(SendMessageW(list, LVM_GETTOPINDEX, 0, 0) == topBefore && !query(14),
                    "Nested move reset the scroll position or rescanned the folder");
            wchar_t address[32768]{};
            SendMessageW(path, WM_GETTEXT, 32768, reinterpret_cast<LPARAM>(address));
            require(nested.wstring() == address, "Nested move changed the root path");
        } catch (...) { mouseButton(MOUSEEVENTF_LEFTUP); throw; }
    }
    std::filesystem::create_directories(videos / L"Subvideos");
    std::filesystem::create_directories(videos / L"Empty");
    for(int i=0;i<24;++i)makeVideo(videos/L"Subvideos"/(L"Movie "+std::to_wstring(i)+L".mp4"),false);
    makeVideo(videos/L"Empty"/L"Second folder.mp4",false);
    button(109);
    waitFor([&]{return count()==16;},"Video folders should start collapsed");
    button(111);
    settings=getPopup();
    menuClick(settings, 7, 80);
    menuClick(settings, 8, 85);
    dismiss(settings);
    waitFor([&]{return IsWindowVisible(grid) && query(1)==3;},"Thumbnails should have three columns");
    captureWindow(process.window,L"ui-smoke-folder-grid.bmp");
    GetWindowRect(grid,&viewport);
    auto gridHeading=[&](int y){
        clickScreen({viewport.right-MulDiv(23,dpi,96),viewport.top+MulDiv(y,dpi,96)});
        pumpFor(100);
    };
    gridHeading(48);
    waitFor([&]{return count()==17;},"Second video folder should occupy its own row");
    gridHeading(16);
    waitFor([&]{return count()==41;},"Multiple folders did not stay expanded");
    wheel(-3);
    require(query(15)==0 && query(16)==MulDiv(32,dpi,96),"Video folder did not stick");
    captureWindow(process.window,L"ui-smoke-pinned-grid.bmp");
    const auto middleTile = query(2);
    button(109);
    waitFor([&] { return !query(14); }, "Grid refresh did not finish");
    require(query(2) == middleTile && count() == 41 && query(15) == 0,
            "Refreshing the grid lost open sections or the middle tile");
    wheel(-24);
    require(query(15)==-1,"Sticky heading extended into the root files");
    wheel(24);
    wheel(24);
    waitFor([&]{return query(15)==0;},"Sticky heading missing when returning");
    gridHeading(16);
    waitFor([&]{return count()==17;},"Pinned grid heading did not collapse its own section");
    gridHeading(48);
    waitFor([&]{return count()==16;},"Second grid heading did not collapse");
    auto remoteClip = videos / L"Online only video.mp4";
    makeVideo(remoteClip, false);
    require(SetFileAttributesW(remoteClip.c_str(), FILE_ATTRIBUTE_OFFLINE), "Cannot mark video offline");
    key(grid, VK_F5);
    waitFor([&] { return count() == 17 && query(6, 2); }, "Video placeholder not detected");
    pumpFor(200);
    wheel(5);
    pressTile(2); // First video after the two folder rows, still online-only.
    checkSelection(2, "Selecting an online-only video did not highlight it");
    require(!query(3), "Online-only selection started playback");
    captureWindow(process.window, L"ui-smoke-video-badges.bmp");
    require(GetFileAttributesW(remoteClip.c_str()) & FILE_ATTRIBUTE_OFFLINE, "Viewing a tile hydrated its file");
    auto batch = root / L"Online archive";
    std::filesystem::create_directory(batch);
    for (int i = 0; i < 40; ++i) {
        const auto item = batch / (std::to_wstring(i) + L".mp4");
        std::ofstream(item, std::ios::binary) << std::string(40 - i, 'x');
        require(SetFileAttributesW(item.c_str(), FILE_ATTRIBUTE_OFFLINE), "Could not mark batch fixture offline");
    }
    openByEnter(process, path, list, batch, 40, grid);
    button(111);
    settings = getPopup();
    menuClick(settings, 25);
    dismiss(settings);
    require(query(20) == -2, "Enabling retrieval changed the saved sort");
    button(114);
    require(query(20) == 2 && query(25, 0) == 40 && query(25, 39) == 1,
            "Cloud folder should display natural filename order");
    captureWindow(process.window, L"ui-smoke-cloud-sort.bmp");
    // Ordinary offline test files are marked skipped when the worker visits them.
    const int firstEnd = int(query(42));
    require(query(41) == 0 && firstEnd > 0 && firstEnd < 20, "Unexpected grid viewport");
    waitFor([&] { return query(24, firstEnd - 1); }, "Smallest visible file was not checked", 5000);
    require(!query(24, 39), "Background retrieval ran ahead of visible videos");
    // Page down once using the track so a large Windows wheel setting
    // cannot jump all the way to the end of the three-column grid.
    RECT batchView{};
    GetClientRect(grid, &batchView);
    const auto trackPoint = MAKELPARAM(batchView.right - 2, batchView.bottom - 3);
    SendMessageW(grid, WM_LBUTTONDOWN, MK_LBUTTON, trackPoint);
    SendMessageW(grid, WM_LBUTTONUP, 0, trackPoint);
    pumpFor(185);
    const int intermediate = std::max(firstEnd, int(query(41)));
    require(intermediate < query(42), "Page down did not reveal new cloud files");
    wheel(-80);
    require(intermediate < query(41), "Cloud scroll fixture did not move twice");
    require(!query(24, 39) && !query(24, intermediate), "Retrieval did not wait for scrolling to stop");
    waitFor([&] { return query(24, 39); }, "Retrieval never resumed at the bottom", 5000);
    require(!query(24, intermediate) && query(20) == 2, "Worker revisited a stale viewport or changed the sort");
    waitFor([&] {
        for (int i = 0; i < 40; ++i)
            if (!query(24, i)) return false;
        return true;
    }, "Background retrieval did not finish the list", 8000);
    button(114);
    button(111);
    settings = getPopup();
    menuClick(settings, 25);
    dismiss(settings);
    SetFileAttributesW(remoteClip.c_str(), FILE_ATTRIBUTE_NORMAL);
    openByEnter(process, path, list, videos, 17, grid);
    auto images = root / L"Pictures";
    std::filesystem::create_directories(images);
    for (int id = 0; id < 6; ++id) {
        constexpr int w = 128, h = 80;
        BITMAPINFOHEADER info{};
        info.biSize = sizeof(info);
        info.biWidth = w;
        info.biHeight = h;
        info.biPlanes = 1;
        info.biBitCount = 32;
        BITMAPFILEHEADER file{};
        file.bfType = 0x4d42;
        file.bfOffBits = sizeof(file) + sizeof(info);
        file.bfSize = file.bfOffBits + w * h * 4;
        std::ofstream out(images / (L"Photo " + std::to_wstring(id) + L".bmp"), std::ios::binary);
        out.write(reinterpret_cast<const char*>(&file), sizeof(file));
        out.write(reinterpret_cast<const char*>(&info), sizeof(info));
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                DWORD pixel = RGB(80 + id * 25, 60 + x, 60 + y + id * 10);
                out.write(reinterpret_cast<const char*>(&pixel), sizeof(pixel));
            }
    }
    makeWave(images / L"Ignore.wav");
    makeVideo(images / L"Ignore.mp4", false);
    button(120);
    waitFor([&] { return !query(14) && IsWindowVisible(grid) && !IsWindowVisible(play); }, "Image mode not active");
    openByEnter(process, path, list, images, 6, grid);
    testRefresh(120, images / L"Photo 0.bmp");
    require(!IsWindowVisible(volume) && !IsWindowVisible(childControl(process.window, 106)) &&
                !IsWindowVisible(surface) && !query(8),
            "Image mode still shows transport");
    RECT gridRect{}, winClient{};
    GetWindowRect(grid, &gridRect);
    GetClientRect(process.window, &winClient);
    MapWindowPoints(process.window, nullptr, reinterpret_cast<POINT*>(&winClient), 2);
    require(gridRect.bottom == winClient.bottom, "Image mode reserved player space");
    focusControl(process.window, grid);
    key(grid, VK_DOWN);
    waitFor([&] { return query(4, 0) && query(4, 5); }, "Image previews did not load");
    waitFor([&] { return query(48) == MAKELONG(128, 80); }, "Original image dimensions missing");
    require(SendMessageW(list, LVM_GETNEXTITEM, -1, LVNI_SELECTED) == 0 && !query(3) && audioState(process) != 3,
            "Image selection tried to play media");
    pumpFor(100);
    captureWindow(process.window, L"ui-smoke-images.bmp");
    {
        const auto beforeCopy = GetClipboardSequenceNumber();
        controlKey('C');
        Clipboard clip(beforeCopy);
        require(clip.file().parent_path() == images, "Ctrl+C did not copy the selected image file");
        clip.checkImage();
    }
    clickScreen({gridRect.left + MulDiv(40, dpi, 96), gridRect.top + MulDiv(31, dpi, 96)});
    waitFor([&] { return query(23); }, "Clicking an image did not enlarge it");
    auto enlarged = FindWindowW(L"Static", L"Abser image preview");
    RECT imageRect{};
    require(enlarged && GetWindowRect(enlarged, &imageRect) && imageRect.bottom - imageRect.top > MulDiv(65,dpi,96),
            "Image popup did not enlarge the selected thumbnail");
    clickScreen({(imageRect.left + imageRect.right)/2, (imageRect.top + imageRect.bottom)/2});
    waitFor([&] { return !query(23); }, "Clicking the enlarged image did not close it");
    button(111);
    settings = getPopup();
    SendMessageW(settings, WM_MOUSEMOVE, 0, MAKELPARAM(MulDiv(50,dpi,96), MulDiv(9*28+14+8,dpi,96)));
    key(settings, VK_LEFT);
    waitFor([&] { return query(26) == 0; }, "Could not return to longest-side limit");
    dismiss(settings);
    focusControl(process.window, grid);
    key(grid, VK_OEM_PLUS);
    waitFor([&] { return query(23); }, "Plus did not enlarge selected image");
    GetWindowRect(enlarged, &imageRect);
    require(std::abs((imageRect.right - imageRect.left) - MulDiv(400,dpi,96)) <= 2,
            "Longest-side limit did not cap landscape image width");
    key(grid, VK_OEM_MINUS);
    waitFor([&] { return !query(23); }, "Minus did not close image preview");
    button(111);
    settings = getPopup();
    SendMessageW(settings, WM_MOUSEMOVE, 0, MAKELPARAM(MulDiv(50,dpi,96), MulDiv(9*28+14+8,dpi,96)));
    key(settings, VK_RIGHT);
    waitFor([&] { return query(26) == 1; }, "Could not restore height limit");
    RECT menu{};
    GetClientRect(settings, &menu);
    require(menu.bottom >= MulDiv(16 * 28 + 5, dpi, 96), "Settings bottom padding is missing");
    menuClick(settings, 7, 20);
    dismiss(settings);
    require(IsWindowVisible(list) && SendMessageW(header, HDM_GETITEMCOUNT, 0, 0) == 4,
            "Image details needs preview and no duration");
    captureWindow(process.window, L"ui-smoke-image-details.bmp");
    button(109);
    waitFor([&] { return count() == 17 && IsWindowVisible(play); }, "Video path or controls lost after images");
    key(list, '3');
    waitFor([&] { return count() == 6 && !IsWindowVisible(play); }, "3 did not jump to remembered Image path");
    focusControl(process.window, list);
    INPUT keys[4]{};
    for (int i = 0; i < 4; i++) {
        keys[i].type = INPUT_KEYBOARD;
        keys[i].ki.wVk = (i == 0 || i == 3) ? VK_CONTROL : 'N';
        keys[i].ki.dwFlags = i >= 2 ? KEYEVENTF_KEYUP : 0;
    }
    require(SendInput(4, keys, sizeof(INPUT)) == 4, "Could not press Ctrl+N");
    waitFor([&] { return query(17) != 0; }, "Ctrl+N did not launch another instance");
    Process other;
    other.info.dwProcessId = DWORD(query(17));
    require(other.info.dwProcessId != process.info.dwProcessId, "Second window is not a new process");
    other.info.hProcess = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, other.info.dwProcessId);
    waitFor(
        [&] {
            EnumWindows(findWindow, reinterpret_cast<LPARAM>(&other));
            return other.window != nullptr;
        },
        "New window missing");
    waitFor([&] { return SendMessageW(childControl(other.window, kList), LVM_GETITEMCOUNT, 0, 0) == 6; },
            "New window did not reopen current image location");
    PostMessageW(other.window, WM_CLOSE, 0, 0);
    require(WaitForSingleObject(other.info.hProcess, 5000) == WAIT_OBJECT_0 && process.alive(),
            "Ctrl+N did not create an independent instance");
    // Close during playback, launch a fresh process with the same settings,
    // then verify both directions of the size toggle on real video frames.
    auto replay = root / L"Replay";
    std::filesystem::create_directories(replay);
    makeVideo(replay / L"A.mp4", false);
    makeVideo(replay / L"B.mp4", false);
    button(109);
    waitFor([&] { return count() == 17 && IsWindowVisible(list); }, "Video details did not reopen");
    openByEnter(process, path, list, replay, 2);
    key(list, VK_DOWN);
    waitFor([&] { return query(3) && query(8) && IsWindowVisible(surface); }, "Missing bottom player");
    waitFor([&] { return query(9) > 200; }, "Video did not start playing");
    for (int id : {108, 120, 125, 109}) {
        const auto position = query(9);
        button(id);
        waitFor([&] { return !query(14) && query(9) > position + 40; }, "Video stalled on tab change");
        require(query(3) && query(8) && IsWindowVisible(surface) && audioState(process) == 3,
                "Tab change lost the bottom video player");
        if (id == 125) captureWindow(process.window, L"ui-smoke-notepad-video.bmp");
    }
    button(108);
    waitFor([&] { return !query(14); }, "Audio path still loading");
    openByEnter(process, path, list, audio, kFixtureCount - 1);
    key(list, VK_DOWN);
    waitFor([&] { return !query(3) && !IsWindowVisible(surface) && audioMillis() > 125; },
            "Choosing an audio file did not replace the video");
    for (int id : {109, 120}) {
        const auto position = audioMillis();
        button(id);
        waitFor([&] { return !query(14) && audioMillis() > position + 40; }, "Tab change stopped audio");
        require(IsWindowVisible(play) && audioState(process) == 3, "Background audio controls missing");
    }
    key(list, VK_DOWN);
    waitFor([&] { return !IsWindowVisible(play) && audioState(process) != 3; }, "Image selection kept playing audio");
    button(109);
    waitFor([&] { return !query(14) && count() == 2; }, "Video path lost after playback handoff");
    key(list, VK_HOME);
    key(list, VK_DOWN);
    waitFor([&] { return query(3) && query(8) && IsWindowVisible(surface); }, "Could not return to video");
    require(!query(13), "A manual collapse did not survive mode and file changes");
    key(list, VK_SUBTRACT);
    waitFor([&] { return query(13); }, "Minus did not enlarge the bottom player");
    key(list, VK_OEM_PLUS);
    waitFor([&] { return !query(13); }, "Plus did not collapse the bottom player");
    clickControl(surface);
    GetClientRect(surface, &after);
    require(query(13) && after.bottom == customHeight, "Re-enlarging lost the remembered height");
    std::cout << "Saved locations, immediate search, settings, columns, MP4 grid, preview, focus pause and resize "
                 "anchors passed.\n";
    PostMessageW(process.window, WM_CLOSE, 0, 0);
    require(WaitForSingleObject(process.info.hProcess, 8000) == WAIT_OBJECT_0, "App did not exit cleanly");
    DWORD exitCode = 0;
    GetExitCodeProcess(process.info.hProcess, &exitCode);
    require(exitCode == 0, "App returned an error exit code");
    require(std::filesystem::is_regular_file(metadata), "Settings were not written to isolated AppData store");
    const std::string saved = readText(metadata);
    require(saved.find("ABSER 1") == 0, "Saved metadata format is invalid");
    require(saved.find("S videoSize 1 " + std::to_string(MulDiv(customHeight, 96, dpi)) + "\n") != std::string::npos,
            "Closing the player overwrote its saved size");
    require(saved.find("S saved ") != std::string::npos && saved.find("S recent ") != std::string::npos,
            "Saved or recent locations not persisted");
    require(saved.find("S previewMaxSize 400") != std::string::npos && saved.find("Favourites") != std::string::npos,
            "Player height or custom label missing from AppData");
    require(saved.find("S folder ") != std::string::npos, "Last folder was not remembered");
    require(saved.find("S col1 ") != std::string::npos, "Column width was not remembered");
    require(saved.find("S alignNameRight 1") != std::string::npos,
            "Modified heading click did not persist right alignment");
    require(saved.find("S ascending 0") != std::string::npos, "Header click did not reverse the filename sort");
    require(saved.find("C 1 ") != std::string::npos, "Red file category was not persisted");
    const auto volumeStart = saved.find("S volume ");
    require(volumeStart != std::string::npos, "Volume setting was not saved");
    std::istringstream volumeSetting(saved.substr(volumeStart + 9));
    float savedVolume = 0;
    volumeSetting >> savedVolume;
    require(savedVolume >= 0.71f && savedVolume <= 0.79f, "Clicked volume position was not persisted");
    Process restarted;
    command = L"\"" + executable.wstring() + L"\" --smoke-test-data \"" + metadata.wstring() + L"\"";
    require(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                           &startup, &restarted.info) != FALSE, "Could not restart Abser");
    waitFor([&] {
        EnumWindows(findWindow, reinterpret_cast<LPARAM>(&restarted));
        return restarted.window && SendMessageW(childControl(restarted.window, kList), LVM_GETITEMCOUNT, 0, 0) == 2;
    }, "Video location did not survive restart");
    require(locationsIn(metadata, "saved") == std::vector<std::string>{empty.u8string(), audio.u8string()},
            "Restart changed the order of the saved folders");
    HWND nextList = childControl(restarted.window, kList);
    HWND nextSurface = childControl(restarted.window, 113);
    focusControl(restarted.window, nextList);
    require(!IsWindowVisible(nextSurface) && audioState(restarted) != 3,
            "Restoring the selection started playback");
    const auto firstVideo = remoteRect(restarted, nextList, LVM_GETITEMRECT, 0);
    POINT firstTitle{MulDiv(90, dpi, 96), (firstVideo.top + firstVideo.bottom) / 2};
    ClientToScreen(nextList, &firstTitle);
    clickScreen(firstTitle);
    waitFor([&] { return IsWindowVisible(nextSurface); }, "No video after restarting Abser");
    GetClientRect(nextSurface, &after);
    require(SendMessageW(restarted.window, WM_APP + 5, 13, 0) && after.bottom == customHeight,
            "Fresh process did not restore the user's enlarged height");
    clickControl(nextSurface);
    key(nextList, VK_DOWN);
    waitFor([&] { return SendMessageW(nextList, LVM_GETNEXTITEM, -1, LVNI_SELECTED) == 1 && IsWindowVisible(nextSurface); },
            "Could not play the next file after restarting");
    require(!SendMessageW(restarted.window, WM_APP + 5, 13, 0), "Manual collapse was forgotten on the next file");
    SendMessageW(childControl(restarted.window, 125), BM_CLICK, 0, 0);
    require(controlText(childControl(restarted.window, 128)) == sampleNote, "Note lost on restart");
    SendMessageW(childControl(restarted.window, 127), BM_CLICK, 0, 0);
    require(controlText(childControl(restarted.window, 127)) == L"Undo", "Missing Undo before close");
    PostMessageW(restarted.window, WM_CLOSE, 0, 0);
    require(WaitForSingleObject(restarted.info.hProcess, 8000) == WAIT_OBJECT_0 &&
                readText(metadata).find("S videoSize 0 " + std::to_string(MulDiv(customHeight, 96, dpi)) + "\n") != std::string::npos,
            "Normal size or the previous enlarged height was lost on exit");
    Process cleared;
    command = L"\"" + executable.wstring() + L"\" --smoke-test-data \"" + metadata.wstring() + L"\"";
    require(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                           &startup, &cleared.info) != FALSE, "Could not restart after Clear");
    waitFor([&] {
        EnumWindows(findWindow, reinterpret_cast<LPARAM>(&cleared));
        return cleared.window && IsWindowVisible(cleared.window);
    }, "Window missing after Clear");
    require(IsWindowVisible(childControl(cleared.window, 128)), "Restart did not reopen Notepad");
    require(controlText(childControl(cleared.window, 128)).empty() &&
            !IsWindowEnabled(childControl(cleared.window, 127)) &&
            controlText(childControl(cleared.window, 127)) == L"Clear", "Undo survived closing Abser");
    PostMessageW(cleared.window, WM_CLOSE, 0, 0);
    require(WaitForSingleObject(cleared.info.hProcess, 8000) == WAIT_OBJECT_0, "Final restart failed to close");
    for (const auto& file : std::filesystem::directory_iterator(audio))
        require(file.path().extension() == L".wav", "App wrote metadata into the audio folder");
    std::cout << "UI smoke passed: Unicode paths, Enter, selection, empty folder, filters, category menu, compact path, waveform capture, click-volume, slim scrolling, native file drag, sorting, resizing, persistence, clean exit.\n";
    return 0;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT initialized = OleInitialize(nullptr);
    if (FAILED(initialized)) { std::cerr << "Could not initialize native drop test.\n"; return 1; }
    int result = 1;
    try {
        const bool shutdown = argc == 3 && std::wstring(argv[2]) == L"--shutdown";
        const bool views = argc == 3 && std::wstring(argv[2]) == L"--views";
        require(argc == 2 || shutdown || views, "Usage: abser_ui_smoke.exe <Abser.exe> [--shutdown|--views]");
        const auto executable = std::filesystem::absolute(argv[1]);
        result = shutdown ? testShutdown(executable) : views ? testViews(executable) : run(executable);
    } catch (const std::exception& error) {
        std::cerr << "UI smoke failed: " << error.what() << '\n';
    }
    OleUninitialize(); return result;
}
