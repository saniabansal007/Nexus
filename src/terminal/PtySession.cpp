#include "terminal/PtySession.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace forge::terminal {

namespace {

void setNonBlockingAndCloexec(int fd) noexcept {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    const int fdFlags = ::fcntl(fd, F_GETFD, 0);
    if (fdFlags >= 0) {
        ::fcntl(fd, F_SETFD, fdFlags | FD_CLOEXEC);
    }
}

bool processGroupHasLiveMembers(pid_t pgid) noexcept {
    if (pgid <= 0) {
        return false;
    }
    return ::kill(-pgid, 0) == 0 || errno == EPERM;
}

void killForegroundGroup(pid_t fgPgid) noexcept {
    if (fgPgid <= 0) {
        return;
    }
    ::kill(-fgPgid, SIGTERM);
    for (int i = 0; i < 20; ++i) {
        if (!processGroupHasLiveMembers(fgPgid)) {
            return;
        }
        ::usleep(10'000);
    }
    ::kill(-fgPgid, SIGKILL);
}

void terminateProcessGroup(pid_t pid, int& outStatus, bool& outReaped) noexcept {
    if (pid <= 0) {
        return;
    }
    if (!outReaped) {
        const pid_t already = ::waitpid(pid, &outStatus, WNOHANG);
        if (already == pid) {
            outReaped = true;
        }
    }

    ::kill(-pid, SIGHUP);
    ::kill(-pid, SIGTERM);
    for (int i = 0; i < 30; ++i) {
        if (!outReaped) {
            const pid_t w = ::waitpid(pid, &outStatus, WNOHANG);
            if (w == pid || (w < 0 && errno == ECHILD)) {
                outReaped = true;
            }
        }
        if (outReaped && !processGroupHasLiveMembers(pid)) {
            return;
        }
        ::usleep(10'000);
    }

    ::kill(-pid, SIGKILL);
    if (!outReaped) {
        pid_t w = -1;
        do {
            w = ::waitpid(pid, &outStatus, 0);
        } while (w < 0 && errno == EINTR);
        if (w == pid || (w < 0 && errno == ECHILD)) {
            outReaped = true;
        }
    }
}

} // namespace

PtySession::~PtySession() {
    stop();
}

bool PtySession::start(const TerminalConfig& config, OutputCallback onOutput, ExitCallback onExit,
                       std::string& errorOut) {
    stop();

    if (::pipe2(wakeupPipe_, O_CLOEXEC | O_NONBLOCK) != 0) {
        errorOut = std::string("pipe2 failed: ") + std::strerror(errno);
        return false;
    }

    winsize ws{};
    ws.ws_col = config.columns > 0 ? config.columns : 80;
    ws.ws_row = config.rows > 0 ? config.rows : 24;

    int masterFd = -1;
    int slaveFd = -1;
    if (::openpty(&masterFd, &slaveFd, nullptr, nullptr, &ws) != 0) {
        errorOut = std::string("openpty failed: ") + std::strerror(errno);
        closeWakeupPipe();
        return false;
    }

    setNonBlockingAndCloexec(masterFd);

    const bool hasCustomCommand = !config.commandArgs.empty();
    const std::string executable =
        hasCustomCommand
            ? config.commandArgs.front()
            : (config.shellPath.empty() ? TerminalConfig::withDefaultShell().shellPath
                                        : config.shellPath);

    const pid_t pid = ::fork();
    if (pid < 0) {
        errorOut = std::string("fork failed: ") + std::strerror(errno);
        ::close(masterFd);
        ::close(slaveFd);
        closeWakeupPipe();
        return false;
    }

    if (pid == 0) {
        ::close(masterFd);
        ::close(wakeupPipe_[0]);
        ::close(wakeupPipe_[1]);

        if (::setsid() < 0) {
            ::_exit(125);
        }
        if (::ioctl(slaveFd, TIOCSCTTY, 0) < 0) {
            ::_exit(125);
        }

        ::dup2(slaveFd, STDIN_FILENO);
        ::dup2(slaveFd, STDOUT_FILENO);
        ::dup2(slaveFd, STDERR_FILENO);
        if (slaveFd > STDERR_FILENO) {
            ::close(slaveFd);
        }

        if (!config.workingDirectory.empty()) {
            std::error_code ec;
            if (std::filesystem::is_directory(config.workingDirectory, ec)) {
                if (::chdir(config.workingDirectory.c_str()) != 0) {
                    // Keep inherited cwd if chdir fails.
                }
            }
        }

        ::setenv("TERM", "xterm-256color", 1);

        if (hasCustomCommand) {
            std::vector<std::string> mutableArgs = config.commandArgs;
            std::vector<char*> cArgs;
            cArgs.reserve(mutableArgs.size() + 1);
            for (auto& arg : mutableArgs) {
                cArgs.push_back(arg.data());
            }
            cArgs.push_back(nullptr);
            ::execvp(executable.c_str(), cArgs.data());
        } else {
            std::string shellArg = executable;
            std::string interactiveFlag = "-i";
            char* const argv[] = {shellArg.data(), interactiveFlag.data(), nullptr};
            ::execvp(executable.c_str(), argv);
        }
        ::_exit(127);
    }

    ::close(slaveFd);

    masterFd_ = masterFd;
    cancelRequested_.store(false, std::memory_order_release);
    childPid_.store(pid, std::memory_order_release);
    onOutput_ = std::move(onOutput);
    onExit_ = std::move(onExit);
    running_.store(true, std::memory_order_release);

    const auto timeout = config.timeout;
    readerThread_ = std::jthread([this, timeout](std::stop_token token) {
        readerLoop(token, timeout);
    });
    return true;
}

bool PtySession::writeInput(std::string_view data) {
    if (!running_.load(std::memory_order_acquire) || data.empty()) {
        return false;
    }

    std::scoped_lock lock(writeMutex_);
    if (masterFd_ < 0) {
        return false;
    }

    std::size_t written = 0;
    while (written < data.size()) {
        const ssize_t n =
            ::write(masterFd_, data.data() + written, data.size() - written);
        if (n > 0) {
            written += static_cast<std::size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            pollfd pfd{.fd = masterFd_, .events = POLLOUT, .revents = 0};
            if (::poll(&pfd, 1, 200) <= 0) {
                return false;
            }
            continue;
        }
        return false;
    }
    return true;
}

bool PtySession::runForegroundCommand(std::string_view commandLine,
                                      std::chrono::milliseconds timeout,
                                      ForegroundCallback onFinished) {
    if (!running_.load(std::memory_order_acquire) || commandLine.empty()) {
        return false;
    }

    {
        std::scoped_lock lock(fgMutex_);
        fgActive_ = true;
        fgSeenChildPgid_ = false;
        fgCancelRequested_ = false;
        fgHasTimeout_ = timeout.count() > 0;
        fgDeadline_ = std::chrono::steady_clock::now() + timeout;
        fgOnFinished_ = std::move(onFinished);
    }

    std::string payload(commandLine);
    if (payload.back() != '\n') {
        payload.push_back('\n');
    }
    if (!writeInput(payload)) {
        std::scoped_lock lock(fgMutex_);
        fgActive_ = false;
        fgOnFinished_ = {};
        return false;
    }

    if (wakeupPipe_[1] >= 0) {
        const char b = 2;
        const ssize_t ignored = ::write(wakeupPipe_[1], &b, 1);
        (void)ignored;
    }
    return true;
}

bool PtySession::cancelForegroundCommand() {
    if (!running_.load(std::memory_order_acquire)) {
        return false;
    }
    {
        std::scoped_lock lock(fgMutex_);
        if (!fgActive_) {
            return false;
        }
        fgCancelRequested_ = true;
    }
    if (wakeupPipe_[1] >= 0) {
        const char b = 2;
        const ssize_t ignored = ::write(wakeupPipe_[1], &b, 1);
        (void)ignored;
    }
    return true;
}

bool PtySession::resize(std::uint16_t columns, std::uint16_t rows) {
    std::scoped_lock lock(writeMutex_);
    if (masterFd_ < 0 || columns == 0 || rows == 0) {
        return false;
    }
    winsize ws{};
    ws.ws_col = columns;
    ws.ws_row = rows;
    return ::ioctl(masterFd_, TIOCSWINSZ, &ws) == 0;
}

void PtySession::stop() {
    {
        std::scoped_lock lock(fgMutex_);
        fgActive_ = false;
        fgOnFinished_ = {};
    }

    cancelRequested_.store(true, std::memory_order_release);
    const pid_t pid = childPid_.exchange(-1, std::memory_order_acq_rel);
    int status = 0;
    bool reaped = false;
    if (pid > 0) {
        terminateProcessGroup(pid, status, reaped);
    }

    closeMasterFd();

    if (readerThread_.joinable()) {
        readerThread_.request_stop();
        if (wakeupPipe_[1] >= 0) {
            const char byte = 1;
            const ssize_t ignored = ::write(wakeupPipe_[1], &byte, 1);
            (void)ignored;
        }
        readerThread_.join();
    }

    closeWakeupPipe();
    running_.store(false, std::memory_order_release);
}

bool PtySession::isRunning() const noexcept {
    return running_.load(std::memory_order_acquire);
}

bool PtySession::hasActiveForegroundJob() const noexcept {
    std::scoped_lock lock(fgMutex_);
    return fgActive_;
}

pid_t PtySession::childPid() const noexcept {
    return childPid_.load(std::memory_order_acquire);
}

void PtySession::checkForegroundJob() {
    ForegroundCallback cb;
    ForegroundJobResult res{};
    bool shouldNotify = false;

    const pid_t shellPid = childPid_.load(std::memory_order_acquire);
    int fd = -1;
    {
        std::scoped_lock lock(writeMutex_);
        fd = masterFd_;
    }

    if (shellPid <= 0 || fd < 0) {
        return;
    }

    const pid_t fgPgid = ::tcgetpgrp(fd);
    const auto now = std::chrono::steady_clock::now();

    {
        std::scoped_lock lock(fgMutex_);
        if (!fgActive_) {
            return;
        }

        if (fgPgid > 0 && fgPgid != shellPid) {
            fgSeenChildPgid_ = true;
        } else if (fgSeenChildPgid_ && fgPgid == shellPid) {
            // Foreground command finished naturally before timeout/cancel.
            fgActive_ = false;
            cb = std::move(fgOnFinished_);
            shouldNotify = true;
        }

        if (!shouldNotify && fgCancelRequested_) {
            if (fgPgid > 0 && fgPgid != shellPid) {
                killForegroundGroup(fgPgid);
                res.cancelled = true;
            }
            fgActive_ = false;
            cb = std::move(fgOnFinished_);
            shouldNotify = true;
        } else if (!shouldNotify && fgHasTimeout_ && now >= fgDeadline_) {
            if (fgPgid > 0 && fgPgid != shellPid) {
                killForegroundGroup(fgPgid);
                res.timedOut = true;
            }
            fgActive_ = false;
            cb = std::move(fgOnFinished_);
            shouldNotify = true;
        }
    }

    if (shouldNotify && cb) {
        cb(res);
    }
}

void PtySession::readerLoop(std::stop_token stopToken, std::chrono::milliseconds timeout) {
    std::array<char, 4096> buffer{};
    PtyExitInfo exitInfo{};
    int status = 0;
    bool reaped = false;

    const bool hasTimeout = timeout.count() > 0;
    const auto deadline = std::chrono::steady_clock::now() + timeout;

    while (!stopToken.stop_requested()) {
        checkForegroundJob();

        int pollMs = -1;
        if (hasActiveForegroundJob()) {
            pollMs = 25;
        }
        if (hasTimeout) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                exitInfo.timedOut = true;
                const pid_t pid = childPid_.exchange(-1, std::memory_order_acq_rel);
                if (pid > 0) {
                    terminateProcessGroup(pid, status, reaped);
                }
                break;
            }
            const auto rem =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
            const int bounded = static_cast<int>(std::min<long long>(rem, 50));
            pollMs = (pollMs < 0) ? bounded : std::min(pollMs, bounded);
        }

        std::array<pollfd, 2> fds{{
            {.fd = masterFd_, .events = POLLIN, .revents = 0},
            {.fd = wakeupPipe_[0], .events = POLLIN, .revents = 0},
        }};

        const int ready = ::poll(fds.data(), fds.size(), pollMs);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        if ((fds[1].revents & POLLIN) != 0) {
            std::array<char, 32> wakeBytes{};
            bool stopRequested = false;
            for (;;) {
                const ssize_t wn = ::read(wakeupPipe_[0], wakeBytes.data(), wakeBytes.size());
                if (wn > 0) {
                    for (ssize_t i = 0; i < wn; ++i) {
                        if (wakeBytes[static_cast<std::size_t>(i)] == 1) {
                            stopRequested = true;
                        }
                    }
                    continue;
                }
                break;
            }
            if (stopRequested) {
                break;
            }
            checkForegroundJob();
        }

        if ((fds[0].revents & POLLIN) != 0) {
            for (;;) {
                const ssize_t n = ::read(masterFd_, buffer.data(), buffer.size());
                if (n > 0) {
                    if (onOutput_) {
                        onOutput_(std::string_view(buffer.data(), static_cast<std::size_t>(n)));
                    }
                    continue;
                }
                if (n == 0) {
                    goto done;
                }
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                }
                goto done;
            }
        }

