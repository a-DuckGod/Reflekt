#include "Mica.h"

#include <QWindow>

#include <windows.h>
#include <dwmapi.h>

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

bool enableMica(QWindow* window, bool dark) {
    if (!window || windowsBuild() < 22621) return false;
    HWND hwnd = reinterpret_cast<HWND>(window->winId());
    setDarkTitleBar(window, dark);
    int type = kBackdropMainWindow;
    if (FAILED(DwmSetWindowAttribute(hwnd, kDwmaSystemBackdropType, &type, sizeof type))) return false;
    // Mica on the title bar only. Extending it into the client area doesn't composite
    // with Qt Quick's Direct3D swap chain (content showed black, then white), so the
    // window content uses solid theme colours.
    return true;
}

}  // namespace studio
