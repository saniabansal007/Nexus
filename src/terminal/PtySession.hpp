#pragma once

#include "terminal/TerminalConfig.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <thread>

namespace forge::terminal {

/// Manages an interactive Linux PTY master/slave pair and shell child process.
/// All blocking I/O runs on a dedicated background reader thread.
class PtySession {
public:
    using OutputCallback = std::function<void(std::string_view)>;
    using ExitCallback = std::function<void(int exitCode, int termSignal)>;

    PtySession() = default;
    ~PtySession();

    PtySession(const PtySession&) = delete;
    PtySession& operator=(const PtySession&) = delete;

    [[nodiscard]] bool start(const TerminalConfig& config, OutputCallback onOutput,
                             ExitCallback onExit, std::string& errorOut);

    bool writeInput(std::string_view data);
    bool resize(std::uint16_t columns, std::uint16_t rows);
    void stop();

    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] pid_t childPid() const noexcept;

private:
    void readerLoop(std::stop_token stopToken);
    void closeMasterFd() noexcept;
    void closeWakeupPipe() noexcept;

    std::atomic<bool> running_{false};
    std::atomic<pid_t> childPid_{-1};

    mutable std::mutex writeMutex_;
    int masterFd_{-1};
    int wakeupPipe_[2]{-1, -1};

    OutputCallback onOutput_;
    ExitCallback onExit_;
    std::jthread readerThread_;
};

} // namespace forge::terminal
