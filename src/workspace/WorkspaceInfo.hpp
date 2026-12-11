#pragma once

#include <filesystem>
#include <string>

namespace forge::workspace {

/// Describes the root metadata of an opened developer workspace.
struct WorkspaceInfo {
    std::string name;
    std::filesystem::path rootPath;

    [[nodiscard]] bool hasValidRoot() const noexcept;
};

[[nodiscard]] std::string moduleVersion() noexcept;

} // namespace forge::workspace
