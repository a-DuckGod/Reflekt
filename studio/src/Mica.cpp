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

bool enableMica(QWindow* window, bool dark) {
    if (!window || windowsBuild() < 22621) return false;
    HWND hwnd = reinterpret_cast<HWND>(window->winId());
    setDarkTitleBar(window, dark);
    int type = kBackdropMainWindow;
    if (FAILED(DwmSetWindowAttribute(hwnd, kDwmaSystemBackdropType, &type, sizeof type))) return false;
    MARGINS m{-1, -1, -1, -1};  // let the backdrop show through the whole client area
    return SUCCEEDED(DwmExtendFrameIntoClientArea(hwnd, &m));
}

}  // namespace studio
