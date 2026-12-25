#pragma once
#include <algorithm>
#include "constants.h"

namespace appui {
// rcWork 及目标坐标均为带符号的虚拟桌面物理像素，不能缩放显示器原点。
inline RECT FitWindow(RECT work, int x, int y, int width, int height, bool center = false) {
    width = std::clamp(width, 1, (std::max)(1, int(work.right - work.left)));
    height = std::clamp(height, 1, (std::max)(1, int(work.bottom - work.top)));
    if (center) {
        x = work.left + (work.right - work.left - width) / 2;
        y = work.top + (work.bottom - work.top - height) / 2;
    }
    x = std::clamp<int>(x, work.left, work.right - width);
    y = std::clamp<int>(y, work.top, work.bottom - height);
    return {x, y, x + width, y + height};
}

// Only translate near an edge. Do not clamp a window that is crossing monitors.
inline RECT SnapWindow(RECT r, RECT work, int threshold) {
    const auto offset = [threshold](LONG first, LONG last) {
        const LONG delta = std::abs(first) <= std::abs(last) ? first : last;
        return std::abs(delta) <= threshold ? delta : 0L;
    };
    const LONG dx = offset(work.left - r.left, work.right - r.right);
    const LONG dy = offset(work.top - r.top, work.bottom - r.bottom);
    return {r.left + dx, r.top + dy, r.right + dx, r.bottom + dy};
}

// Keep the item editor compact; settings has its own preferred size.
inline int PopupWidth(int owner_width) {
    return owner_width > 0 ? std::clamp(owner_width, 320, 432) : 432;
}

// The settings body excludes the fixed caption/footer. Allow 112 for the
// sidebar, enough room for form labels and six 40-unit navigation targets.
inline bool UseSettingsSidebar(int width, int height, int dpi) {
    return width >= ::MulDiv(464, dpi, 96) && height >= ::MulDiv(240, dpi, 96);
}

inline int PanelWidth(int preferred, int client_width) {
    using namespace launcher::constants::layout;
    const int maximum = std::clamp(client_width - kMinItemsPanelWidth - kSplitterWidth,
                                   kMinGroupPanelWidth, kMaxGroupPanelWidth);
    return std::clamp(preferred, kMinGroupPanelWidth, maximum);
}
} // namespace appui
