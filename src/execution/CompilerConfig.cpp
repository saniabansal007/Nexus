#include "execution/CompilerConfig.hpp"

#include <cstdlib>
#include <sstream>
#include <unistd.h>

namespace forge::execution {

namespace {

bool isExecutableFile(const std::filesystem::path& p) noexcept {
    if (p.empty()) {
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::exists(p, ec) || std::filesystem::is_directory(p, ec)) {
        return false;
    }
    return ::access(p.c_str(), X_OK) == 0;
}

} // namespace

CompilerConfig CompilerConfig::discover() {
    CompilerConfig cfg;
    if (const char* gccEnv = std::getenv("FORGE_CXX_GCC");
        gccEnv != nullptr && gccEnv[0] != '\0') {
        cfg.gccCommand = gccEnv;
    } else if (const char* cxxEnv = std::getenv("CXX");
               cxxEnv != nullptr && cxxEnv[0] != '\0') {
        cfg.gccCommand = cxxEnv;
    }

    if (const char* clangEnv = std::getenv("FORGE_CXX_CLANG");
        clangEnv != nullptr && clangEnv[0] != '\0') {
        cfg.clangCommand = clangEnv;
    }
    return cfg;
}

std::optional<std::filesystem::path> CompilerConfig::findExecutableInPath(
    std::string_view executable) {
    if (executable.empty()) {
        return std::nullopt;
    }

    const std::filesystem::path direct(executable);
    if (direct.has_parent_path()) {
        if (isExecutableFile(direct)) {
            return direct;
        }
        return std::nullopt;
    }

    const char* pathEnv = std::getenv("PATH");
    if (pathEnv == nullptr) {
        return std::nullopt;
    }

    std::stringstream ss(pathEnv);
    std::string dir;
    while (std::getline(ss, dir, ':')) {
        if (dir.empty()) {
            continue;
        }
        const auto candidate = std::filesystem::path(dir) / direct;
        if (isExecutableFile(candidate)) {
            return candidate;
        }
    }
    return std::nullopt;
}

std::optional<std::filesystem::path> CompilerConfig::resolveCompiler(
    CompilerToolchain toolchain, const std::filesystem::path& overridePath) const {
    if (!overridePath.empty()) {
        return findExecutableInPath(overridePath.string());
    }

    const std::string& command =
        (toolchain == CompilerToolchain::Clang) ? clangCommand : gccCommand;
    return findExecutableInPath(command);
}

} // namespace forge::execution
