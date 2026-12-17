#include "debugger/GdbMiAdapter.hpp"

#include "debugger/GdbMiParser.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <poll.h>
#include <signal.h>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace forge::debugger {
namespace {

std::string formatErrno(const char* prefix, int err) {
    return std::string(prefix) + ": " + std::strerror(err);
}

bool isExecutableFile(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return false;
    }
    return ::access(path.c_str(), X_OK) == 0;
}

std::string resolveExecutableInPath(std::string_view binary) {
    if (binary.empty()) {
        return {};
    }
    if (binary.find('/') != std::string_view::npos) {
        std::filesystem::path p(binary);
        return isExecutableFile(p) ? p.string() : std::string{};
    }
    const char* pathEnv = std::getenv("PATH");
    if (!pathEnv) {
        return {};
    }
    std::stringstream ss(pathEnv);
    std::string dir;
    while (std::getline(ss, dir, ':')) {
        if (dir.empty()) {
            continue;
        }
        std::filesystem::path candidate = std::filesystem::path(dir) / binary;
        if (isExecutableFile(candidate)) {
            return candidate.string();
        }
    }
    return {};
}

bool setNonBlocking(int fd) noexcept {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return false;
    }
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

void closeFd(int& fd) noexcept {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

} // namespace

GdbMiAdapter::~GdbMiAdapter() {
    stopSession();
}

