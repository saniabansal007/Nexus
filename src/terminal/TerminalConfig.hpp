#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace forge::terminal {

/// Initial dimensions and shell/program configuration for a PTY session.
struct TerminalConfig {
    std::string shellPath;
    std::vector<std::string> commandArgs;
    std::filesystem::path workingDirectory;
    std::uint16_t columns{80};
    std::uint16_t rows{24};
    std::chrono::milliseconds timeout{0};

    [[nodiscard]] static TerminalConfig withDefaultShell();
    [[nodiscard]] static std::vector<std::string> availableShells();
    [[nodiscard]] static bool isExecutableShell(const std::filesystem::path& path);
};

[[nodiscard]] std::string moduleVersion() noexcept;

} // namespace forge::terminal
