#pragma once

#include <string_view>

namespace appui {
// Keep the drop target visible while selecting files, not just once a drag
// has begun. This also covers multi-selection and keyboard switching.
inline bool HideAfterFocusLoss(std::wstring_view window_class, bool mouse_pressed) {
    return !mouse_pressed && !window_class.empty() && window_class != L"CabinetWClass" &&
           window_class != L"ExploreWClass" && window_class != L"Progman" && window_class != L"WorkerW";
}
} // namespace appui
