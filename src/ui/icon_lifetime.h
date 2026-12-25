#pragma once

#include <cstdint>
#include <optional>

namespace appui {
// The shell worker publishes this together with the HICON under the request lock.
// A timestamp of zero is valid at startup and after GetTickCount wraps.
class IconLifetime {
public:
    void Complete(std::uint32_t now) { completed_ = now; }
    bool Done() const { return completed_.has_value(); }
    bool Reusable(std::uint32_t now) const {
        return !completed_ || now - *completed_ < 30000u;
    }

private:
    std::optional<std::uint32_t> completed_;
};
} // namespace appui
