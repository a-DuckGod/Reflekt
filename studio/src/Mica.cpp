#include "Mica.h"

#include <QWindow>

#include <windows.h>
#include <dwmapi.h>
#include <psapi.h>

namespace studio {

namespace {
constexpr DWORD kDwmaUseImmersiveDarkMode = 20;  // DWMWA_USE_IMMERSIVE_DARK_MODE
constexpr DWORD kDwmaSystemBackdropType = 38;    // DWMWA_SYSTEMBACKDROP_TYPE (Windows 11 22H2+)
constexpr int kBackdropMainWindow = 2;           // DWMSBT_MAINWINDOW = Mica

DWORD windowsBuild() {
    using Fn = LONG(WINAPI*)(OSVERSIONINFOEXW*);
    OSVERSIONINFOEXW vi{sizeof vi};
    if (auto fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"))) fn(&vi);
    return vi.dwBuildNumber;
}
}  // namespace

void setDarkTitleBar(QWindow* window, bool dark) {
    if (!window) return;
    BOOL v = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(reinterpret_cast<HWND>(window->winId()), kDwmaUseImmersiveDarkMode, &v, sizeof v);
}

void allowOtherProcessToComeForward() { AllowSetForegroundWindow(ASFW_ANY); }

void bringToFront(QWindow* window) {
    if (!window) return;
    HWND hwnd = reinterpret_cast<HWND>(window->winId());
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    else ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);  // allowed because the sender called AllowSetForegroundWindow
    window->requestActivate();
}

bool micaSupported() { return windowsBuild() >= 22621; }

void prepareFramelessWindow(QWindow* window) {
    if (!window) return;
    HWND hwnd = reinterpret_cast<HWND>(window->winId());
    // A frameless (WS_POPUP) window loses the minimise/maximise styles, and with them the
    // taskbar click that minimises, Win+Down, and the minimise/restore animations. They draw
    // nothing on a window without a caption, so they come back.
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR want = style | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
    if (want == style) return;  // already prepared
    SetWindowLongPtrW(hwnd, GWL_STYLE, want);
    // Windows 11 rounds framed windows itself; a frameless one has to ask (no-op before 22000).
    constexpr DWORD kDwmaWindowCornerPreference = 33;  // DWMWA_WINDOW_CORNER_PREFERENCE
    int round = 2;                                     // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, kDwmaWindowCornerPreference, &round, sizeof round);
    // The system shadow and hairline border need the frame extended into the client area at
    // least a little. Mica extends it over everything; without Mica one pixel at the top is
    // enough, and the title bar covers it.
    if (!micaSupported()) {
        const MARGINS top{0, 0, 1, 0};
        DwmExtendFrameIntoClientArea(hwnd, &top);
    }
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

bool enableMica(QWindow* window, bool dark) {
    if (!window || !micaSupported()) return false;
    HWND hwnd = reinterpret_cast<HWND>(window->winId());
    setDarkTitleBar(window, dark);
    // The backdrop is drawn behind the frame; a frame that covers the whole client area
    // puts it behind the content too. It shows wherever the content is transparent, which
    // takes a swap chain with an alpha channel: without one the client area came out
    // black, then white (the first attempt at this).
    const MARGINS whole{-1, -1, -1, -1};
    if (FAILED(DwmExtendFrameIntoClientArea(hwnd, &whole))) return false;
    int type = kBackdropMainWindow;
    if (FAILED(DwmSetWindowAttribute(hwnd, kDwmaSystemBackdropType, &type, sizeof type))) return false;
    return true;
}

double msSinceProcessStart() {
    FILETIME created, e, k, u, now;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &e, &k, &u)) return 0;
    GetSystemTimeAsFileTime(&now);
    auto ticks = [](FILETIME f) { return ((unsigned long long)f.dwHighDateTime << 32) | f.dwLowDateTime; };
    return (double)(ticks(now) - ticks(created)) / 1e4;
}

static PROCESS_MEMORY_COUNTERS_EX memoryCounters() {
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof pmc;
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof pmc);
    return pmc;
}
double privateMemoryMb() { return (double)memoryCounters().PrivateUsage / 1048576.0; }
double workingSetMb() { return (double)memoryCounters().WorkingSetSize / 1048576.0; }

}  // namespace studio
