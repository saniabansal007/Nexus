#include "workspace/WorkspaceInfo.hpp"

namespace forge::workspace {

bool WorkspaceInfo::hasValidRoot() const noexcept {
    return !rootPath.empty();
}

std::string moduleVersion() noexcept {
    return "0.1.0";
}

} // namespace forge::workspace
