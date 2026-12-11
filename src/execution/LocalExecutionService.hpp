#pragma once

#include "execution/IExecutionService.hpp"
#include "process/ProcessRunner.hpp"

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace forge::execution {

/// Asynchronous execution service launching compiled binaries via ProcessRunner.
class LocalExecutionService final : public IExecutionService {
public:
    LocalExecutionService() = default;
    ~LocalExecutionService() override;

    [[nodiscard]] bool startExecution(const ExecutionRequest& request,
                                      ExecutionCallbacks callbacks,
                                      std::string& errorOut) override;
    bool writeStdin(JobId jobId, std::string_view data) override;
    bool closeStdin(JobId jobId) override;
    bool cancelExecution(JobId jobId) override;

private:
    struct ActiveJob {
        std::atomic<bool> cancelRequested{false};
        forge::process::StdinChannel stdinChannel;
        std::jthread worker;
    };

    void runJob(ExecutionRequest request, ExecutionCallbacks callbacks,
                std::shared_ptr<ActiveJob> job, Timestamp queuedAt);

    std::mutex jobsMutex_;
    std::unordered_map<JobId, std::shared_ptr<ActiveJob>> activeJobs_;
};

} // namespace forge::execution
