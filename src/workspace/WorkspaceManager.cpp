#include "workspace/WorkspaceManager.hpp"

#include <fstream>
#include <sstream>
#include <system_error>

namespace forge::workspace {

namespace {

bool isPathWithinRoot(const std::filesystem::path& root,
                      const std::filesystem::path& target) noexcept {
    auto rootIt = root.begin();
    auto targetIt = target.begin();
    for (; rootIt != root.end(); ++rootIt, ++targetIt) {
        if (targetIt == target.end() || *rootIt != *targetIt) {
            return false;
        }
    }
    return true;
}

} // namespace

bool WorkspaceManager::isValidEntryName(std::string_view name) noexcept {
    if (name.empty() || name == "." || name == "..") {
        return false;
    }
    return name.find('/') == std::string_view::npos &&
           name.find('\\') == std::string_view::npos &&
           name.find('\0') == std::string_view::npos;
}

OpResult WorkspaceManager::open(const WorkspaceInfo& info) {
    if (info.rootPath.empty()) {
        return {.ok = false, .error = "Workspace path is empty."};
    }

    std::error_code ec;
    if (!std::filesystem::exists(info.rootPath, ec)) {
        return {.ok = false,
                .error = ec ? ec.message() : "Workspace directory does not exist."};
    }
    if (!std::filesystem::is_directory(info.rootPath, ec)) {
        return {.ok = false,
                .error = ec ? ec.message() : "Workspace path is not a directory."};
    }

    workspace_ = WorkspaceInfo::fromPath(info.rootPath);
    return {.ok = true, .error = {}};
}

void WorkspaceManager::close() noexcept {
    workspace_ = WorkspaceInfo{};
}

bool WorkspaceManager::isOpen() const noexcept {
    return workspace_.hasValidRoot();
}

const WorkspaceInfo& WorkspaceManager::current() const noexcept {
    return workspace_;
}

PathOpResult WorkspaceManager::resolveInsideWorkspace(
    const std::filesystem::path& candidate) const {
    if (!isOpen()) {
        return {.ok = false, .path = {}, .error = "No workspace is currently open."};
    }
    if (candidate.empty()) {
        return {.ok = false, .path = {}, .error = "Path cannot be empty."};
    }

    std::error_code ec;
    const auto combined = candidate.is_absolute() ? candidate : (workspace_.rootPath / candidate);
    const auto canonicalRoot = std::filesystem::weakly_canonical(workspace_.rootPath, ec);
    if (ec) {
        return {.ok = false, .path = {}, .error = "Failed to resolve workspace root: " + ec.message()};
    }

    const auto canonicalTarget = std::filesystem::weakly_canonical(combined, ec);
    if (ec) {
        return {.ok = false, .path = {}, .error = "Failed to resolve target path: " + ec.message()};
    }

    if (!isPathWithinRoot(canonicalRoot, canonicalTarget)) {
        return {.ok = false, .path = {}, .error = "Path escapes the active workspace root."};
    }

    return {.ok = true, .path = canonicalTarget, .error = {}};
}

FileReadResult WorkspaceManager::readTextFile(const std::filesystem::path& path,
                                              std::uint64_t maxBytes) const {
    const auto resolved = resolveInsideWorkspace(path);
    if (!resolved.ok) {
        return {.ok = false, .content = {}, .error = resolved.error};
    }

    std::error_code ec;
    if (!std::filesystem::exists(resolved.path, ec)) {
        return {.ok = false,
                .content = {},
                .error = ec ? ec.message() : "File does not exist."};
    }
    if (std::filesystem::is_directory(resolved.path, ec)) {
        return {.ok = false, .content = {}, .error = "Cannot open a directory as a text file."};
    }

    const auto size = std::filesystem::file_size(resolved.path, ec);
    if (ec) {
        return {.ok = false, .content = {}, .error = "Unable to stat file: " + ec.message()};
    }
    if (size > maxBytes) {
        return {.ok = false, .content = {}, .error = "File exceeds maximum supported size."};
    }

    std::ifstream stream(resolved.path, std::ios::in | std::ios::binary);
    if (!stream.is_open()) {
        return {.ok = false, .content = {}, .error = "Permission denied or unable to open file."};
    }

    std::ostringstream buffer;
    buffer << stream.rdbuf();
    if (stream.bad()) {
        return {.ok = false, .content = {}, .error = "I/O error while reading file."};
    }

    return {.ok = true, .content = buffer.str(), .error = {}};
}

OpResult WorkspaceManager::writeTextFile(const std::filesystem::path& path,
                                         std::string_view content) const {
    const auto resolved = resolveInsideWorkspace(path);
    if (!resolved.ok) {
        return {.ok = false, .error = resolved.error};
    }

    std::error_code ec;
    if (std::filesystem::is_directory(resolved.path, ec)) {
        return {.ok = false, .error = "Cannot write text to a directory."};
    }

    std::ofstream stream(resolved.path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!stream.is_open()) {
        return {.ok = false, .error = "Permission denied or unable to write file."};
    }

    stream.write(content.data(), static_cast<std::streamsize>(content.size()));
    stream.flush();
    if (!stream.good()) {
        return {.ok = false, .error = "I/O error while saving file."};
    }

    return {.ok = true, .error = {}};
}

PathOpResult WorkspaceManager::createFile(const std::filesystem::path& parentDir,
                                          std::string_view name) const {
    if (!isValidEntryName(name)) {
        return {.ok = false, .path = {}, .error = "Invalid file name."};
    }

    const auto resolvedParent = resolveInsideWorkspace(parentDir);
    if (!resolvedParent.ok) {
        return {.ok = false, .path = {}, .error = resolvedParent.error};
    }

    std::error_code ec;
    if (!std::filesystem::is_directory(resolvedParent.path, ec)) {
        return {.ok = false, .path = {}, .error = "Parent path is not a directory."};
    }

    const auto target = resolvedParent.path / std::filesystem::path(name);
    if (std::filesystem::exists(target, ec)) {
        return {.ok = false, .path = {}, .error = "A file or folder with that name already exists."};
    }

    std::ofstream stream(target, std::ios::out | std::ios::binary);
    if (!stream.is_open()) {
        return {.ok = false, .path = {}, .error = "Permission denied or unable to create file."};
    }
    return {.ok = true, .path = target, .error = {}};
}

PathOpResult WorkspaceManager::createDirectory(const std::filesystem::path& parentDir,
                                               std::string_view name) const {
    if (!isValidEntryName(name)) {
        return {.ok = false, .path = {}, .error = "Invalid folder name."};
    }

    const auto resolvedParent = resolveInsideWorkspace(parentDir);
    if (!resolvedParent.ok) {
        return {.ok = false, .path = {}, .error = resolvedParent.error};
    }

    std::error_code ec;
    if (!std::filesystem::is_directory(resolvedParent.path, ec)) {
        return {.ok = false, .path = {}, .error = "Parent path is not a directory."};
    }

    const auto target = resolvedParent.path / std::filesystem::path(name);
    if (std::filesystem::exists(target, ec)) {
        return {.ok = false, .path = {}, .error = "A file or folder with that name already exists."};
    }

    if (!std::filesystem::create_directory(target, ec) || ec) {
        return {.ok = false,
                .path = {},
                .error = ec ? ec.message() : "Unable to create directory."};
    }

    return {.ok = true, .path = target, .error = {}};
}

PathOpResult WorkspaceManager::renameEntry(const std::filesystem::path& targetPath,
                                           std::string_view newName) const {
    if (!isValidEntryName(newName)) {
        return {.ok = false, .path = {}, .error = "Invalid target name."};
    }

    const auto resolvedTarget = resolveInsideWorkspace(targetPath);
    if (!resolvedTarget.ok) {
        return {.ok = false, .path = {}, .error = resolvedTarget.error};
    }

    std::error_code ec;
    const auto canonicalRoot = std::filesystem::weakly_canonical(workspace_.rootPath, ec);
    if (!ec && resolvedTarget.path == canonicalRoot) {
        return {.ok = false, .path = {}, .error = "Cannot rename the workspace root."};
    }

    if (!std::filesystem::exists(resolvedTarget.path, ec)) {
        return {.ok = false, .path = {}, .error = "Target file or folder does not exist."};
    }

    const auto destination = resolvedTarget.path.parent_path() / std::filesystem::path(newName);
    if (std::filesystem::exists(destination, ec)) {
        return {.ok = false, .path = {}, .error = "Destination name already exists."};
    }

    std::filesystem::rename(resolvedTarget.path, destination, ec);
    if (ec) {
        return {.ok = false, .path = {}, .error = "Rename failed: " + ec.message()};
    }

    return {.ok = true, .path = destination, .error = {}};
}

OpResult WorkspaceManager::deleteEntry(const std::filesystem::path& targetPath) const {
    const auto resolvedTarget = resolveInsideWorkspace(targetPath);
    if (!resolvedTarget.ok) {
        return {.ok = false, .error = resolvedTarget.error};
    }

    std::error_code ec;
    const auto canonicalRoot = std::filesystem::weakly_canonical(workspace_.rootPath, ec);
    if (!ec && resolvedTarget.path == canonicalRoot) {
        return {.ok = false, .error = "Cannot delete the workspace root."};
    }

    if (!std::filesystem::exists(resolvedTarget.path, ec)) {
        return {.ok = false, .error = "Target file or folder does not exist."};
    }

    std::filesystem::remove_all(resolvedTarget.path, ec);
    if (ec) {
        return {.ok = false, .error = "Delete failed: " + ec.message()};
    }

    return {.ok = true, .error = {}};
}

} // namespace forge::workspace
