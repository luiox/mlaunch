#pragma once

#include <string_view>

namespace appui {
// Keep the drop target visible while selecting files, not just once a drag
// has begun. This also covers multi-selection and keyboard switching.
inline bool HideAfterFocusLoss(std::wstring_view window_class, bool mouse_pressed) {
    return !mouse_pressed && !window_class.empty() && window_class != L"CabinetWClass" &&
           window_class != L"ExploreWClass" && window_class != L"Progman" && window_class != L"WorkerW";
}

inline bool ShouldCloseToTray(bool close_to_tray, bool explicit_exit) {
    return close_to_tray && !explicit_exit;
}

// Neither a successful launch nor a close should leave a hidden window
// accessible only by hotkey when the user explicitly asked for the tray.
template <class EnsureTray>
bool CanHideToTray(bool to_tray, EnsureTray ensure_tray) {
    return to_tray && ensure_tray();
}
} // namespace appui
