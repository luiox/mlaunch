#include "dpi_helper.h"
#include "window_layout.h"
#include <dwmapi.h>

namespace appui {
namespace {
HMODULE LoadSystemModule(const wchar_t* name) {
    wchar_t path[MAX_PATH]{};
    const UINT len = ::GetSystemDirectoryW(path, MAX_PATH);
    if (!len || len >= MAX_PATH || wcscat_s(path, name)) return nullptr;
    return ::LoadLibraryW(path);
}
HMODULE Shcore() {
    static HMODULE module = LoadSystemModule(L"\\shcore.dll");
    return module;
}
} // namespace

void EnableWindowShadow(HWND hwnd) {
    // Keep WS_THICKFRAME and let DWM own the shadow. No extra layered window
    // to resize/repaint while dragging, resizing or moving to another monitor.
    static HMODULE dwm = LoadSystemModule(L"\\dwmapi.dll");
    if (!dwm) return;
    static const auto set = reinterpret_cast<decltype(&DwmSetWindowAttribute)>(
        ::GetProcAddress(dwm, "DwmSetWindowAttribute"));
    static const auto extend = reinterpret_cast<decltype(&DwmExtendFrameIntoClientArea)>(
        ::GetProcAddress(dwm, "DwmExtendFrameIntoClientArea"));
    if (!set || !extend) return;
    const DWMNCRENDERINGPOLICY policy = DWMNCRP_ENABLED;
    const MARGINS edge{1, 1, 1, 1};
    if (SUCCEEDED(set(hwnd, DWMWA_NCRENDERING_POLICY, &policy, sizeof(policy)))) extend(hwnd, &edge);
}

void EnableDpiAwareness() {
    const HMODULE user = ::GetModuleHandleW(L"user32.dll");
    using SetContext = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    const auto set_context = reinterpret_cast<SetContext>(::GetProcAddress(user, "SetProcessDpiAwarenessContext"));
    if (set_context && set_context(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) return;
    if (auto module = Shcore()) {
        using SetAwareness = HRESULT(WINAPI*)(int);
        const auto set = reinterpret_cast<SetAwareness>(::GetProcAddress(module, "SetProcessDpiAwareness"));
        if (set && SUCCEEDED(set(2))) return;
    }
    using SetAware = BOOL(WINAPI*)();
    if (auto set = reinterpret_cast<SetAware>(::GetProcAddress(user, "SetProcessDPIAware"))) set();
}

UINT QueryMonitorDpi(HMONITOR monitor) {
    using GetDpi = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static const auto get = Shcore() ? reinterpret_cast<GetDpi>(::GetProcAddress(Shcore(), "GetDpiForMonitor")) : nullptr;
    UINT x = 0, y = 0;
    if (get && monitor && SUCCEEDED(get(monitor, 0, &x, &y)) && x) return x;
    HDC dc = ::GetDC(nullptr);
    if (!dc) return 96;
    const int dpi = ::GetDeviceCaps(dc, LOGPIXELSX);
    ::ReleaseDC(nullptr, dc);
    return dpi > 0 ? dpi : 96;
}

UINT QueryWindowDpi(HWND hwnd) {
    using GetDpi = UINT(WINAPI*)(HWND);
    static const auto get = reinterpret_cast<GetDpi>(::GetProcAddress(::GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    const UINT dpi = get && hwnd ? get(hwnd) : 0;
    return dpi ? dpi : QueryMonitorDpi(::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST));
}

MONITORINFO MonitorInfo(HMONITOR monitor) {
    MONITORINFO info{sizeof(info)};
    if (!monitor || !::GetMonitorInfoW(monitor, &info)) {
        info.rcMonitor = {0, 0, ::GetSystemMetrics(SM_CXSCREEN), ::GetSystemMetrics(SM_CYSCREEN)};
        info.rcWork = info.rcMonitor;
        ::SystemParametersInfoW(SPI_GETWORKAREA, 0, &info.rcWork, 0);
    }
    return info;
}

void SetPaintManagerDpi(DuiLib::CPaintManagerUI& pm, UINT dpi) {
    if (!dpi || pm.GetDPIObj()->GetDPI() == dpi) return;
    pm.GetDPIObj()->SetScale(dpi);
    if (pm.GetRoot()) {
        pm.ResetDPIAssets();
        pm.GetRoot()->NeedUpdate();
        pm.Invalidate();
    }
}

void PlaceDialog(HWND hwnd, HWND owner, UINT dpi, int width, int height, const RECT* suggested) {
    const HMONITOR monitor = suggested ? ::MonitorFromRect(suggested, MONITOR_DEFAULTTONEAREST)
        : ::MonitorFromWindow(owner ? owner : hwnd, MONITOR_DEFAULTTONEAREST);
    const RECT work = MonitorInfo(monitor).rcWork;
    RECT anchor{};
    if (!owner || ::IsIconic(owner) || !::GetWindowRect(owner, &anchor)) anchor = work;
    width = ::MulDiv(width, dpi, 96);
    height = ::MulDiv(height, dpi, 96);
    const int x = suggested ? suggested->left : anchor.left + (anchor.right - anchor.left - width) / 2;
    const int y = suggested ? suggested->top : anchor.top + (anchor.bottom - anchor.top - height) / 2;
    const auto r = FitWindow(work, x, y, width, height);
    ::SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

void RevealControl(DuiLib::CContainerUI* container, DuiLib::CControlUI* control) {
    if (!container || !control) return;
    RECT viewport = container->GetPos();
    if (auto* bar = container->GetVerticalScrollBar(); bar && bar->IsVisible()) viewport.right -= bar->GetFixedWidth();
    if (auto* bar = container->GetHorizontalScrollBar(); bar && bar->IsVisible()) viewport.bottom -= bar->GetFixedHeight();
    const RECT item = control->GetPos();
    auto scroll = container->GetScrollPos();
    if (item.top < viewport.top) scroll.cy += item.top - viewport.top;
    else if (item.bottom > viewport.bottom) scroll.cy += item.bottom - viewport.bottom;
    if (item.left < viewport.left) scroll.cx += item.left - viewport.left;
    else if (item.right > viewport.right) scroll.cx += item.right - viewport.right;
    container->SetScrollPos(scroll);
}
} // namespace appui
