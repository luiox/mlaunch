#pragma once
#include <UIlib.h>

namespace appui {
void EnableDpiAwareness();
void EnableWindowShadow(HWND hwnd);
UINT QueryMonitorDpi(HMONITOR monitor);
UINT QueryWindowDpi(HWND hwnd);
MONITORINFO MonitorInfo(HMONITOR monitor);
// DuiLib 的 SetDPI 还会改变窗口尺寸。窗口几何统一由宿主管理，避免二次缩放。
void SetPaintManagerDpi(DuiLib::CPaintManagerUI& pm, UINT dpi);
void PlaceDialog(HWND hwnd, HWND owner, UINT dpi, int width, int height, const RECT* suggested = nullptr);
void RevealControl(DuiLib::CContainerUI* container, DuiLib::CControlUI* control);
} // namespace appui