bool GdbMiAdapter::startSession(const DebugSessionConfig& config,
                                DebuggerCallbacks callbacks,
                                std::string& errorOut) {
    errorOut.clear();

    if (isActive()) {
        errorOut = "A debug session is already active.";
        return false;
    }

    if (readerThread_.joinable()) {
        readerThread_.join();
    }

    if (config.executablePath.empty()) {
        errorOut = "Executable path is required to start debugging.";
        return false;
    }

    std::error_code ec;
    const std::filesystem::path exePath(config.executablePath);
    if (!std::filesystem::is_regular_file(exePath, ec)) {
        errorOut = "Target executable does not exist: " + config.executablePath;
        return false;
    }

    const std::string resolvedGdb = resolveExecutableInPath(config.gdbPath);
    if (resolvedGdb.empty()) {
        errorOut = "GDB binary not found or not executable: " + config.gdbPath;
        return false;
    }

    std::filesystem::path workDir;
    if (!config.workingDirectory.empty()) {
        workDir = config.workingDirectory;
        if (!std::filesystem::is_directory(workDir, ec)) {
            errorOut = "Working directory does not exist: " + config.workingDirectory;
            return false;
        }
    } else {
        workDir = exePath.has_parent_path() ? exePath.parent_path() : std::filesystem::current_path(ec);
    }

    int stdinPipe[2]{-1, -1};
    int stdoutPipe[2]{-1, -1};
    int stderrPipe[2]{-1, -1};
    int wakePipe[2]{-1, -1};

    if (::pipe2(stdinPipe, O_CLOEXEC) != 0 ||
        ::pipe2(stdoutPipe, O_CLOEXEC) != 0 ||
        ::pipe2(stderrPipe, O_CLOEXEC) != 0 ||
        ::pipe2(wakePipe, O_CLOEXEC) != 0) {
        errorOut = formatErrno("Failed to create GDB/MI pipes", errno);
        closeFd(stdinPipe[0]);
        closeFd(stdinPipe[1]);
        closeFd(stdoutPipe[0]);
        closeFd(stdoutPipe[1]);
        closeFd(stderrPipe[0]);
        closeFd(stderrPipe[1]);
        closeFd(wakePipe[0]);
        closeFd(wakePipe[1]);
        return false;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        errorOut = formatErrno("Failed to fork GDB process", errno);
        closeFd(stdinPipe[0]);
        closeFd(stdinPipe[1]);
        closeFd(stdoutPipe[0]);
        closeFd(stdoutPipe[1]);
        closeFd(stderrPipe[0]);
        closeFd(stderrPipe[1]);
        closeFd(wakePipe[0]);
        closeFd(wakePipe[1]);
        return false;
    }

    if (pid == 0) {
        ::setpgid(0, 0);

        ::dup2(stdinPipe[0], STDIN_FILENO);
        ::dup2(stdoutPipe[1], STDOUT_FILENO);
        ::dup2(stderrPipe[1], STDERR_FILENO);

        closeFd(stdinPipe[0]);
        closeFd(stdinPipe[1]);
        closeFd(stdoutPipe[0]);
        closeFd(stdoutPipe[1]);
        closeFd(stderrPipe[0]);
        closeFd(stderrPipe[1]);
        closeFd(wakePipe[0]);
        closeFd(wakePipe[1]);

        if (!workDir.empty()) {
            (void)::chdir(workDir.c_str());
        }

        std::string arg0 = resolvedGdb;
        std::string arg1 = "--interpreter=mi3";
        std::string arg2 = "--quiet";
        std::vector<char*> argv{arg0.data(), arg1.data(), arg2.data(), nullptr};
        ::execvp(resolvedGdb.c_str(), argv.data());
        ::_exit(127);
    }

    closeFd(stdinPipe[0]);
    closeFd(stdoutPipe[1]);
    closeFd(stderrPipe[1]);

    {
        std::lock_guard<std::mutex> writeLock(writeMutex_);
        stdinWriteFd_ = stdinPipe[1];
        stdoutReadFd_ = stdoutPipe[0];
        stderrReadFd_ = stderrPipe[0];
        wakeupPipe_[0] = wakePipe[0];
        wakeupPipe_[1] = wakePipe[1];
        (void)setNonBlocking(stdoutReadFd_);
        (void)setNonBlocking(stderrReadFd_);
        (void)setNonBlocking(wakeupPipe_[0]);
    }

    {
        std::lock_guard<std::mutex> stateLock(stateMutex_);
        callbacks_ = std::move(callbacks);
        pendingCommands_.clear();
        nextToken_ = 1;
    }

    childPid_.store(pid);
    stopRequested_.store(false);
    active_.store(true);

    setState(DebuggerState::Starting);

    readerThread_ = std::jthread([this, timeout = config.stopTimeout](std::stop_token st) {
        readerLoop(st, timeout);
    });

    if (!loadSymbols(config.executablePath, errorOut)) {
        stopSession();
        return false;
    }

    if (!config.programArgs.empty()) {
        std::string argsCmd = "-exec-arguments";
        for (const auto& arg : config.programArgs) {
            argsCmd.push_back(' ');
            argsCmd += GdbMiParser::quoteCString(arg);
        }
        std::uint64_t tok = 0;
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (!sendCommandLocked(PendingKind::SetArgs, argsCmd, tok, errorOut)) {
            return false;
        }
    }

    for (const auto& bp : config.initialBreakpoints) {
        std::string bpCmd = "-break-insert";
        if (!bp.enabled) {
            bpCmd += " -d";
        }
        bpCmd.push_back(' ');
        bpCmd += GdbMiParser::quoteCString(bp.filePath + ":" + std::to_string(bp.line));
        std::uint64_t tok = 0;
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (!sendCommandLocked(PendingKind::BreakInsert, bpCmd, tok, errorOut)) {
            return false;
        }
    }

    return true;
}

bool GdbMiAdapter::loadSymbols(std::string_view executablePath, std::string& errorOut) {
    errorOut.clear();
    if (!isActive()) {
        errorOut = "Cannot load symbols: no active debug session.";
        return false;
    }
    if (executablePath.empty()) {
        errorOut = "Executable path is empty.";
        return false;
    }

    const std::string cmd = "-file-exec-and-symbols " + GdbMiParser::quoteCString(executablePath);
    std::uint64_t tok = 0;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (!sendCommandLocked(PendingKind::LoadSymbols, cmd, tok, errorOut)) {
            return false;
        }
    }
    setState(DebuggerState::LoadingSymbols);
    return true;
}

