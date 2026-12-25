#pragma once

// Shared by settings validation, persistence and Win32 layout. All values
// are logical pixels at 96 DPI, not physical monitor coordinates.
namespace launcher::constants::layout {
constexpr int kMinWindowWidth = 220;
constexpr int kMaxWindowWidth = 3840;
constexpr int kMinWindowHeight = 220;
constexpr int kMaxWindowHeight = 2160;
constexpr int kMinGroupPanelWidth = 56;
constexpr int kMaxGroupPanelWidth = 600;
} // namespace launcher::constants::layout
