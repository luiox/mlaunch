#include "shell_services.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <ShObjIdl.h>
#include <ShlObj.h>
#include <Shlwapi.h>
#include <shellapi.h>
#include <commdlg.h>
#include <cderr.h>
#include <atlbase.h>

#include <utility>
#include <vector>

#include "utils/string_util.h"

namespace core {

bool ShellLaunchExecutor::Launch(const std::string& target_path, const std::string& arguments,
                                 const std::string& working_dir, std::string* error) {
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"open";

    std::wstring target_w = launcher::util::Utf8ToWide(target_path);
    std::wstring args_w = launcher::util::Utf8ToWide(arguments);
    std::wstring workdir_w = launcher::util::Utf8ToWide(working_dir);
    sei.lpFile = target_w.c_str();
    sei.lpParameters = args_w.empty() ? nullptr : args_w.c_str();
    sei.lpDirectory = workdir_w.empty() ? nullptr : workdir_w.c_str();
    sei.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&sei)) {
        if (error != nullptr) {
            *error = "launch failed";
        }
        return false;
    }

    if (sei.hProcess) {
        CloseHandle(sei.hProcess);
    }
    return true;
}

std::optional<std::pair<std::string, std::string>> ShellShortcutResolver::Resolve(const std::string& shortcut_path) {
    CComPtr<IShellLinkW> shell_link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&shell_link)))) {
        return std::nullopt;
    }

    CComPtr<IPersistFile> persist_file;
    if (FAILED(shell_link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&persist_file)))) {
        return std::nullopt;
    }

    std::wstring link_w = launcher::util::Utf8ToWide(shortcut_path);
    if (FAILED(persist_file->Load(link_w.c_str(), STGM_READ))) {
        return std::nullopt;
    }

    wchar_t target[MAX_PATH] = {0};
    wchar_t args[2048] = {0};
    WIN32_FIND_DATAW fd{};

    if (FAILED(shell_link->GetPath(target, MAX_PATH, &fd, SLGP_RAWPATH))) {
        return std::nullopt;
    }
    shell_link->GetArguments(args, 2048);

    std::wstring target_w(target);
    if (target_w.empty()) {
        return std::nullopt;
    }

    return std::make_pair(launcher::util::WideToUtf8(target_w), launcher::util::WideToUtf8(args));
}

std::wstring PickFolderPath(HWND owner_window) {
    const auto legacy_picker = [owner_window]() -> std::wstring {
        BROWSEINFOW browse{};
        browse.hwndOwner = owner_window;
        browse.lpszTitle = L"\u9009\u62e9\u6587\u4ef6\u5939";
        browse.ulFlags = BIF_RETURNONLYFSDIRS;
        PIDLIST_ABSOLUTE selected = SHBrowseForFolderW(&browse);
        if (selected == nullptr) {
            return {};
        }
        wchar_t path[MAX_PATH] = {};
        const bool resolved = SHGetPathFromIDListW(selected, path) != FALSE;
        CoTaskMemFree(selected);
        return resolved ? std::wstring(path) : std::wstring();
    };
    const auto cancelled = [](HRESULT result) {
        return result == HRESULT_FROM_WIN32(ERROR_CANCELLED) || result == E_ABORT;
    };

    CComPtr<IFileDialog> dialog;
    HRESULT result = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileDialog,
                                      reinterpret_cast<void**>(&dialog));
    if (FAILED(result) || dialog == nullptr) {
        return legacy_picker();
    }
    DWORD options = 0;
    if (FAILED(dialog->GetOptions(&options)) ||
        FAILED(dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM))) {
        return legacy_picker();
    }
    result = dialog->Show(owner_window);
    if (cancelled(result)) {
        return {};
    }
    if (FAILED(result)) {
        return legacy_picker();
    }
    CComPtr<IShellItem> chosen;
    result = dialog->GetResult(&chosen);
    if (cancelled(result)) {
        return {};
    }
    if (FAILED(result) || chosen == nullptr) {
        return legacy_picker();
    }
    PWSTR path = nullptr;
    result = chosen->GetDisplayName(SIGDN_FILESYSPATH, &path);
    std::wstring out;
    if (SUCCEEDED(result) && path != nullptr) {
        out = path;
    }
    CoTaskMemFree(path);
    if (cancelled(result)) {
        return {};
    }
    if (FAILED(result) || out.empty()) {
        return legacy_picker();
    }
    return out;
}

std::wstring PickOpenPath(HWND owner_window, const wchar_t* filter) {
    // Match the editable launch fields; include a slot for the terminating null.
    std::vector<wchar_t> file_path(32767, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner_window;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file_path.data();
    ofn.nMaxFile = static_cast<DWORD>(file_path.size());
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn)) {
        if (::CommDlgExtendedError() == FNERR_BUFFERTOOSMALL) {
            ::MessageBoxW(owner_window, L"所选路径过长，无法填入编辑框。", L"MLaunch", MB_OK | MB_ICONWARNING);
        }
        return {};
    }
    return file_path.data();
}

} // namespace core
