#include "terminal/TerminalConfig.hpp"

#include <cstdlib>

namespace forge::terminal {

TerminalConfig TerminalConfig::withDefaultShell() {
    TerminalConfig cfg;
    if (const char* envShell = std::getenv("SHELL"); envShell != nullptr && envShell[0] != '\0') {
        cfg.shellPath = envShell;
    } else {
        cfg.shellPath = "/bin/bash";
    }
    return cfg;
}

std::string moduleVersion() noexcept {
    return "0.1.0";
}

} // namespace forge::terminal
