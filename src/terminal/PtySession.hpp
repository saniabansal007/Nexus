#pragma once

#include "terminal/TerminalConfig.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <thread>

namespace forge::terminal {

struct PtyExitInfo {
    int exitCode{0};
    int termSignal{0};
    bool timedOut{false};
    bool cancelled{false};
};

struct ForegroundJobResult {
    bool timedOut{false};
    bool cancelled{false};
};

/// Manages an interactive Linux PTY master/slave pair and persistent shell child process.
/// Supports supervising foreground commands via tcgetpgrp() without terminating the shell.
class PtySession {
public:
    using OutputCallback = std::function<void(std::string_view)>;
    using ExitCallback = std::function<void(const PtyExitInfo&)>;
    using ForegroundCallback = std::function<void(const ForegroundJobResult&)>;

    PtySession() = default;
    ~PtySession();

    PtySession(const PtySession&) = delete;
    PtySession& operator=(const PtySession&) = delete;

    [[nodiscard]] bool start(const TerminalConfig& config, OutputCallback onOutput,
                             ExitCallback onExit, std::string& errorOut);

    bool writeInput(std::string_view data);
    bool runForegroundCommand(std::string_view commandLine, std::chrono::milliseconds timeout,
                              ForegroundCallback onFinished);
    bool cancelForegroundCommand();
    bool resize(std::uint16_t columns, std::uint16_t rows);
    void stop();

    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] bool hasActiveForegroundJob() const noexcept;
    [[nodiscard]] pid_t childPid() const noexcept;

private:
    void readerLoop(std::stop_token stopToken, std::chrono::milliseconds timeout);
    void checkForegroundJob();
    void closeMasterFd() noexcept;
    void closeWakeupPipe() noexcept;

    std::atomic<bool> running_{false};
    std::atomic<bool> cancelRequested_{false};
    std::atomic<pid_t> childPid_{-1};

    mutable std::mutex writeMutex_;
    int masterFd_{-1};
    int wakeupPipe_[2]{-1, -1};

    mutable std::mutex fgMutex_;
    bool fgActive_{false};
    bool fgSeenChildPgid_{false};
    bool fgCancelRequested_{false};
    std::chrono::steady_clock::time_point fgDeadline_{};
    bool fgHasTimeout_{false};
    ForegroundCallback fgOnFinished_;

    OutputCallback onOutput_;
    ExitCallback onExit_;
    std::jthread readerThread_;
};

} // namespace forge::terminal
