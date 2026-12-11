#pragma once

#include "execution/ExecutionTypes.hpp"

#include <functional>
#include <string_view>

namespace forge::execution {

struct BuildCallbacks {
    std::function<void(JobId, JobState)> onStateChanged;
    std::function<void(JobId, std::string_view)> onCompilerOutput;
    std::function<void(const BuildResult&)> onCompleted;
};

/// Abstract interface for asynchronous C++ compilation (GCC / Clang).
/// Keeps UI components decoupled from compiler process management.
class IBuildService {
public:
    virtual ~IBuildService() = default;

    [[nodiscard]] virtual bool startBuild(const BuildRequest& request, BuildCallbacks callbacks,
                                          std::string& errorOut) = 0;
    virtual bool cancelBuild(JobId jobId) = 0;
};

} // namespace forge::execution
