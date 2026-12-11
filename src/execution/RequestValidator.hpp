#pragma once

#include "execution/ExecutionTypes.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace forge::execution {

struct ValidationResult {
    bool ok{false};
    std::string error;
};

/// Validates build requests, execution requests, and builds safe argv arrays
/// without constructing shell command strings.
class RequestValidator {
public:
    [[nodiscard]] static ValidationResult validateBuildRequest(const BuildRequest& request);
    [[nodiscard]] static ValidationResult validateExecutionRequest(
        const ExecutionRequest& request);

    [[nodiscard]] static bool isAllowedCppStandard(std::string_view standard) noexcept;
    [[nodiscard]] static bool isSafeCompilerFlag(std::string_view flag) noexcept;
    [[nodiscard]] static bool isSafeSourceExtension(const std::filesystem::path& path);

    /// Constructs a process argument array suitable for execvp/posix_spawn (no shell).
    [[nodiscard]] static std::vector<std::string> buildCompilerArgv(
        const BuildRequest& request);
};

} // namespace forge::execution
