#pragma once

#include <Windows.h>

// Lives on the window's UI thread; Shell owns neither this object nor the icon handle.
class LauncherTray {
public:
    enum class Action { None, Show, Settings, Exit };
    bool Sync(HWND owner, bool enabled);
    void Remove();
    bool HandleMessage(UINT message, WPARAM wparam, LPARAM lparam, Action* action);
    bool IsAvailable() const { return available_; }

private:
    HWND owner_ = nullptr;
    UINT taskbar_created_ = 0;
    bool enabled_ = false;
    bool available_ = false;
};
