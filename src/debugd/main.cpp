#include "process/SeccompFilter.hpp"
#include "workspace/WorkspaceManager.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <unistd.h>
#include <vector>

namespace {

std::string findBwrapExecutable() {
    if (const char* overridePath = std::getenv("FORGE_BWRAP_PATH");
        overridePath != nullptr && overridePath[0] != '\0') {
        if (::access(overridePath, X_OK) == 0) {
            return overridePath;
        }
        return {};
    }
    if (::access("/usr/bin/bwrap", X_OK) == 0) {
        return "/usr/bin/bwrap";
    }
    if (::access("/bin/bwrap", X_OK) == 0) {
        return "/bin/bwrap";
    }
    return {};
}

bool parseU64(std::string_view text, std::uint64_t& out) noexcept {
    if (text.empty()) {
        return false;
    }
    char* endPtr = nullptr;
    errno = 0;
    const unsigned long long val = std::strtoull(std::string(text).c_str(), &endPtr, 10);
    if (errno != 0 || endPtr == nullptr || *endPtr != '\0') {
        return false;
    }
    out = static_cast<std::uint64_t>(val);
    return true;
}

bool applyResourceLimits(std::uint64_t maxMemoryBytes,
                         std::uint64_t maxCpuSeconds,
                         std::uint64_t maxFileSizeBytes,
                         std::uint64_t maxOpenFiles,
                         std::string& errorOut) {
    auto setLim = [&](int resource, rlim_t value, const char* name) {
        rlimit current{};
        if (::getrlimit(resource, &current) != 0) {
            errorOut = std::string("getrlimit(") + name + ") failed: " + std::strerror(errno);
            return false;
        }
        rlimit target = current;
        if (current.rlim_max == RLIM_INFINITY || value < current.rlim_max) {
            target.rlim_cur = value;
            target.rlim_max = value;
        } else {
            target.rlim_cur = current.rlim_max;
        }
        if (::setrlimit(resource, &target) != 0) {
            errorOut = std::string("setrlimit(") + name + ") failed: " + std::strerror(errno);
            return false;
        }
        return true;
    };

    if (maxCpuSeconds > 0 && !setLim(RLIMIT_CPU, static_cast<rlim_t>(maxCpuSeconds), "RLIMIT_CPU")) {
        return false;
    }
    if (maxFileSizeBytes > 0 &&
        !setLim(RLIMIT_FSIZE, static_cast<rlim_t>(maxFileSizeBytes), "RLIMIT_FSIZE")) {
        return false;
    }
    if (maxOpenFiles > 0 &&
        !setLim(RLIMIT_NOFILE, static_cast<rlim_t>(maxOpenFiles), "RLIMIT_NOFILE")) {
        return false;
    }
    if (maxMemoryBytes > 0 &&
        !setLim(RLIMIT_AS, static_cast<rlim_t>(maxMemoryBytes), "RLIMIT_AS")) {
        return false;
    }
    return true;
}

std::string resolveGdbInsideSandbox(std::string_view requested) {
    if (requested.empty() || requested == "gdb") {
        if (::access("/usr/bin/gdb", X_OK) == 0) {
            return "/usr/bin/gdb";
        }
        if (::access("/bin/gdb", X_OK) == 0) {
            return "/bin/gdb";
        }
        return {};
    }
    if (requested.rfind("/usr/", 0) == 0 || requested.rfind("/bin/", 0) == 0) {
        if (::access(std::string(requested).c_str(), X_OK) == 0) {
            return std::string(requested);
        }
    }
    return {};
}

} // namespace

