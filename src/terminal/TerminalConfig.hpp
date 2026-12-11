#pragma once

#include <cstdint>
#include <string>

namespace forge::terminal {

/// Initial dimensions and shell configuration for a PTY session.
struct TerminalConfig {
    std::string shellPath{"/bin/bash"};
    std::uint16_t columns{80};
    std::uint16_t rows{24};
};

[[nodiscard]] std::string moduleVersion() noexcept;

} // namespace forge::terminal
