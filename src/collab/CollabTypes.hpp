#pragma once

#include <string>

namespace forge::collab {

/// Role-based access levels for collaborative workspace sessions.
enum class ParticipantRole {
    Viewer,
    Editor,
    Executor,
    Host
};

[[nodiscard]] std::string moduleVersion() noexcept;

} // namespace forge::collab
