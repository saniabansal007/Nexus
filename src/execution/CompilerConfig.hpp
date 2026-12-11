#pragma once

#include "execution/ExecutionTypes.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace forge::execution {

/// Discovers or configures C++ compiler executables without hard-coding machine paths.
struct CompilerConfig {
    std::string gccCommand{"g++"};
    std::string clangCommand{"clang++"};

    [[nodiscard]] static CompilerConfig discover();
    [[nodiscard]] std::optional<std::filesystem::path> resolveCompiler(
        CompilerToolchain toolchain,
        const std::filesystem::path& overridePath = {}) const;

    [[nodiscard]] static std::optional<std::filesystem::path> findExecutableInPath(
        std::string_view executable);
};

} // namespace forge::execution
