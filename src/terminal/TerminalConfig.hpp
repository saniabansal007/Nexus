#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace forge::terminal {

/// Initial dimensions and shell configuration for a PTY session.
struct TerminalConfig {
    std::string shellPath;
    std::filesystem::path workingDirectory;
    std::uint16_t columns{80};
    std::uint16_t rows{24};

    [[nodiscard]] static TerminalConfig withDefaultShell();
};

[[nodiscard]] std::string moduleVersion() noexcept;

} // namespace forge::terminal
