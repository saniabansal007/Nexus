#pragma once

#include <chrono>
#include <cstdint>
#include <string>

namespace forge::process {

/// Resource and timeout limits applied to supervised child processes.
struct ResourceLimits {
    std::chrono::milliseconds timeout{5000};
    std::uint64_t maxMemoryBytes{256ULL * 1024ULL * 1024ULL};
    std::uint32_t maxProcesses{32};
};

[[nodiscard]] std::string moduleVersion() noexcept;

} // namespace forge::process
