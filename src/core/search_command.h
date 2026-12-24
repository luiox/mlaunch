#pragma once
#include <initializer_list>
#include <string>

namespace core::search_command {
enum class Kind { None, Web, Run, Shell, Cmd, Settings, Shutdown, Reboot, Logoff, Screenoff };
struct Parsed {
    Kind kind = Kind::None;
    int engine = 0;
    std::string keyword, target, arguments, command;
};
inline bool Space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
inline std::string Trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && Space(s[a])) ++a;
    while (b > a && Space(s[b - 1])) --b;
    return s.substr(a, b - a);
}
inline std::string Lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}
inline bool IsToken(const std::string& s, const std::string& prefix) {
    return s.compare(0, prefix.size(), prefix) == 0 &&
           (s.size() == prefix.size() || Space(s[prefix.size()]));
}
inline Parsed Parse(const std::string& input, bool command_mode, int default_engine) {
    Parsed result;
    const auto text = Trim(input);
    if (text.empty()) return result;
    const auto lower = Lower(text);
    if (text[0] == ':' || text[0] == '/') {
        result.kind = Kind::Web;
        result.engine = default_engine >= 0 && default_engine <= 2 ? default_engine : 0;
        std::size_t start = 1;
        if (text[0] == ':') {
            if (IsToken(lower, ":bing")) { result.engine = 1; start = 5; }
            else if (IsToken(lower, ":b")) { result.engine = 0; start = 2; }
            else if (IsToken(lower, ":g")) { result.engine = 2; start = 2; }
        }
        result.keyword = Trim(text.substr(start));
        return result;
    }
    if (IsToken(lower, "baidu") && lower != "baidu") {
        result.kind = Kind::Web; result.engine = 0; result.keyword = Trim(text.substr(5)); return result;
    }
    if (!command_mode || text.find_first_of("\r\n") != std::string::npos || text.find('\0') != std::string::npos)
        return result;
    if (text[0] == '>') {
        result.command = Trim(text.substr(1));
        if (!result.command.empty()) result.kind = Kind::Shell;
        return result;
    }
    if (text[0] == '<') {
        const auto value = Trim(text.substr(1));
        if (value.empty()) return result;
        if (value[0] == '"') {
            const auto end = value.find('"', 1);
            if (end == std::string::npos || end == 1 || (end + 1 < value.size() && !Space(value[end + 1]))) return result;
            result.target = value.substr(1, end - 1);
            result.arguments = Trim(value.substr(end + 1));
        } else {
            const auto lower_value = Lower(value);
            std::size_t end = std::string::npos;
            for (const char* ext : {".exe", ".com", ".bat", ".cmd", ".lnk"}) {
                std::size_t at = 0;
                while ((at = lower_value.find(ext, at)) != std::string::npos) {
                    const auto candidate = at + 4;
                    if (candidate == value.size() || Space(value[candidate])) {
                        if (end == std::string::npos || candidate < end) end = candidate;
                        break;
                    }
                    ++at;
                }
            }
            result.target = end == std::string::npos ? value : value.substr(0, end);
            result.arguments = end == std::string::npos ? "" : Trim(value.substr(end));
            if (result.target.find('"') != std::string::npos) return Parsed{};
        }
        result.kind = Kind::Run;
        return result;
    }
    if (lower == "cmd") result.kind = Kind::Cmd;
    else if (lower == "setting" || lower == "settings") result.kind = Kind::Settings;
    else if (lower == "shutdown") result.kind = Kind::Shutdown;
    else if (lower == "reboot") result.kind = Kind::Reboot;
    else if (lower == "logoff") result.kind = Kind::Logoff;
    else if (lower == "screenoff") result.kind = Kind::Screenoff;
    return result;
}
inline std::string Encode(const std::string& input) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : input) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') out += static_cast<char>(c);
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    }
    return out;
}
inline std::string Url(const Parsed& parsed) {
    const char* base = parsed.engine == 1 ? "https://www.bing.com/search?q=" :
                       parsed.engine == 2 ? "https://www.google.com/search?q=" : "https://www.baidu.com/s?wd=";
    return std::string(base) + Encode(parsed.keyword);
}
} // namespace core::search_command
