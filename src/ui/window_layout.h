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

inline int PanelWidth(int preferred, int client_width) {
    using namespace launcher::constants::layout;
    const int maximum = std::clamp(client_width - kMinItemsPanelWidth - 3,
                                   kMinGroupPanelWidth, kMaxGroupPanelWidth);
    return std::clamp(preferred, kMinGroupPanelWidth, maximum);
}
} // namespace appui
