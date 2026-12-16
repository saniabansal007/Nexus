#include "process/CgroupScope.hpp"
#include "process/ProcessRunner.hpp"
#include "process/SeccompFilter.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/resource.h>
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
                   std::size_t& totalOutputBytes, bool& eofReached,
                   const ProcessRunner::StreamCallback& cb) {
    std::array<char, 4096> buf{};
    for (;;) {
        const ssize_t n = ::read(fd, buf.data(), buf.size());
        if (n > 0) {
            const std::size_t count = static_cast<std::size_t>(n);
            totalOutputBytes += count;
            const std::string_view view(buf.data(), count);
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

    if (!outReapedDirectChild) {
        const pid_t already = ::waitpid(pid, &outWaitStatus, WNOHANG);
        if (already == pid) {
            outReapedDirectChild = true;
        }
    }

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

void applyChildRlimits(const ResourceLimits& limits) noexcept {
    auto setLim = [](int resource, rlim_t value) noexcept {
        const rlimit lim{.rlim_cur = value, .rlim_max = value};
        ::setrlimit(resource, &lim);
    };

    setLim(RLIMIT_CORE, 0);
    if (limits.maxCpuSeconds > 0) {
        setLim(RLIMIT_CPU, static_cast<rlim_t>(limits.maxCpuSeconds));
    }
    if (limits.maxFileSizeBytes > 0) {
        setLim(RLIMIT_FSIZE, static_cast<rlim_t>(limits.maxFileSizeBytes));
    }
    if (limits.maxOpenFiles > 0) {
        setLim(RLIMIT_NOFILE, static_cast<rlim_t>(limits.maxOpenFiles));
    }
    if (limits.maxMemoryBytes > 0) {
        setLim(RLIMIT_AS, static_cast<rlim_t>(limits.maxMemoryBytes));
    }
    if (limits.maxProcesses > 0) {
        setLim(RLIMIT_NPROC, static_cast<rlim_t>(limits.maxProcesses));
    }
}

std::string findBwrapExecutable() {
    if (const char* overridePath = std::getenv("FORGE_BWRAP_PATH");
        overridePath != nullptr && overridePath[0] != '\0') {
        if (::access(overridePath, X_OK) == 0) {
            return overridePath;
        }
        return {};
    }
    if (::access("/usr/bin/bwrap", X_OK) == 0) {
        return "/usr/bin/bwrap";
    }
    if (::access("/bin/bwrap", X_OK) == 0) {
        return "/bin/bwrap";
    }
    return {};
}

std::vector<std::string> buildBwrapArgv(const ProcessRunRequest& request, int seccompFd) {
    std::vector<std::string> args;
    args.push_back("bwrap");
    args.push_back("--unshare-all");
    if (request.sandbox.allowNetwork) {
        args.push_back("--share-net");
    }
    args.push_back("--die-with-parent");
    args.push_back("--new-session");
    args.push_back("--clearenv");
    args.push_back("--setenv");
    args.push_back("PATH");
    args.push_back("/usr/bin:/bin");
    args.push_back("--setenv");
    args.push_back("LANG");
    args.push_back("C.UTF-8");
    args.push_back("--setenv");
    args.push_back("TERM");
    args.push_back("dumb");

    args.push_back("--ro-bind");
    args.push_back("/usr");
    args.push_back("/usr");
    args.push_back("--ro-bind-try");
    args.push_back("/lib");
    args.push_back("/lib");
    args.push_back("--ro-bind-try");
    args.push_back("/lib64");
    args.push_back("/lib64");
    args.push_back("--ro-bind-try");
    args.push_back("/bin");
    args.push_back("/bin");
    args.push_back("--ro-bind-try");
    args.push_back("/etc/alternatives");
    args.push_back("/etc/alternatives");
    args.push_back("--ro-bind-try");
    args.push_back("/etc/ld.so.cache");
    args.push_back("/etc/ld.so.cache");
    args.push_back("--proc");
    args.push_back("/proc");
    args.push_back("--dev");
    args.push_back("/dev");
    args.push_back("--tmpfs");
    args.push_back("/tmp");

    args.push_back("--dir");
    args.push_back("/workspace");
    if (!request.sandbox.workspaceRoot.empty()) {
        args.push_back(request.sandbox.workspaceReadOnly ? "--ro-bind" : "--bind");
        args.push_back(request.sandbox.workspaceRoot.string());
        args.push_back("/workspace");
    }

    if (!request.sandbox.writableSubdir.empty() && !request.sandbox.workspaceRoot.empty()) {
        std::error_code ec;
        const auto rel = std::filesystem::relative(
            request.sandbox.writableSubdir, request.sandbox.workspaceRoot, ec);
        if (!ec && !rel.empty() && rel.string().rfind("..", 0) != 0) {
            const std::string sandboxDest =
                (rel == ".") ? "/workspace" : (std::filesystem::path("/workspace") / rel).string();
            args.push_back("--dir");
            args.push_back(sandboxDest);
            args.push_back("--bind");
            args.push_back(request.sandbox.writableSubdir.string());
            args.push_back(sandboxDest);
        }
    }

    std::string chdirTarget = "/workspace";
    if (!request.sandbox.workingSubdir.empty() && request.sandbox.workingSubdir != ".") {
        chdirTarget = (std::filesystem::path("/workspace") / request.sandbox.workingSubdir).string();
    }
    args.push_back("--chdir");
    args.push_back(chdirTarget);

    if (seccompFd >= 0) {
        args.push_back("--seccomp");
        args.push_back(std::to_string(seccompFd));
    }

    args.push_back("--");
    args.push_back(request.executable);
    for (std::size_t i = 1; i < request.argv.size(); ++i) {
        args.push_back(request.argv[i]);
    }
    return args;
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

    std::string targetExecutable = request.executable;
    std::vector<std::string> targetArgv = request.argv;
    int seccompFd = -1;

    if (request.sandbox.enabled) {
        const std::string bwrapPath = findBwrapExecutable();
        if (bwrapPath.empty()) {
            result.launchError = "Sandbox enabled, but bubblewrap (bwrap) was not found.";
            return result;
        }
        if (request.sandbox.enableSeccomp) {
            std::string seccompErr;
            seccompFd = createSeccompBpfFd(seccompErr);
            if (seccompFd < 0) {
                result.launchError = "Failed to initialize seccomp filter: " + seccompErr;
                return result;
            }
        }
        targetExecutable = bwrapPath;
        targetArgv = buildBwrapArgv(request, seccompFd);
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
        closeFd(seccompFd);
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
        ::prctl(PR_SET_PDEATHSIG, SIGKILL);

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

        if (!request.sandbox.enabled && !request.workingDirectory.empty()) {
            if (::chdir(request.workingDirectory.c_str()) != 0) {
                const int err = errno;
                const ssize_t ignored = ::write(execErrPipe[1], &err, sizeof(err));
                (void)ignored;
                ::_exit(126);
            }
        }

        if (request.sandbox.enabled) {
            ::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
        }
        if (request.sandbox.applyResourceLimits) {
            applyChildRlimits(request.limits);
        }

        std::vector<char*> cArgs;
        cArgs.reserve(targetArgv.size() + 1);
        for (auto& arg : targetArgv) {
            cArgs.push_back(arg.data());
        }
        cArgs.push_back(nullptr);

        ::execvp(targetExecutable.c_str(), cArgs.data());

        const int err = errno;
        const ssize_t ignored = ::write(execErrPipe[1], &err, sizeof(err));
        (void)ignored;
        ::_exit(127);
    }

    ::setpgid(pid, pid);
    closeFd(seccompFd);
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

    CgroupScope cgroupScope;
    if (request.sandbox.enabled) {
        std::string cgroupErr;
        if (!cgroupScope.createAndAttach(1, pid, request.limits.maxMemoryBytes,
                                         request.limits.maxProcesses,
                                         request.sandbox.cpuQuotaPercent,
                                         request.sandbox.requireCgroups, cgroupErr)) {
            int dummyStatus = 0;
            bool dummyReaped = false;
            terminateProcessGroup(pid, dummyStatus, dummyReaped);
            closeFd(inPipe[1]);
            closeFd(outPipe[0]);
            closeFd(errPipe[0]);
            result.launched = false;
            result.launchError = cgroupErr;
            return result;
        }
    }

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
    std::size_t totalOutputBytes = 0;

    while (!outEof || !errEof) {
        if (!reapedDirectChild) {
            const pid_t w = ::waitpid(pid, &waitStatus, WNOHANG);
            if (w == pid) {
                reapedDirectChild = true;
            }
        }

        if (cancelFlag != nullptr && cancelFlag->load(std::memory_order_acquire)) {
            if (!(reapedDirectChild && !processGroupHasLiveMembers(pid))) {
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
                          result.stdoutTruncated, totalOutputBytes, outEof, onStdout);
        }
        if (!errEof && (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            readPipeChunk(errPipe[0], result.stderrText, request.maxCapturedBytes,
                          result.stderrTruncated, totalOutputBytes, errEof, onStderr);
        }

        if (request.limits.maxTotalOutputBytes > 0 &&
            totalOutputBytes > request.limits.maxTotalOutputBytes) {
            result.outputFlooded = true;
            terminateProcessGroup(pid, waitStatus, reapedDirectChild);
            break;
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