bool GdbMiAdapter::runTarget(std::string& errorOut) {
    errorOut.clear();
    if (!isActive()) {
        errorOut = "Cannot run target: no active debug session.";
        return false;
    }
    std::uint64_t tok = 0;
    std::lock_guard<std::mutex> lock(stateMutex_);
    return sendCommandLocked(PendingKind::ExecRun, "-exec-run", tok, errorOut);
}

bool GdbMiAdapter::stopSession() {
    if (!active_.load() && !readerThread_.joinable()) {
        return true;
    }

    stopRequested_.store(true);
    setState(DebuggerState::Stopping);

    {
        std::lock_guard<std::mutex> stateLock(stateMutex_);
        std::uint64_t tok = 0;
        std::string ignoredError;
        (void)sendCommandLocked(PendingKind::GdbExit, "-gdb-exit", tok, ignoredError);
    }

    {
        std::lock_guard<std::mutex> writeLock(writeMutex_);
        if (wakeupPipe_[1] >= 0) {
            const char byte = 1;
            (void)::write(wakeupPipe_[1], &byte, 1);
        }
    }

    if (readerThread_.joinable() && readerThread_.get_id() != std::this_thread::get_id()) {
        readerThread_.request_stop();
        readerThread_.join();
    }

    return true;
}

bool GdbMiAdapter::sendRawCommand(std::string_view miCommand,
                                  std::uint64_t& tokenOut,
                                  std::string& errorOut) {
    errorOut.clear();
    if (!isActive()) {
        errorOut = "Cannot send command: no active debug session.";
        return false;
    }
    std::lock_guard<std::mutex> lock(stateMutex_);
    return sendCommandLocked(PendingKind::Raw, miCommand, tokenOut, errorOut);
}

DebuggerState GdbMiAdapter::state() const noexcept {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return state_;
}

bool GdbMiAdapter::isActive() const noexcept {
    return active_.load();
}

bool GdbMiAdapter::sendCommandLocked(PendingKind kind, std::string_view commandBody,
                                     std::uint64_t& tokenOut, std::string& errorOut) {
    tokenOut = nextToken_++;
    pendingCommands_[tokenOut] = kind;
    const std::string line = std::to_string(tokenOut) + std::string(commandBody) + "\n";
    if (!writeAllLocked(line, errorOut)) {
        pendingCommands_.erase(tokenOut);
        return false;
    }
    return true;
}

bool GdbMiAdapter::writeAllLocked(std::string_view data, std::string& errorOut) {
    std::lock_guard<std::mutex> writeLock(writeMutex_);
    if (stdinWriteFd_ < 0) {
        errorOut = "Debugger stdin pipe is closed.";
        return false;
    }
    std::size_t written = 0;
    while (written < data.size()) {
        const ssize_t n = ::write(stdinWriteFd_, data.data() + written, data.size() - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            errorOut = formatErrno("Failed writing command to GDB", errno);
            return false;
        }
        written += static_cast<std::size_t>(n);
    }
    return true;
}

