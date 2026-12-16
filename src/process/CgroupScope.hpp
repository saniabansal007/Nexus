#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace forge::process {

/// Manages an optional per-job cgroups v2 directory when cgroup delegation is writable.
/// Fails closed if `required` is true and cgroups v2 cannot be configured.
class CgroupScope {
public:
    CgroupScope() = default;
    ~CgroupScope();

    CgroupScope(const CgroupScope&) = delete;
    CgroupScope& operator=(const CgroupScope&) = delete;

    [[nodiscard]] bool createAndAttach(std::uint64_t jobId, pid_t pid,
                                       std::uint64_t maxMemoryBytes,
                                       std::uint32_t maxProcesses,
                                       std::uint64_t cpuQuotaPercent,
                                       bool required,
                                       std::string& errorOut);
    void cleanup() noexcept;

    [[nodiscard]] bool isActive() const noexcept;
    [[nodiscard]] const std::filesystem::path& path() const noexcept;

private:
    std::filesystem::path scopePath_;
};

} // namespace forge::process
