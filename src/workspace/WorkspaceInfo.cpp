#include "workspace/WorkspaceInfo.hpp"

#include <algorithm>
#include <cctype>

namespace forge::workspace {

bool WorkspaceInfo::hasValidRoot() const noexcept {
    return !rootPath.empty() && std::filesystem::exists(rootPath) &&
           std::filesystem::is_directory(rootPath);
}

WorkspaceInfo WorkspaceInfo::fromPath(const std::filesystem::path& path) {
    std::error_code ec;
    const auto canonical = std::filesystem::weakly_canonical(path, ec);
    const auto resolved = ec ? path : canonical;
    auto folderName = resolved.filename().string();
    if (folderName.empty()) {
        folderName = resolved.string();
    }
    return WorkspaceInfo{
        .name = std::move(folderName),
        .rootPath = resolved,
    };
}

WorkspaceInfo WorkspaceInfo::fromExternalPath(const std::string& rawPath) {
    if (rawPath.size() >= 3 &&
        std::isalpha(static_cast<unsigned char>(rawPath[0])) != 0 &&
        rawPath[1] == ':' &&
        (rawPath[2] == '\\' || rawPath[2] == '/')) {
        const char driveLetter =
            static_cast<char>(std::tolower(static_cast<unsigned char>(rawPath[0])));
        std::string rest = rawPath.substr(2);
        std::replace(rest.begin(), rest.end(), '\\', '/');
        return fromPath(std::filesystem::path(std::string("/mnt/") + driveLetter + rest));
    }
    return fromPath(std::filesystem::path(rawPath));
}

std::string moduleVersion() noexcept {
    return "0.1.0";
}

} // namespace forge::workspace
