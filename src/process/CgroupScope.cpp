#include "process/CgroupScope.hpp"

#include <cstdlib>
#include <fstream>
#include <system_error>
#include <unistd.h>

namespace forge::process {

namespace {

std::filesystem::path discoverCgroupRoot() {
    if (const char* envRoot = std::getenv("FORGE_CGROUP_ROOT");
        envRoot != nullptr && envRoot[0] != '\0') {
        return std::filesystem::path(envRoot);
    }
    return "/sys/fs/cgroup";
}

bool writeCgroupFile(const std::filesystem::path& filePath, const std::string& content) {
    std::ofstream out(filePath);
    if (!out.is_open()) {
        return false;
    }
    out << content;
    out.flush();
    return out.good();
}

} // namespace

CgroupScope::~CgroupScope() {
    cleanup();
}

bool CgroupScope::createAndAttach(std::uint64_t jobId, pid_t pid,
                                  std::uint64_t maxMemoryBytes,
                                  std::uint32_t maxProcesses,
                                  std::uint64_t cpuQuotaPercent,
                                  bool required,
                                  std::string& errorOut) {
    cleanup();

    const auto root = discoverCgroupRoot();
    std::error_code ec;
    if (!std::filesystem::exists(root / "cgroup.controllers", ec)) {
        if (required) {
            errorOut = "Required cgroups v2 hierarchy not available at " + root.string();
            return false;
        }
        return true;
    }

    const auto candidate =
        root / ("forge-job-" + std::to_string(::getpid()) + "-" + std::to_string(jobId));
    if (!std::filesystem::create_directory(candidate, ec) || ec) {
        if (required) {
            errorOut = "Required cgroups v2 delegation unavailable (cannot create " +
                       candidate.string() + "): " + ec.message();
            return false;
        }
        return true;
    }

    scopePath_ = candidate;

    if (maxMemoryBytes > 0) {
        if (!writeCgroupFile(scopePath_ / "memory.max", std::to_string(maxMemoryBytes)) &&
            required) {
            errorOut = "Failed to set cgroup memory.max";
            cleanup();
            return false;
        }
    }
    if (maxProcesses > 0) {
        if (!writeCgroupFile(scopePath_ / "pids.max", std::to_string(maxProcesses)) &&
            required) {
            errorOut = "Failed to set cgroup pids.max";
            cleanup();
            return false;
        }
    }
    if (cpuQuotaPercent > 0) {
        const std::uint64_t periodUs = 100'000;
        const std::uint64_t quotaUs = (periodUs * cpuQuotaPercent) / 100;
        if (!writeCgroupFile(scopePath_ / "cpu.max",
                             std::to_string(quotaUs) + " " + std::to_string(periodUs)) &&
            required) {
            errorOut = "Failed to set cgroup cpu.max";
            cleanup();
            return false;
        }
    }

    if (pid > 0) {
        if (!writeCgroupFile(scopePath_ / "cgroup.procs", std::to_string(pid)) && required) {
            errorOut = "Failed to attach PID to cgroup.procs";
            cleanup();
            return false;
        }
    }

    return true;
}

void CgroupScope::cleanup() noexcept {
    if (scopePath_.empty()) {
        return;
    }
    std::error_code ec;
    std::filesystem::remove(scopePath_, ec);
    scopePath_.clear();
}

bool CgroupScope::isActive() const noexcept {
    return !scopePath_.empty();
}

const std::filesystem::path& CgroupScope::path() const noexcept {
    return scopePath_;
}

} // namespace forge::process
