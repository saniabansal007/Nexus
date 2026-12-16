#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace forge::process {

/// Resource and timeout limits applied to supervised child processes.
struct ResourceLimits {
    std::chrono::milliseconds timeout{5000};
    std::uint64_t maxMemoryBytes{512ULL * 1024ULL * 1024ULL};
    std::uint64_t maxCpuSeconds{15};
    std::uint64_t maxFileSizeBytes{16ULL * 1024ULL * 1024ULL};
    std::uint32_t maxOpenFiles{64};
    std::uint32_t maxProcesses{0};
    std::size_t maxTotalOutputBytes{4ULL * 1024ULL * 1024ULL};
};

/// Linux sandbox configuration enforced via bubblewrap, rlimits, cgroups, and seccomp-bpf.
struct SandboxPolicy {
    bool enabled{false};
    std::filesystem::path workspaceRoot;
    bool workspaceReadOnly{true};
    std::filesystem::path writableSubdir;
    std::filesystem::path workingSubdir;
    bool allowNetwork{false};
    bool enableSeccomp{true};
    bool applyResourceLimits{true};
    bool requireCgroups{false};
    std::uint64_t cpuQuotaPercent{100};
};

[[nodiscard]] std::string moduleVersion() noexcept;

} // namespace forge::process