void GdbMiAdapter::readerLoop(std::stop_token stopToken, std::chrono::milliseconds stopTimeout) {
    std::string stdoutBuf;
    std::string stderrBuf;
    bool stdoutOpen = true;
    bool stderrOpen = true;

    while (!stopToken.stop_requested() && (stdoutOpen || stderrOpen)) {
        int outFd = -1;
        int errFd = -1;
        int wakeFd = -1;
        {
            std::lock_guard<std::mutex> lock(writeMutex_);
            outFd = stdoutOpen ? stdoutReadFd_ : -1;
            errFd = stderrOpen ? stderrReadFd_ : -1;
            wakeFd = wakeupPipe_[0];
        }

        std::vector<struct pollfd> fds;
        if (outFd >= 0) {
            fds.push_back(pollfd{outFd, POLLIN, 0});
        }
        if (errFd >= 0) {
            fds.push_back(pollfd{errFd, POLLIN, 0});
        }
        if (wakeFd >= 0) {
            fds.push_back(pollfd{wakeFd, POLLIN, 0});
        }
        if (fds.empty()) {
            break;
        }

        const int ready = ::poll(fds.data(), static_cast<nfds_t>(fds.size()), 200);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        char buf[4096];
        for (const auto& pfd : fds) {
            if (pfd.revents == 0) {
                continue;
            }
            if (pfd.fd == wakeFd) {
                while (::read(wakeFd, buf, sizeof(buf)) > 0) {
                }
                continue;
            }
            if (pfd.fd == outFd) {
                while (true) {
                    const ssize_t n = ::read(outFd, buf, sizeof(buf));
                    if (n > 0) {
                        stdoutBuf.append(buf, static_cast<std::size_t>(n));
                        std::size_t pos = 0;
                        while ((pos = stdoutBuf.find('\n')) != std::string::npos) {
                            std::string line = stdoutBuf.substr(0, pos);
                            stdoutBuf.erase(0, pos + 1);
                            handleStdoutLine(line);
                        }
                    } else if (n == 0) {
                        stdoutOpen = false;
                        break;
                    } else {
                        if (errno == EAGAIN || errno == EWOULDBLOCK) {
                            break;
                        }
                        if (errno == EINTR) {
                            continue;
                        }
                        stdoutOpen = false;
                        break;
                    }
                }
            } else if (pfd.fd == errFd) {
                while (true) {
                    const ssize_t n = ::read(errFd, buf, sizeof(buf));
                    if (n > 0) {
                        stderrBuf.append(buf, static_cast<std::size_t>(n));
                        std::size_t pos = 0;
                        while ((pos = stderrBuf.find('\n')) != std::string::npos) {
                            std::string line = stderrBuf.substr(0, pos);
                            stderrBuf.erase(0, pos + 1);
                            DebuggerCallbacks cb;
                            {
                                std::lock_guard<std::mutex> lock(stateMutex_);
                                cb = callbacks_;
                            }
                            if (cb.onOutput) {
                                cb.onOutput("stderr", line);
                            }
                        }
                    } else if (n == 0) {
                        stderrOpen = false;
                        break;
                    } else {
                        if (errno == EAGAIN || errno == EWOULDBLOCK) {
                            break;
                        }
                        if (errno == EINTR) {
                            continue;
                        }
                        stderrOpen = false;
                        break;
                    }
                }
            }
        }

        if (stopRequested_.load()) {
            // Give GDB a brief window to flush -gdb-exit ^exit before breaking if still open.
            break;
        }
    }

    if (!stdoutBuf.empty()) {
        handleStdoutLine(stdoutBuf);
    }

    int exitCode = 0;
    int termSignal = 0;
    terminateAndReapChild(stopTimeout, exitCode, termSignal);
    closePipeFds();
    active_.store(false);

    DebuggerState finalState = state();
    if (finalState != DebuggerState::Error) {
        setState(DebuggerState::Idle);
    }

    DebuggerCallbacks cb;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        cb = callbacks_;
    }
    if (cb.onSessionEnded) {
        cb.onSessionEnded(exitCode, termSignal);
    }
}

void GdbMiAdapter::handleStdoutLine(std::string_view line) {
    while (!line.empty() && line.back() == '\r') {
        line.remove_suffix(1);
    }
    if (line.empty()) {
        return;
    }

    MiRecord record;
    std::string parseError;
    if (!GdbMiParser::parseLine(line, record, parseError)) {
        DebuggerCallbacks cb;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            cb = callbacks_;
        }
        if (cb.onError) {
            cb.onError(DebuggerError{
                "Malformed GDB/MI output: " + parseError + " [" + std::string(line) + "]",
                "mi-parse-error"});
        }
        return;
    }

    handleMiRecord(record);
}

