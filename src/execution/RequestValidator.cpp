#include "execution/RequestValidator.hpp"

#include "workspace/WorkspaceManager.hpp"

#include <algorithm>
#include <array>
#include <cctype>

namespace forge::execution {

namespace {

ValidationResult validateWorkspaceAndResolve(const std::filesystem::path& workspaceRoot,
                                             const std::filesystem::path& candidate,
                                             std::filesystem::path& outResolved) {
    forge::workspace::WorkspaceManager manager;
    const auto openRes = manager.open(forge::workspace::WorkspaceInfo::fromPath(workspaceRoot));
    if (!openRes.ok) {
        return {.ok = false, .error = openRes.error};
    }

    const auto resolved = manager.resolveInsideWorkspace(candidate);
    if (!resolved.ok) {
        return {.ok = false, .error = resolved.error};
    }
    outResolved = resolved.path;
    return {.ok = true, .error = {}};
}

bool containsControlOrShellMeta(std::string_view value) noexcept {
    for (const char rawCh : value) {
        const auto ch = static_cast<unsigned char>(rawCh);
        if (ch == '\0' || ch == '\n' || ch == '\r' || std::isspace(ch) != 0) {
            return true;
        }
        switch (ch) {
        case ';':
        case '|':
        case '&':
        case '$':
        case '`':
        case '>':
        case '<':
        case '(':
        case ')':
            return true;
        default:
            break;
        }
    }
    return false;
}

} // namespace

bool RequestValidator::isAllowedCppStandard(std::string_view standard) noexcept {
    static constexpr std::array<std::string_view, 3> kAllowed{"c++17", "c++20", "c++23"};
    return std::find(kAllowed.begin(), kAllowed.end(), standard) != kAllowed.end();
}

bool RequestValidator::isSafeCompilerFlag(std::string_view flag) noexcept {
    if (flag.size() < 2 || flag[0] != '-') {
        return false;
    }
    return !containsControlOrShellMeta(flag);
}

bool RequestValidator::isSafeSourceExtension(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    static constexpr std::array<std::string_view, 4> kExts{".cpp", ".cc", ".cxx", ".c"};
    return std::find(kExts.begin(), kExts.end(), ext) != kExts.end();
}

ValidationResult RequestValidator::validateBuildRequest(const BuildRequest& request) {
    if (request.jobId == 0) {
        return {.ok = false, .error = "BuildRequest jobId must be non-zero."};
    }
    if (request.sourceFiles.empty()) {
        return {.ok = false, .error = "BuildRequest must specify at least one source file."};
    }
    if (request.outputBinary.empty()) {
        return {.ok = false, .error = "BuildRequest outputBinary cannot be empty."};
    }
    if (!isAllowedCppStandard(request.cppStandard)) {
        return {.ok = false, .error = "Unsupported C++ standard: " + request.cppStandard};
    }
    if (request.timeout.count() <= 0) {
        return {.ok = false, .error = "BuildRequest timeout must be positive."};
    }

    for (const auto& flag : request.extraFlags) {
        if (!isSafeCompilerFlag(flag)) {
            return {.ok = false, .error = "Disallowed or unsafe compiler flag: " + flag};
        }
    }

    std::filesystem::path resolvedOutput;
    if (const auto outRes = validateWorkspaceAndResolve(request.workspaceRoot, request.outputBinary,
                                                        resolvedOutput);
        !outRes.ok) {
        return {.ok = false, .error = "Invalid outputBinary: " + outRes.error};
    }

    for (const auto& src : request.sourceFiles) {
        if (!isSafeSourceExtension(src)) {
            return {.ok = false, .error = "Unsupported source file extension: " + src.string()};
        }
        std::filesystem::path resolvedSrc;
        if (const auto srcRes =
                validateWorkspaceAndResolve(request.workspaceRoot, src, resolvedSrc);
            !srcRes.ok) {
            return {.ok = false, .error = "Invalid source file: " + srcRes.error};
        }
    }

    return {.ok = true, .error = {}};
}

ValidationResult RequestValidator::validateExecutionRequest(const ExecutionRequest& request) {
    if (request.jobId == 0) {
        return {.ok = false, .error = "ExecutionRequest jobId must be non-zero."};
    }
    if (request.executablePath.empty()) {
        return {.ok = false, .error = "ExecutionRequest executablePath cannot be empty."};
    }
    if (request.limits.timeout.count() <= 0 || request.limits.maxMemoryBytes == 0 ||
        request.limits.maxProcesses == 0) {
        return {.ok = false, .error = "ExecutionRequest resource limits must be positive."};
    }

    std::filesystem::path resolvedExe;
    if (const auto exeRes = validateWorkspaceAndResolve(
            request.workspaceRoot, request.executablePath, resolvedExe);
        !exeRes.ok) {
        return {.ok = false, .error = "Invalid executablePath: " + exeRes.error};
    }

    if (!request.workingDirectory.empty()) {
        std::filesystem::path resolvedCwd;
        if (const auto cwdRes = validateWorkspaceAndResolve(
                request.workspaceRoot, request.workingDirectory, resolvedCwd);
            !cwdRes.ok) {
            return {.ok = false, .error = "Invalid workingDirectory: " + cwdRes.error};
        }
    }

    for (const auto& arg : request.arguments) {
        if (arg.find('\0') != std::string::npos) {
            return {.ok = false, .error = "Execution argument contains NUL byte."};
        }
    }

    for (const auto& cleanupPath : request.cleanupPaths) {
        std::filesystem::path resolvedCleanup;
        if (const auto cleanRes =
                validateWorkspaceAndResolve(request.workspaceRoot, cleanupPath, resolvedCleanup);
            !cleanRes.ok) {
            return {.ok = false, .error = "Invalid cleanupPath: " + cleanRes.error};
        }
        std::error_code ec;
        const auto canonicalRoot = std::filesystem::weakly_canonical(request.workspaceRoot, ec);
        if (!ec && resolvedCleanup == canonicalRoot) {
            return {.ok = false, .error = "cleanupPaths cannot include workspaceRoot."};
        }
    }

    return {.ok = true, .error = {}};
}

std::vector<std::string> RequestValidator::buildCompilerArgv(const BuildRequest& request) {
    std::vector<std::string> argv;
    argv.push_back(request.compilerOverride.empty() ? toolchainName(request.toolchain)
                                                    : request.compilerOverride.string());
    argv.push_back("-std=" + request.cppStandard);
    if (request.debugSymbols) {
        argv.push_back("-g");
    }
    for (const auto& flag : request.extraFlags) {
        argv.push_back(flag);
    }
    for (const auto& src : request.sourceFiles) {
        argv.push_back(src.string());
    }
    argv.push_back("-o");
    argv.push_back(request.outputBinary.string());
    return argv;
}

} // namespace forge::execution
