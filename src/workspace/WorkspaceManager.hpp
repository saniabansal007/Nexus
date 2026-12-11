#pragma once

#include "workspace/WorkspaceInfo.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace forge::workspace {

struct OpResult {
    bool ok{false};
    std::string error;
};

struct PathOpResult {
    bool ok{false};
    std::filesystem::path path;
    std::string error;
};

struct FileReadResult {
    bool ok{false};
    std::string content;
    std::string error;
};

/// Non-UI service for workspace-scoped file and directory operations.
class WorkspaceManager {
public:
    static constexpr std::uint64_t kDefaultMaxFileBytes = 4ULL * 1024ULL * 1024ULL;

    WorkspaceManager() = default;

    OpResult open(const WorkspaceInfo& info);
    void close() noexcept;

    [[nodiscard]] bool isOpen() const noexcept;
    [[nodiscard]] const WorkspaceInfo& current() const noexcept;

    [[nodiscard]] PathOpResult resolveInsideWorkspace(const std::filesystem::path& candidate) const;

    [[nodiscard]] FileReadResult readTextFile(
        const std::filesystem::path& path,
        std::uint64_t maxBytes = kDefaultMaxFileBytes) const;

    [[nodiscard]] OpResult writeTextFile(const std::filesystem::path& path,
                                         std::string_view content) const;

    [[nodiscard]] PathOpResult createFile(const std::filesystem::path& parentDir,
                                          std::string_view name) const;

    [[nodiscard]] PathOpResult createDirectory(const std::filesystem::path& parentDir,
                                               std::string_view name) const;

    [[nodiscard]] PathOpResult renameEntry(const std::filesystem::path& targetPath,
                                           std::string_view newName) const;

    [[nodiscard]] OpResult deleteEntry(const std::filesystem::path& targetPath) const;

    [[nodiscard]] static bool isValidEntryName(std::string_view name) noexcept;

private:
    WorkspaceInfo workspace_;
};

} // namespace forge::workspace
