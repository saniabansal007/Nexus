#include "process/ProcessRunner.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace forge::process {

namespace {

void closeFd(int& fd) noexcept {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

void setNonBlocking(int fd) noexcept {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
}

void appendBounded(std::string& accumulator, std::string_view chunk, std::size_t limit,
                   bool& truncatedFlag) {
    if (accumulator.size() >= limit) {
        if (!chunk.empty()) {
            truncatedFlag = true;
        }
        return;
    }
    const std::size_t remaining = limit - accumulator.size();
    if (chunk.size() > remaining) {
        accumulator.append(chunk.substr(0, remaining));
        truncatedFlag = true;
    } else {
        accumulator.append(chunk);
    }
}

bool readPipeChunk(int fd, std::string& accumulator, std::size_t maxBytes, bool& truncatedFlag,
                   bool& eofReached, const ProcessRunner::StreamCallback& cb) {
    std::array<char, 4096> buf{};
    for (;;) {
        const ssize_t n = ::read(fd, buf.data(), buf.size());
        if (n > 0) {
            const std::string_view view(buf.data(), static_cast<std::size_t>(n));
            appendBounded(accumulator, view, maxBytes, truncatedFlag);
            if (cb) {
                cb(view);
            }
            continue;
        }
        if (n == 0) {
            eofReached = true;
            return true;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return true;
        }
        eofReached = true;
        return false;
    }
}

bool processGroupHasLiveMembers(pid_t pgid) noexcept {
    if (pgid <= 0) {
        return false;
    }
    return ::kill(-pgid, 0) == 0 || errno == EPERM;
}

void terminateProcessGroup(pid_t pid, int& outWaitStatus, bool& outReapedDirectChild) noexcept {
    if (pid <= 0) {
        return;
    }

    // Check if direct child already exited before sending SIGTERM.
    if (!outReapedDirectChild) {
        const pid_t already = ::waitpid(pid, &outWaitStatus, WNOHANG);
        if (already == pid) {
            outReapedDirectChild = true;
        }
    }

    // Always signal the entire process group (-pid), even if the direct child exited,
    // so grandchildren cannot survive as orphans.
    ::kill(-pid, SIGTERM);
    for (int i = 0; i < 20; ++i) {
        if (!outReapedDirectChild) {
            const pid_t w = ::waitpid(pid, &outWaitStatus, WNOHANG);
            if (w == pid || (w < 0 && errno == ECHILD)) {
                outReapedDirectChild = true;
            }
        }
        if (outReapedDirectChild && !processGroupHasLiveMembers(pid)) {
            return;
        }
        ::usleep(10'000);
    }

    ::kill(-pid, SIGKILL);
    if (!outReapedDirectChild) {
        pid_t w = -1;
        do {
            w = ::waitpid(pid, &outWaitStatus, 0);
        } while (w < 0 && errno == EINTR);
        if (w == pid || (w < 0 && errno == ECHILD)) {
            outReapedDirectChild = true;
        }
    }
}

} // namespace

StdinChannel::StdinChannel() {
    if (::pipe2(wakeupPipe_, O_CLOEXEC | O_NONBLOCK) != 0) {
        wakeupPipe_[0] = -1;
        wakeupPipe_[1] = -1;
    }
}

StdinChannel::~StdinChannel() {
    closeFd(wakeupPipe_[0]);
    closeFd(wakeupPipe_[1]);
}

void StdinChannel::write(std::string_view data) {
    if (data.empty()) {
        return;
    }
    {
        std::scoped_lock lock(mutex_);
        if (eofRequested_) {
            return;
        }
        pending_.append(data);
    }
    notify();
}

void StdinChannel::closeEof() {
    {
        std::scoped_lock lock(mutex_);
        eofRequested_ = true;
    }
    notify();
}

int StdinChannel::wakeupFd() const noexcept {
    return wakeupPipe_[0];
}

void StdinChannel::drainWakeup() noexcept {
    if (wakeupPipe_[0] < 0) {
        return;
    }
    std::array<char, 64> discard{};
    while (::read(wakeupPipe_[0], discard.data(), discard.size()) > 0) {}
}

std::string StdinChannel::takePending(bool& eofRequestedOut) {
    std::scoped_lock lock(mutex_);
    eofRequestedOut = eofRequested_;
    std::string out;
    out.swap(pending_);
    return out;
}

void StdinChannel::notify() noexcept {
    if (wakeupPipe_[1] >= 0) {
        const char b = 1;
        const ssize_t ignored = ::write(wakeupPipe_[1], &b, 1);
        (void)ignored;
    }
}

ProcessRunResult ProcessRunner::run(const ProcessRunRequest& request,
                                    std::atomic<bool>* cancelFlag,
                                    StreamCallback onStdout,
                                    StreamCallback onStderr,
                                    StdinChannel* interactiveStdin) {
    ProcessRunResult result;
    if (request.executable.empty() || request.argv.empty()) {
        result.launchError = "Empty executable or argument vector.";
        return result;
    }

    int inPipe[2] = {-1, -1};
    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};
    int execErrPipe[2] = {-1, -1};

    auto closeAllPipes = [&]() noexcept {
        closeFd(inPipe[0]);
        closeFd(inPipe[1]);
        closeFd(outPipe[0]);
        closeFd(outPipe[1]);
        closeFd(errPipe[0]);
        closeFd(errPipe[1]);
        closeFd(execErrPipe[0]);
        closeFd(execErrPipe[1]);
    };

    if (::pipe2(inPipe, O_CLOEXEC) != 0 || ::pipe2(outPipe, O_CLOEXEC) != 0 ||
        ::pipe2(errPipe, O_CLOEXEC) != 0 || ::pipe2(execErrPipe, O_CLOEXEC) != 0) {
        result.launchError = std::string("pipe2 failed: ") + std::strerror(errno);
        closeAllPipes();
        return result;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        result.launchError = std::string("fork failed: ") + std::strerror(errno);
        closeAllPipes();
        return result;
    }

    if (pid == 0) {
        ::setpgid(0, 0);

        closeFd(inPipe[1]);
        closeFd(outPipe[0]);
        closeFd(errPipe[0]);
        closeFd(execErrPipe[0]);

        if (::dup2(inPipe[0], STDIN_FILENO) < 0 || ::dup2(outPipe[1], STDOUT_FILENO) < 0 ||
            ::dup2(errPipe[1], STDERR_FILENO) < 0) {
            const int err = errno;
            const ssize_t ignored = ::write(execErrPipe[1], &err, sizeof(err));
            (void)ignored;
            ::_exit(126);
        }
        closeFd(inPipe[0]);
        closeFd(outPipe[1]);
        closeFd(errPipe[1]);

        if (!request.workingDirectory.empty()) {
            if (::chdir(request.workingDirectory.c_str()) != 0) {
                const int err = errno;
                const ssize_t ignored = ::write(execErrPipe[1], &err, sizeof(err));
                (void)ignored;
                ::_exit(126);
            }
        }

        std::vector<std::string> mutableArgs = request.argv;
        std::vector<char*> cArgs;
        cArgs.reserve(mutableArgs.size() + 1);
        for (auto& arg : mutableArgs) {
            cArgs.push_back(arg.data());
        }
        cArgs.push_back(nullptr);

        ::execvp(request.executable.c_str(), cArgs.data());

        const int err = errno;
        const ssize_t ignored = ::write(execErrPipe[1], &err, sizeof(err));
        (void)ignored;
        ::_exit(127);
    }

    // Parent: ensure child is placed in its own process group (race-free with child setpgid).
    ::setpgid(pid, pid);

    closeFd(inPipe[0]);
    closeFd(outPipe[1]);
    closeFd(errPipe[1]);
    closeFd(execErrPipe[1]);

    int childExecErrno = 0;
    const ssize_t errRead = ::read(execErrPipe[0], &childExecErrno, sizeof(childExecErrno));
    closeFd(execErrPipe[0]);
    if (errRead > 0 && childExecErrno != 0) {
        int status = 0;
        while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        closeFd(inPipe[1]);
        closeFd(outPipe[0]);
        closeFd(errPipe[0]);
        result.launched = false;
        result.execErrno = childExecErrno;
        result.launchError = std::strerror(childExecErrno);
        return result;
    }

    result.launched = true;
    result.rootPid = pid;
    result.processGroupId = pid;
    setNonBlocking(outPipe[0]);
    setNonBlocking(errPipe[0]);

    std::string stdinBuffer = request.stdinData;
    std::size_t stdinOffset = 0;
    bool stdinEofRequested = (interactiveStdin == nullptr);

    if (stdinBuffer.empty() && stdinEofRequested) {
        closeFd(inPipe[1]);
    } else {
        setNonBlocking(inPipe[1]);
    }

    const auto deadline = std::chrono::steady_clock::now() + request.timeout;
    bool outEof = false;
    bool errEof = false;
    int waitStatus = 0;
    bool reapedDirectChild = false;

    while (!outEof || !errEof) {
        if (!reapedDirectChild) {
            const pid_t w = ::waitpid(pid, &waitStatus, WNOHANG);
            if (w == pid) {
                reapedDirectChild = true;
            }
        }

        if (cancelFlag != nullptr && cancelFlag->load(std::memory_order_acquire)) {
            // If the direct child already exited cleanly and pipes are drained, avoid
            // misreporting a completed process as cancelled.
            if (reapedDirectChild && !processGroupHasLiveMembers(pid)) {
                // Let the loop drain any remaining buffered pipe output and finish.
            } else {
                result.cancelled = true;
                terminateProcessGroup(pid, waitStatus, reapedDirectChild);
                break;
            }
        }

        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            result.timedOut = true;
            terminateProcessGroup(pid, waitStatus, reapedDirectChild);
            break;
        }

        if (interactiveStdin != nullptr && inPipe[1] >= 0) {
            bool chEof = false;
            std::string more = interactiveStdin->takePending(chEof);
            if (!more.empty()) {
                stdinBuffer.append(more);
            }
            if (chEof) {
                stdinEofRequested = true;
                if (stdinOffset >= stdinBuffer.size()) {
                    closeFd(inPipe[1]);
                }
            }
        }

        const auto remainingMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const int pollMs = static_cast<int>(std::min<long long>(remainingMs, 50));

        const bool wantStdinWrite = (inPipe[1] >= 0) && (stdinOffset < stdinBuffer.size());
        const int wakeupFd =
            (interactiveStdin != nullptr && inPipe[1] >= 0) ? interactiveStdin->wakeupFd() : -1;

        std::array<pollfd, 4> fds{{
            {.fd = outEof ? -1 : outPipe[0], .events = POLLIN, .revents = 0},
            {.fd = errEof ? -1 : errPipe[0], .events = POLLIN, .revents = 0},
            {.fd = wantStdinWrite ? inPipe[1] : -1, .events = POLLOUT, .revents = 0},
            {.fd = wakeupFd, .events = POLLIN, .revents = 0},
        }};

        const int ready = ::poll(fds.data(), fds.size(), pollMs);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        if (wakeupFd >= 0 && (fds[3].revents & POLLIN) != 0) {
            interactiveStdin->drainWakeup();
        }
        if (!outEof && (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            readPipeChunk(outPipe[0], result.stdoutText, request.maxCapturedBytes,
                          result.stdoutTruncated, outEof, onStdout);
        }
        if (!errEof && (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            readPipeChunk(errPipe[0], result.stderrText, request.maxCapturedBytes,
                          result.stderrTruncated, errEof, onStderr);
        }
        if (wantStdinWrite && (fds[2].revents & (POLLOUT | POLLERR | POLLHUP)) != 0) {
            if ((fds[2].revents & (POLLERR | POLLHUP)) != 0) {
                closeFd(inPipe[1]);
            } else {
                const char* ptr = stdinBuffer.data() + stdinOffset;
                const std::size_t left = stdinBuffer.size() - stdinOffset;
                const ssize_t wrote = ::write(inPipe[1], ptr, left);
                if (wrote > 0) {
                    stdinOffset += static_cast<std::size_t>(wrote);
                    if (stdinOffset >= stdinBuffer.size()) {
                        stdinBuffer.clear();
                        stdinOffset = 0;
                        if (stdinEofRequested) {
                            closeFd(inPipe[1]);
                        }
                    }
                } else if (wrote < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
                    closeFd(inPipe[1]);
                }
            }
        }
    }

    closeFd(inPipe[1]);
    closeFd(outPipe[0]);
    closeFd(errPipe[0]);

    if (!reapedDirectChild) {
        pid_t waited = -1;
        do {
            waited = ::waitpid(pid, &waitStatus, 0);
        } while (waited < 0 && errno == EINTR);
        if (waited == pid) {
            reapedDirectChild = true;
        }
    }

    // Ensure no orphaned descendants remain in the process group after the direct child exits.
    if (processGroupHasLiveMembers(pid)) {
        terminateProcessGroup(pid, waitStatus, reapedDirectChild);
    }

    if (reapedDirectChild) {
        if (WIFEXITED(waitStatus)) {
            result.exitedNormally = true;
            result.exitCode = WEXITSTATUS(waitStatus);
        } else if (WIFSIGNALED(waitStatus)) {
            result.termSignal = WTERMSIG(waitStatus);
        }
    }

    return result;
}

} // namespace forge::process
