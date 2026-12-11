#include "terminal/PtySession.hpp"

#include <array>
#include <cerrno>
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

    const std::string shell =
        config.shellPath.empty() ? TerminalConfig::withDefaultShell().shellPath : config.shellPath;

    const pid_t pid = ::fork();
    if (pid < 0) {
        errorOut = std::string("fork failed: ") + std::strerror(errno);
        ::close(masterFd);
        ::close(slaveFd);
        closeWakeupPipe();
        return false;
    }

    if (pid == 0) {
        // Child process: detach from parent's session and attach slave PTY as controlling tty.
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

        std::string shellArg = shell;
        std::string interactiveFlag = "-i";
        char* const argv[] = {shellArg.data(), interactiveFlag.data(), nullptr};
        ::execvp(shell.c_str(), argv);
        ::_exit(127);
    }

    // Parent process: close slave fd; retain master fd.
    ::close(slaveFd);

    masterFd_ = masterFd;
    childPid_.store(pid, std::memory_order_release);
    onOutput_ = std::move(onOutput);
    onExit_ = std::move(onExit);
    running_.store(true, std::memory_order_release);

    readerThread_ = std::jthread([this](std::stop_token token) { readerLoop(token); });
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
    // Signal and close master PTY fd BEFORE joining readerThread_ so both
    // poll() and the child shell wake up immediately without deadlocking.
    const pid_t pid = childPid_.exchange(-1, std::memory_order_acq_rel);
    if (pid > 0) {
        ::kill(-pid, SIGHUP);
        ::kill(pid, SIGHUP);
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

    if (pid > 0) {
        int status = 0;
        bool reaped = false;
        for (int attempt = 0; attempt < 50; ++attempt) {
            const pid_t w = ::waitpid(pid, &status, WNOHANG);
            if (w == pid || (w < 0 && errno == ECHILD)) {
                reaped = true;
                break;
            }
            ::usleep(10'000);
        }
        if (!reaped) {
            ::kill(-pid, SIGKILL);
            ::kill(pid, SIGKILL);
            while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        }
    }

    running_.store(false, std::memory_order_release);
}

bool PtySession::isRunning() const noexcept {
    return running_.load(std::memory_order_acquire);
}

pid_t PtySession::childPid() const noexcept {
    return childPid_.load(std::memory_order_acquire);
}

void PtySession::readerLoop(std::stop_token stopToken) {
    std::array<char, 4096> buffer{};
    int exitCode = 0;
    int termSignal = 0;

    while (!stopToken.stop_requested()) {
        std::array<pollfd, 2> fds{{
            {.fd = masterFd_, .events = POLLIN, .revents = 0},
            {.fd = wakeupPipe_[0], .events = POLLIN, .revents = 0},
        }};

        const int ready = ::poll(fds.data(), fds.size(), -1);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        if ((fds[1].revents & POLLIN) != 0) {
            break;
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
                // EIO occurs on Linux PTY master when slave closes.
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
            int status = 0;
            pid_t waited = -1;
            do {
                waited = ::waitpid(pid, &status, 0);
            } while (waited < 0 && errno == EINTR);

            if (waited == pid) {
                if (WIFEXITED(status)) {
                    exitCode = WEXITSTATUS(status);
                } else if (WIFSIGNALED(status)) {
                    termSignal = WTERMSIG(status);
                }
            }
        }
    }

    closeMasterFd();
    running_.store(false, std::memory_order_release);
    if (onExit_) {
        onExit_(exitCode, termSignal);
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
