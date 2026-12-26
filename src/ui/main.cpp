#include <windows.h>
#include <UIlib.h>
#include <cstdio>
#include <filesystem>

#include "app_window.h"
#include "app_window_internal.h"
#include "user_mutex.h"
#include "dpi_helper.h"

using namespace DuiLib;

namespace {

enum class Startup { Primary, Secondary, Activate, ActivateLegacy, Error };

// Keep both markers alive until process exit, even in multi-instance mode. Re-enabling
// the setting then protects all running copies without closing any of their windows.
Startup ClaimInstance() {
    core::ProfileLock lock;
    if (!lock.Acquired(nullptr)) return Startup::Error;
    const auto name = core::UserMutexPrefix() + L"SingleInstance";
    const auto marker = ::CreateMutexW(nullptr, FALSE, name.c_str());
    const bool running = ::GetLastError() == ERROR_ALREADY_EXISTS;
    if (!marker) return Startup::Error;
    const auto local = ::CreateMutexW(nullptr, FALSE, L"Local\\mlaunch.SingleInstance");
    const bool in_session = ::GetLastError() == ERROR_ALREADY_EXISTS;
    if (!local) return Startup::Error;
    if (!running && !in_session) return Startup::Primary;
    // Older versions cannot detect conflicting writes. Never allow a second writer with them.
    if (!running) return Startup::ActivateLegacy;
    if (!core::LauncherBackend::SingleInstanceEnabled(appwin::GetAppBaseDir())) return Startup::Secondary;
    return Startup::Activate;
}

bool ActivateInstance(bool legacy) {
    // A concurrent first launch may still be loading its data. Never wait on its UI thread.
    for (int i = 0; i < 80; ++i) {
        if (const auto hwnd = ::FindWindowW(L"NAssistantMainFrame", nullptr)) {
            DWORD pid = 0;
            ::GetWindowThreadProcessId(hwnd, &pid);
            if (pid) ::AllowSetForegroundWindow(pid);
            if (!legacy) return ::PostMessageW(hwnd, launcher::constants::kActivateInstanceMsg, 0, 0) != FALSE;
            ::ShowWindowAsync(hwnd, ::IsIconic(hwnd) ? SW_RESTORE : SW_SHOW);
            ::SetForegroundWindow(hwnd);
            return true;
        }
        ::Sleep(25);
    }
    return false;
}

// 控制台输出仅 Debug 构建启用（xmake debug 模式定义 MLAUNCH_DEV_CONSOLE）；
// Release 以 GUI 程序运行，不能弹出控制台窗口。
#ifdef MLAUNCH_DEV_CONSOLE
void SetupConsoleOutput() {
    if (!::AttachConsole(ATTACH_PARENT_PROCESS)) {
        ::AllocConsole();
    }

    FILE* out_stream = nullptr;
    FILE* err_stream = nullptr;
    freopen_s(&out_stream, "CONOUT$", "w", stdout);
    freopen_s(&err_stream, "CONOUT$", "w", stderr);
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
}
#endif

} // namespace

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int) {
    appui::EnableDpiAwareness();

#ifdef MLAUNCH_DEV_CONSOLE
    SetupConsoleOutput();
#endif

    // DuiLib 的 SetCurrentPath 会把进程 CWD 改成 exe 目录，
    // 旧版 Poner 数据发现依赖启动目录，必须先在这里捕获。
    const std::filesystem::path legacy_root = std::filesystem::current_path();

    HRESULT hr = CoInitialize(nullptr);
    if (FAILED(hr)) {
        return 1;
    }

    CPaintManagerUI::SetInstance(hInstance);
    CPaintManagerUI::SetCurrentPath(CPaintManagerUI::GetInstancePath());
    CPaintManagerUI::SetResourcePath(CPaintManagerUI::GetInstancePath());

    const auto startup = ClaimInstance();
    if (startup == Startup::Error || startup == Startup::Activate || startup == Startup::ActivateLegacy) {
        const bool failed = startup == Startup::Error || !ActivateInstance(startup == Startup::ActivateLegacy);
        if (failed) {
            ::MessageBoxW(nullptr, startup == Startup::Error
                ? L"无法检查启动器运行状态。请检查权限后重试。"
                : L"启动器正在启动或已在其他登录会话中运行，无法在此桌面唤出。",
                L"mlaunch", MB_ICONINFORMATION | MB_OK);
        }
        CoUninitialize();
        return failed ? 1 : 0;
    }
    AppWindow* frame = new AppWindow(legacy_root, startup == Startup::Secondary);
    if (frame == nullptr) {
        CoUninitialize();
        return 1;
    }

    // Never sync autorun or register shortcuts from defaults after a failed load.
    if (!frame->LoadBackendData()) {
        delete frame;
        CoUninitialize();
        return 2;
    }
    HWND hwnd = frame->Create(nullptr, _T("Poner"), UI_WNDSTYLE_FRAME | WS_SIZEBOX, WS_EX_WINDOWEDGE);
    if (hwnd == nullptr) {
        delete frame;
        CoUninitialize();
        return 2;
    }

    // 恢复窗口位置后再按所在显示器对齐字体和布局。
    frame->AlignDpi();

    if (!frame->HasRestoredWindowPlacement()) {
        // 无已保存布局时使用设置里的默认窗口宽高。
        frame->ApplyDefaultWindowSize();
    }
    if (frame->ShouldStartHidden()) {
        // 启动隐藏模式：不显示主窗（热键唤出）；仍走一次布局避免首次唤出错位。
        ::ShowWindow(hwnd, SW_HIDE);
    } else {
        ::ShowWindow(hwnd, frame->ShouldStartMaximized() ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    }
    ::UpdateWindow(hwnd);

    DuiLibPaintManagerUI::MessageLoop();
    CoUninitialize();
    return 0;
}
