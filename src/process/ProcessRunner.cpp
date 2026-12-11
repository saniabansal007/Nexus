#include "process/ProcessRunner.hpp"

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

bool readPipeChunk(int fd, std::string& accumulator, bool& eofReached,
                   const ProcessRunner::StreamCallback& cb) {
    std::array<char, 4096> buf{};
    const ssize_t n = ::read(fd, buf.data(), buf.size());
    if (n > 0) {
        const std::string_view view(buf.data(), static_cast<std::size_t>(n));
        accumulator.append(view);
        if (cb) {
            cb(view);
        }
        return true;
    }
    if (n == 0) {
        eofReached = true;
        return true;
    }
    return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
}

void terminateProcessGroup(pid_t pid) noexcept {
    if (pid <= 0) {
        return;
    }
    ::kill(-pid, SIGTERM);
    int status = 0;
    for (int i = 0; i < 20; ++i) {
        const pid_t w = ::waitpid(pid, &status, WNOHANG);
        if (w == pid || (w < 0 && errno == ECHILD)) {
            return;
        }
        ::usleep(10'000);
    }
    ::kill(-pid, SIGKILL);
}

} // namespace

ProcessRunResult ProcessRunner::run(const ProcessRunRequest& request,
                                    std::atomic<bool>* cancelFlag,
                                    StreamCallback onStdout,
                                    StreamCallback onStderr) {
    ProcessRunResult result;
    if (request.executable.empty() || request.argv.empty()) {
        result.launchError = "Empty executable or argument vector.";
        return result;
    }

    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};
    int execErrPipe[2] = {-1, -1};

    if (::pipe2(outPipe, O_CLOEXEC) != 0 || ::pipe2(errPipe, O_CLOEXEC) != 0 ||
        ::pipe2(execErrPipe, O_CLOEXEC) != 0) {
        result.launchError = std::string("pipe2 failed: ") + std::strerror(errno);
        closeFd(outPipe[0]);
        closeFd(outPipe[1]);
        closeFd(errPipe[0]);
        closeFd(errPipe[1]);
        closeFd(execErrPipe[0]);
        closeFd(execErrPipe[1]);
        return result;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        result.launchError = std::string("fork failed: ") + std::strerror(errno);
        closeFd(outPipe[0]);
        closeFd(outPipe[1]);
        closeFd(errPipe[0]);
        closeFd(errPipe[1]);
        closeFd(execErrPipe[0]);
        closeFd(execErrPipe[1]);
        return result;
    }

    if (pid == 0) {
        // Put child in its own process group so timeout/cancel can signal the entire group.
        ::setpgid(0, 0);

        closeFd(outPipe[0]);
        closeFd(errPipe[0]);
        closeFd(execErrPipe[0]);

        if (::dup2(outPipe[1], STDOUT_FILENO) < 0 || ::dup2(errPipe[1], STDERR_FILENO) < 0) {
            const int err = errno;
            const ssize_t ignored = ::write(execErrPipe[1], &err, sizeof(err));
            (void)ignored;
            ::_exit(126);
        }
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

        // Only reached when execvp fails; report exact errno back to parent.
        const int err = errno;
        const ssize_t ignored = ::write(execErrPipe[1], &err, sizeof(err));
        (void)ignored;
        ::_exit(127);
    }

    // Parent: close write ends.
    closeFd(outPipe[1]);
    closeFd(errPipe[1]);
    closeFd(execErrPipe[1]);

    // Check if execvp failed immediately (execErrPipe closes on successful exec via O_CLOEXEC).
    int childExecErrno = 0;
    const ssize_t errRead = ::read(execErrPipe[0], &childExecErrno, sizeof(childExecErrno));
    closeFd(execErrPipe[0]);
    if (errRead > 0 && childExecErrno != 0) {
        int status = 0;
        while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        closeFd(outPipe[0]);
        closeFd(errPipe[0]);
        result.launched = false;
        result.execErrno = childExecErrno;
        result.launchError = std::strerror(childExecErrno);
        return result;
    }

    result.launched = true;

    const auto deadline = std::chrono::steady_clock::now() + request.timeout;
    bool outEof = false;
    bool errEof = false;

    while (!outEof || !errEof) {
        if (cancelFlag != nullptr && cancelFlag->load(std::memory_order_acquire)) {
            result.cancelled = true;
            terminateProcessGroup(pid);
            break;
        }

        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            result.timedOut = true;
            terminateProcessGroup(pid);
            break;
        }

        const auto remainingMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const int pollMs = static_cast<int>(std::min<long long>(remainingMs, 50));

        std::array<pollfd, 2> fds{{
            {.fd = outEof ? -1 : outPipe[0], .events = POLLIN, .revents = 0},
            {.fd = errEof ? -1 : errPipe[0], .events = POLLIN, .revents = 0},
        }};

        const int ready = ::poll(fds.data(), fds.size(), pollMs);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        if (!outEof && (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            readPipeChunk(outPipe[0], result.stdoutText, outEof, onStdout);
        }
        if (!errEof && (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            readPipeChunk(errPipe[0], result.stderrText, errEof, onStderr);
        }
    }

    closeFd(outPipe[0]);
    closeFd(errPipe[0]);

    int status = 0;
    pid_t waited = -1;
    do {
        waited = ::waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);

    if (waited == pid) {
        if (WIFEXITED(status)) {
            result.exitedNormally = true;
            result.exitCode = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            result.termSignal = WTERMSIG(status);
        }
    }

    return result;
}

} // namespace forge::process
