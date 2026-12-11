#pragma once

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace forge::process {

struct ProcessRunRequest {
    std::string executable;
    std::vector<std::string> argv;
    std::filesystem::path workingDirectory;
    std::chrono::milliseconds timeout{30'000};
};

struct ProcessRunResult {
    bool launched{false};
    bool exitedNormally{false};
    int exitCode{-1};
    int termSignal{0};
    bool timedOut{false};
    bool cancelled{false};
    int execErrno{0};
    std::string launchError;
    std::string stdoutText;
    std::string stderrText;
};

/// Executes a child process directly via fork + execvp (never a shell),
/// streaming stdout/stderr and enforcing timeout and cancellation.
class ProcessRunner {
public:
    using StreamCallback = std::function<void(std::string_view)>;

    [[nodiscard]] static ProcessRunResult run(const ProcessRunRequest& request,
                                              std::atomic<bool>* cancelFlag = nullptr,
                                              StreamCallback onStdout = {},
                                              StreamCallback onStderr = {});
};

} // namespace forge::process
