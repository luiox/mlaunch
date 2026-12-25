#pragma once

#include <UIlib.h>

namespace appui {

/** Focus the requested control without closing or selecting another native child. */
HWND FocusNativeEdit(DuiLib::CEditUI* input);

/** Also install Tab / Ctrl+A handling for editors created by a mouse click. */
void InstallEditKeys(const DuiLib::TNotifyUI& msg);

/** @brief Message posted to the dialog when the subclassed EDIT sees VK_TAB. */
constexpr UINT kCycleFocusMsg = WM_APP + 0x1C;

} // namespace appui
