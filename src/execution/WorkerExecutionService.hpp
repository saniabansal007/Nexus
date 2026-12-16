#pragma once

#include "execution/IExecutionService.hpp"

#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace forge::execution {

/// Execution service that delegates jobs to the isolated `forge-execd` worker
/// process over a local-only AF_UNIX socketpair. Fails closed if the worker
/// cannot be launched.
class WorkerExecutionService final : public IExecutionService {
public:
    explicit WorkerExecutionService(std::filesystem::path workerExecutable = {});
    ~WorkerExecutionService() override;

    [[nodiscard]] bool startExecution(const ExecutionRequest& request,
                                      ExecutionCallbacks callbacks,
                                      std::string& errorOut) override;
    bool writeStdin(JobId jobId, std::string_view data) override;
    bool closeStdin(JobId jobId) override;
    bool cancelExecution(JobId jobId) override;

    [[nodiscard]] static std::filesystem::path discoverWorkerExecutable(
        const std::filesystem::path& explicitPath = {});

private:
    struct ActiveWorker {
        int ipcFd{-1};
        pid_t workerPid{-1};
        std::mutex writeMutex;
        std::jthread readerThread;
    };

    void monitorWorker(ExecutionRequest request, ExecutionCallbacks callbacks,
                       std::shared_ptr<ActiveWorker> worker, Timestamp queuedAt);

    std::filesystem::path workerExecutable_;
    std::mutex jobsMutex_;
    std::unordered_map<JobId, std::shared_ptr<ActiveWorker>> activeJobs_;
};

} // namespace forge::execution
