#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <filesystem>
#include <string>
#include <vector>
#include "utils/string_util.h"

namespace core::portable_path {

// 数据字段为 UTF-8；Windows 路径和环境变量始终通过宽字符 API 处理。
inline std::string Expand(const std::string& text, const std::filesystem::path& app_dir) {
    if (text.find('%') == std::string::npos) return text;
    std::string result;
    const std::string app = app_dir.u8string();
    const std::string root = app_dir.root_path().u8string();
    auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c; };
    for (std::size_t i = 0; i < text.size();) {
        if (!app.empty() && i + 4 <= text.size() && text[i] == '%' && text[i + 3] == '%') {
            const char a = lower(text[i + 1]), b = lower(text[i + 2]);
            const bool app_token = (a == 'p' && b == 'r') || (a == 'r' && b == 'p');
            const bool root_token = (a == 'c' && b == 'r') || (a == 'r' && b == 'r');
            if (app_token || (root_token && !root.empty())) {
                const auto& value = app_token ? app : root;
                result += value;
                i += 4;
                if (!value.empty() && (value.back() == '\\' || value.back() == '/') &&
                    i < text.size() && (text[i] == '\\' || text[i] == '/')) ++i;
                continue;
            }
        }
        result += text[i++];
    }
    if (result.find('%') == std::string::npos) return result;
    const std::wstring wide = launcher::util::Utf8ToWide(result);
    const DWORD size = ::ExpandEnvironmentStringsW(wide.c_str(), nullptr, 0);
    if (!size) return result;
    std::vector<wchar_t> buffer(size);
    const DWORD written = ::ExpandEnvironmentStringsW(wide.c_str(), buffer.data(), size);
    if (!written || written > size) return result;
    return launcher::util::WideToUtf8(buffer.data());
}

inline std::filesystem::path ExecutableDirectory() {
    std::vector<wchar_t> buffer(32768);
    const DWORD length = ::GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (!length || length >= buffer.size()) return {};
    return std::filesystem::path(std::wstring(buffer.data(), length)).parent_path();
}

} // namespace core::portable_path
