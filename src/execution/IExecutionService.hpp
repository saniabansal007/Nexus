#pragma once

#include "execution/ExecutionTypes.hpp"

#include <functional>
#include <string_view>

namespace forge::execution {

struct ExecutionCallbacks {
    std::function<void(JobId, JobState)> onStateChanged;
    std::function<void(JobId, std::string_view)> onStdout;
    std::function<void(JobId, std::string_view)> onStderr;
    std::function<void(const ExecutionResult&)> onCompleted;
};

/// Abstract interface for sandboxed program execution, separate from compilation.
class IExecutionService {
public:
    virtual ~IExecutionService() = default;

    [[nodiscard]] virtual bool startExecution(const ExecutionRequest& request,
                                              ExecutionCallbacks callbacks,
                                              std::string& errorOut) = 0;
    virtual bool cancelExecution(JobId jobId) = 0;
};

} // namespace forge::execution
