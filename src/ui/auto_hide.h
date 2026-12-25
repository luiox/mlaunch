#pragma once

#include <string_view>

namespace appui {
// Keep the drop target visible while selecting files, not just once a drag
// has begun. This also covers multi-selection and keyboard switching.
inline bool HideAfterFocusLoss(std::wstring_view window_class, bool mouse_pressed) {
    return !mouse_pressed && !window_class.empty() && window_class != L"CabinetWClass" &&
           window_class != L"ExploreWClass" && window_class != L"Progman" && window_class != L"WorkerW";
}

enum class CloseAction { Exit, Tray, Taskbar };

// An explicit Exit must not create a temporary icon or consult the hotkey.
template <class EnsureTray>
CloseAction ResolveClose(bool close_to_tray, bool explicit_exit, EnsureTray ensure_tray) {
    if (explicit_exit || !close_to_tray) return CloseAction::Exit;
    return ensure_tray() ? CloseAction::Tray : CloseAction::Taskbar;
}
} // namespace appui