void GdbMiAdapter::handleMiRecord(const MiRecord& record) {
    DebuggerCallbacks cb;
    std::optional<PendingKind> pendingKind;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        cb = callbacks_;
        if (record.kind == MiRecordKind::Result && record.token.has_value()) {
            auto it = pendingCommands_.find(*record.token);
            if (it != pendingCommands_.end()) {
                pendingKind = it->second;
                pendingCommands_.erase(it);
            }
        }
    }

    if (record.kind == MiRecordKind::ConsoleStream && cb.onOutput) {
        cb.onOutput("console", record.streamText);
    } else if (record.kind == MiRecordKind::TargetStream && cb.onOutput) {
        cb.onOutput("target", record.streamText);
    } else if (record.kind == MiRecordKind::LogStream && cb.onOutput) {
        cb.onOutput("log", record.streamText);
    }

    if (cb.onMiRecord) {
        cb.onMiRecord(record);
    }

    if (record.kind == MiRecordKind::Result) {
        if (record.recordClass == "done") {
            if (pendingKind == PendingKind::LoadSymbols) {
                setState(DebuggerState::Ready);
            }
        } else if (record.recordClass == "running") {
            setState(DebuggerState::Running);
        } else if (record.recordClass == "exit") {
            stopRequested_.store(true);
            setState(DebuggerState::Stopping);
        } else if (record.recordClass == "error") {
            const std::string msg = record.getStringResult("msg").value_or("Unknown GDB/MI error.");
            const std::string code = record.getStringResult("code").value_or("");
            if (pendingKind == PendingKind::LoadSymbols) {
                setState(DebuggerState::Error);
            }
            if (cb.onError) {
                cb.onError(DebuggerError{msg, code});
            }
        }
    } else if (record.kind == MiRecordKind::ExecAsync) {
        if (record.recordClass == "running") {
            setState(DebuggerState::Running);
        } else if (record.recordClass == "stopped") {
            const auto reason = record.getStringResult("reason");
            if (reason && (*reason == "exited-normally" || *reason == "exited" ||
                           *reason == "exited-signalled")) {
                setState(DebuggerState::Ready);
            } else {
                setState(DebuggerState::Paused);
            }
        }
    }
}

void GdbMiAdapter::setState(DebuggerState nextState) {
    DebuggerState prevState = DebuggerState::Idle;
    DebuggerCallbacks cb;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (state_ == nextState) {
            return;
        }
        prevState = state_;
        state_ = nextState;
        cb = callbacks_;
    }
    if (cb.onStateChanged) {
        cb.onStateChanged(nextState, prevState);
    }
}

void GdbMiAdapter::closePipeFds() noexcept {
    std::lock_guard<std::mutex> writeLock(writeMutex_);
    closeFd(stdinWriteFd_);
    closeFd(stdoutReadFd_);
    closeFd(stderrReadFd_);
    closeFd(wakeupPipe_[0]);
    closeFd(wakeupPipe_[1]);
}

void GdbMiAdapter::terminateAndReapChild(std::chrono::milliseconds waitTimeout,
                                         int& exitCodeOut, int& termSignalOut) noexcept {
    exitCodeOut = 0;
    termSignalOut = 0;

    const pid_t pid = childPid_.exchange(-1);
    if (pid <= 0) {
        return;
    }

    int status = 0;
    const auto deadline = std::chrono::steady_clock::now() + waitTimeout;
    while (std::chrono::steady_clock::now() < deadline) {
        const pid_t res = ::waitpid(pid, &status, WNOHANG);
        if (res == pid) {
            if (WIFEXITED(status)) {
                exitCodeOut = WEXITSTATUS(status);
            } else if (WIFSIGNALED(status)) {
                termSignalOut = WTERMSIG(status);
            }
            return;
        }
        if (res < 0 && errno != EINTR) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    ::kill(-pid, SIGTERM);
    const auto killDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    while (std::chrono::steady_clock::now() < killDeadline) {
        const pid_t res = ::waitpid(pid, &status, WNOHANG);
        if (res == pid) {
            if (WIFEXITED(status)) {
                exitCodeOut = WEXITSTATUS(status);
            } else if (WIFSIGNALED(status)) {
                termSignalOut = WTERMSIG(status);
            }
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    ::kill(-pid, SIGKILL);
    if (::waitpid(pid, &status, 0) == pid) {
        if (WIFEXITED(status)) {
            exitCodeOut = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            termSignalOut = WTERMSIG(status);
        }
    }
}

} // namespace forge::debugger
