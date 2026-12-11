#pragma once

#include <string>

namespace forge::execution {

/// High-level state of a build or execution job.
enum class JobState {
    Idle,
    Compiling,
    Running,
    Succeeded,
    Failed,
    TimedOut,
    Cancelled
};

[[nodiscard]] std::string moduleVersion() noexcept;

} // namespace forge::execution