        if ((fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
            break;
        }
    }

done:
    if (!stopToken.stop_requested()) {
        const pid_t pid = childPid_.exchange(-1, std::memory_order_acq_rel);
        if (pid > 0) {
            if (!reaped) {
                pid_t waited = -1;
                do {
                    waited = ::waitpid(pid, &status, 0);
                } while (waited < 0 && errno == EINTR);
                if (waited == pid) {
                    reaped = true;
                }
            }
            if (processGroupHasLiveMembers(pid)) {
                terminateProcessGroup(pid, status, reaped);
            }
        }
    }

    if (reaped) {
        if (WIFEXITED(status)) {
            exitInfo.exitCode = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            exitInfo.termSignal = WTERMSIG(status);
        }
    }
    exitInfo.cancelled = cancelRequested_.load(std::memory_order_acquire);

    closeMasterFd();
    running_.store(false, std::memory_order_release);
    if (onExit_) {
        onExit_(exitInfo);
    }
}

void PtySession::closeMasterFd() noexcept {
    std::scoped_lock lock(writeMutex_);
    if (masterFd_ >= 0) {
        ::close(masterFd_);
        masterFd_ = -1;
    }
}

void PtySession::closeWakeupPipe() noexcept {
    if (wakeupPipe_[0] >= 0) {
        ::close(wakeupPipe_[0]);
        wakeupPipe_[0] = -1;
    }
    if (wakeupPipe_[1] >= 0) {
        ::close(wakeupPipe_[1]);
        wakeupPipe_[1] = -1;
    }
}

} // namespace forge::terminal
