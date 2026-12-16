#pragma once

#include "process/ProcessTypes.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <vector>

namespace forge::process {

/// Thread-safe channel for feeding stdin and EOF to a running ProcessRunner child.
class StdinChannel {
public:
    StdinChannel();
    ~StdinChannel();

    StdinChannel(const StdinChannel&) = delete;
    StdinChannel& operator=(const StdinChannel&) = delete;

    void write(std::string_view data);
    void closeEof();

    [[nodiscard]] int wakeupFd() const noexcept;
    void drainWakeup() noexcept;
    [[nodiscard]] std::string takePending(bool& eofRequestedOut);

private:
    void notify() noexcept;

    std::mutex mutex_;
    std::string pending_;
    bool eofRequested_{false};
    int wakeupPipe_[2]{-1, -1};
};

struct ProcessRunRequest {
    static constexpr std::size_t kDefaultMaxCapturedBytes = 1024ULL * 1024ULL;

    std::string executable;
    std::vector<std::string> argv;
    std::filesystem::path workingDirectory;
    std::string stdinData;
    std::chrono::milliseconds timeout{30'000};
    std::size_t maxCapturedBytes{kDefaultMaxCapturedBytes};
    ResourceLimits limits{};
    SandboxPolicy sandbox{};
};

struct ProcessRunResult {
    bool launched{false};
    bool exitedNormally{false};
    int exitCode{-1};
    int termSignal{0};
    bool timedOut{false};
    bool cancelled{false};
    bool outputFlooded{false};
    bool stdoutTruncated{false};
    bool stderrTruncated{false};
    pid_t rootPid{-1};
    pid_t processGroupId{-1};
    int execErrno{0};
    std::string launchError;
    std::string stdoutText;
    std::string stderrText;
};

/// Executes a child process directly via fork + execvp (never a shell),
/// optionally inside a bubblewrap + seccomp + rlimit sandbox.
class ProcessRunner {
public:
    using StreamCallback = std::function<void(std::string_view)>;

    [[nodiscard]] static ProcessRunResult run(const ProcessRunRequest& request,
                                              std::atomic<bool>* cancelFlag = nullptr,
                                              StreamCallback onStdout = {},
                                              StreamCallback onStderr = {},
                                              StdinChannel* interactiveStdin = nullptr);
};

} // namespace forge::process
