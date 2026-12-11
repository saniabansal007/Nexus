#include "terminal/TerminalConfig.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <unistd.h>

namespace forge::terminal {

bool TerminalConfig::isExecutableShell(const std::filesystem::path& path) {
    if (path.empty()) {
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || std::filesystem::is_directory(path, ec)) {
        return false;
    }
    return ::access(path.c_str(), X_OK) == 0;
}

TerminalConfig TerminalConfig::withDefaultShell() {
    TerminalConfig cfg;
    if (const char* envShell = std::getenv("SHELL");
        envShell != nullptr && envShell[0] != '\0' && isExecutableShell(envShell)) {
        cfg.shellPath = envShell;
    } else if (isExecutableShell("/bin/bash")) {
        cfg.shellPath = "/bin/bash";
    } else {
        cfg.shellPath = "/bin/sh";
    }
    return cfg;
}

std::vector<std::string> TerminalConfig::availableShells() {
    std::vector<std::string> shells;
    auto addUnique = [&](const std::string& candidate) {
        if (isExecutableShell(candidate) &&
            std::find(shells.begin(), shells.end(), candidate) == shells.end()) {
            shells.push_back(candidate);
        }
    };

    if (const char* envShell = std::getenv("SHELL"); envShell != nullptr && envShell[0] != '\0') {
        addUnique(envShell);
    }

    std::ifstream etcShells("/etc/shells");
    std::string line;
    while (std::getline(etcShells, line)) {
        if (line.empty() || line[0] == '#') {
            continue;
        }
        addUnique(line);
    }

    for (const char* fallback : {"/bin/bash", "/bin/sh", "/usr/bin/zsh", "/usr/bin/fish"}) {
        addUnique(fallback);
    }
    return shells;
}

std::string moduleVersion() noexcept {
    return "0.1.0";
}

} // namespace forge::terminal
