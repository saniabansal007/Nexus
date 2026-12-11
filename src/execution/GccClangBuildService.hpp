#pragma once

#include "execution/CompilerConfig.hpp"
#include "execution/IBuildService.hpp"

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace forge::execution {

/// Asynchronous C++ build service invoking GCC or Clang directly (no shell).
class GccClangBuildService final : public IBuildService {
public:
    explicit GccClangBuildService(CompilerConfig config = CompilerConfig::discover());
    ~GccClangBuildService() override;

    [[nodiscard]] bool startBuild(const BuildRequest& request, BuildCallbacks callbacks,
                                  std::string& errorOut) override;
    bool cancelBuild(JobId jobId) override;

private:
    struct ActiveJob {
        std::atomic<bool> cancelRequested{false};
        std::jthread worker;
    };

    void runBuildJob(BuildRequest request, BuildCallbacks callbacks,
                     std::shared_ptr<ActiveJob> job, Timestamp queuedAt);

    CompilerConfig config_;
    std::mutex jobsMutex_;
    std::unordered_map<JobId, std::shared_ptr<ActiveJob>> activeJobs_;
};

} // namespace forge::execution