int main(int argc, char* argv[]) {
    std::string workspaceRoot;
    std::string workdirRel = ".";
    std::string gdbPath = "gdb";
    std::uint64_t maxMemoryBytes = 1024ULL * 1024ULL * 1024ULL;
    std::uint64_t maxCpuSeconds = 30;
    std::uint64_t maxFileSizeBytes = 16ULL * 1024ULL * 1024ULL;
    std::uint64_t maxOpenFiles = 128;

    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string_view flag(argv[i]);
        const std::string_view val(argv[i + 1]);
        if (flag == "--workspace") {
            workspaceRoot = std::string(val);
        } else if (flag == "--workdir") {
            workdirRel = std::string(val);
        } else if (flag == "--gdb") {
            gdbPath = std::string(val);
        } else if (flag == "--max-mem") {
            if (!parseU64(val, maxMemoryBytes)) {
                std::cerr << "forge-debugd: invalid --max-mem\n";
                return EXIT_FAILURE;
            }
        } else if (flag == "--max-cpu") {
            if (!parseU64(val, maxCpuSeconds)) {
                std::cerr << "forge-debugd: invalid --max-cpu\n";
                return EXIT_FAILURE;
            }
        } else if (flag == "--max-fsize") {
            if (!parseU64(val, maxFileSizeBytes)) {
                std::cerr << "forge-debugd: invalid --max-fsize\n";
                return EXIT_FAILURE;
            }
        } else if (flag == "--max-nofile") {
            if (!parseU64(val, maxOpenFiles)) {
                std::cerr << "forge-debugd: invalid --max-nofile\n";
                return EXIT_FAILURE;
            }
        } else {
            std::cerr << "forge-debugd: unknown argument: " << flag << "\n";
            return EXIT_FAILURE;
        }
    }

    if (workspaceRoot.empty()) {
        std::cerr << "forge-debugd: --workspace is required\n";
        return EXIT_FAILURE;
    }

    forge::workspace::WorkspaceManager ws;
    const auto openRes = ws.open(forge::workspace::WorkspaceInfo::fromPath(workspaceRoot));
    if (!openRes.ok) {
        std::cerr << "forge-debugd: invalid workspace: " << openRes.error << "\n";
        return EXIT_FAILURE;
    }

    std::filesystem::path relCwd = ".";
    if (!workdirRel.empty() && workdirRel != ".") {
        const auto resolvedCwd = ws.resolveInsideWorkspace(workdirRel);
        std::error_code ec;
        if (!resolvedCwd.ok || !std::filesystem::is_directory(resolvedCwd.path, ec)) {
            std::cerr << "forge-debugd: invalid --workdir: " << workdirRel << "\n";
            return EXIT_FAILURE;
        }
        relCwd = std::filesystem::relative(resolvedCwd.path, ws.current().rootPath, ec);
        if (ec || relCwd.empty()) {
            relCwd = ".";
        }
    }

    // Fail-closed: bubblewrap must exist; never fall back to unsandboxed host GDB.
    const std::string bwrapPath = findBwrapExecutable();
    if (bwrapPath.empty()) {
        std::cerr << "forge-debugd: bubblewrap (bwrap) not found; refusing unsandboxed GDB\n";
        return EXIT_FAILURE;
    }

    const std::string sandboxGdb = resolveGdbInsideSandbox(gdbPath);
    if (sandboxGdb.empty()) {
        std::cerr << "forge-debugd: gdb binary not found in /usr/bin or /bin\n";
        return EXIT_FAILURE;
    }

    std::string seccompErr;
    const int seccompFd = forge::process::createDebuggerSeccompBpfFd(seccompErr);
    if (seccompFd < 0) {
        std::cerr << "forge-debugd: seccomp setup failed (" << seccompErr
                  << "); refusing unsandboxed GDB\n";
        return EXIT_FAILURE;
    }

    std::string rlimitErr;
    if (!applyResourceLimits(maxMemoryBytes, maxCpuSeconds, maxFileSizeBytes, maxOpenFiles,
                             rlimitErr)) {
        ::close(seccompFd);
        std::cerr << "forge-debugd: " << rlimitErr << "\n";
        return EXIT_FAILURE;
    }

    std::string chdirTarget = "/workspace";
    if (relCwd != ".") {
        chdirTarget = (std::filesystem::path("/workspace") / relCwd).string();
    }

    std::vector<std::string> bwrapArgs{
        "bwrap",
        "--unshare-all",
        "--die-with-parent",
        "--new-session",
        "--clearenv",
        "--setenv", "PATH", "/usr/bin:/bin",
        "--setenv", "LANG", "C.UTF-8",
        "--setenv", "TERM", "dumb",
        "--setenv", "HOME", "/tmp",
        "--ro-bind", "/usr", "/usr",
        "--ro-bind-try", "/lib", "/lib",
        "--ro-bind-try", "/lib64", "/lib64",
        "--ro-bind-try", "/bin", "/bin",
        "--ro-bind-try", "/etc/alternatives", "/etc/alternatives",
        "--ro-bind-try", "/etc/ld.so.cache", "/etc/ld.so.cache",
        "--proc", "/proc",
        "--dev", "/dev",
        "--tmpfs", "/tmp",
        "--dir", "/workspace",
        "--ro-bind", ws.current().rootPath.string(), "/workspace",
        "--chdir", chdirTarget,
        "--seccomp", std::to_string(seccompFd),
        "--",
        sandboxGdb,
        "--interpreter=mi3",
        "--quiet",
        "--nh",
        "--nx"
    };

    std::vector<char*> execArgv;
    execArgv.reserve(bwrapArgs.size() + 1);
    for (auto& arg : bwrapArgs) {
        execArgv.push_back(arg.data());
    }
    execArgv.push_back(nullptr);

    ::execv(bwrapPath.c_str(), execArgv.data());
    const int err = errno;
    ::close(seccompFd);
    std::cerr << "forge-debugd: execv(" << bwrapPath << ") failed: " << std::strerror(err) << "\n";
    return EXIT_FAILURE;
}
