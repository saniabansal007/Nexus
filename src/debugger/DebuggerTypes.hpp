#pragma once

#include <cstdint>
#include <string>

namespace forge::debugger {

/// Represents a source-level breakpoint location.
struct BreakpointSpec {
    std::string filePath;
    std::uint32_t line{1};
    bool enabled{true};
};

[[nodiscard]] std::string moduleVersion() noexcept;

} // namespace forge::debugger
