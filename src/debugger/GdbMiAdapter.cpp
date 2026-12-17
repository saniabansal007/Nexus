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

std::string sanitizeVariableValue(std::string_view raw, bool& unavailableOut, bool& truncatedOut) {
    constexpr std::size_t kMaxValueChars = 256;
    unavailableOut = raw.empty() ||
                     raw.find("<optimized out>") != std::string_view::npos ||
                     raw.find("<unavailable>") != std::string_view::npos ||
                     raw.find("Cannot access memory") != std::string_view::npos;
    truncatedOut = raw.size() > kMaxValueChars;
    if (truncatedOut) {
        return std::string(raw.substr(0, kMaxValueChars)) + " ... (truncated)";
    }
    return std::string(raw);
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
    std::string resolvedWorker;
    std::filesystem::path canonicalWsRoot;
    std::string sandboxExecPath = config.executablePath;
    std::string relWorkDir = ".";

    if (config.useSandbox) {
        if (config.workerExecutable.empty()) {
            errorOut = "Sandboxed debugger worker executable is required.";
            return false;
        }
        resolvedWorker = resolveExecutableInPath(config.workerExecutable);
        if (resolvedWorker.empty()) {
            errorOut = "Sandboxed debugger worker not found or not executable: " +
                       config.workerExecutable;
            return false;
        }
        if (config.workspaceRoot.empty() ||
            !std::filesystem::is_directory(config.workspaceRoot, ec)) {
            errorOut = "Valid workspaceRoot is required for sandboxed debugging.";
            return false;
        }
        canonicalWsRoot = std::filesystem::weakly_canonical(config.workspaceRoot, ec);
        if (ec || !std::filesystem::is_directory(canonicalWsRoot, ec)) {
            errorOut = "Failed to resolve workspaceRoot: " + config.workspaceRoot;
            return false;
        }

        if (config.executablePath.rfind("/workspace/", 0) == 0) {
            sandboxExecPath = config.executablePath;
        } else {
            const auto canonicalExe = std::filesystem::weakly_canonical(exePath, ec);
            if (ec || !std::filesystem::is_regular_file(canonicalExe, ec)) {
                errorOut = "Target executable does not exist: " + config.executablePath;
                return false;
            }
            const auto relExe = std::filesystem::relative(canonicalExe, canonicalWsRoot, ec);
            if (ec || relExe.empty() || relExe.string().rfind("..", 0) == 0) {
                errorOut = "Target executable must reside inside workspaceRoot for sandboxed debugging.";
                return false;
            }
            sandboxExecPath = (std::filesystem::path("/workspace") / relExe).string();
        }

        if (!config.workingDirectory.empty()) {
            const auto canonicalCwd =
                std::filesystem::weakly_canonical(config.workingDirectory, ec);
            if (ec || !std::filesystem::is_directory(canonicalCwd, ec)) {
                errorOut = "Working directory does not exist: " + config.workingDirectory;
                return false;
            }
            const auto relCwd = std::filesystem::relative(canonicalCwd, canonicalWsRoot, ec);
            if (ec || relCwd.string().rfind("..", 0) == 0) {
                errorOut = "Working directory must reside inside workspaceRoot.";
                return false;
            }
            relWorkDir = relCwd.empty() ? "." : relCwd.string();
        }
    } else {
        if (!std::filesystem::is_regular_file(exePath, ec)) {
            errorOut = "Target executable does not exist: " + config.executablePath;
            return false;
        }
    }

    const std::string resolvedGdb = config.useSandbox
                                        ? config.gdbPath
                                        : resolveExecutableInPath(config.gdbPath);
    if (resolvedGdb.empty()) {
        errorOut = "GDB binary not found or not executable: " + config.gdbPath;
        return false;
    }

    std::filesystem::path workDir;
    if (config.useSandbox) {
        workDir = canonicalWsRoot;
    } else if (!config.workingDirectory.empty()) {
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

        if (config.useSandbox) {
            std::vector<std::string> workerArgs{
                resolvedWorker,
                "--workspace", canonicalWsRoot.string(),
                "--workdir", relWorkDir,
                "--gdb", resolvedGdb,
                "--max-mem", std::to_string(config.maxMemoryBytes),
                "--max-cpu", std::to_string(config.maxCpuSeconds),
                "--max-fsize", std::to_string(config.maxFileSizeBytes),
                "--max-nofile", std::to_string(config.maxOpenFiles)
            };
            std::vector<char*> argv;
            argv.reserve(workerArgs.size() + 1);
            for (auto& arg : workerArgs) {
                argv.push_back(arg.data());
            }
            argv.push_back(nullptr);
            ::execvp(resolvedWorker.c_str(), argv.data());
            ::_exit(127);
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

    std::string inferiorTtyPath;
    int ptyMaster = -1;
    if (!config.useSandbox) {
        ptyMaster = ::posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
        if (ptyMaster >= 0) {
            char ptsBuf[128]{};
            if (::grantpt(ptyMaster) == 0 && ::unlockpt(ptyMaster) == 0 &&
                ::ptsname_r(ptyMaster, ptsBuf, sizeof(ptsBuf)) == 0) {
                inferiorTtyPath = ptsBuf;
                (void)setNonBlocking(ptyMaster);
            } else {
                closeFd(ptyMaster);
            }
        }
    }

    {
        std::lock_guard<std::mutex> writeLock(writeMutex_);
        stdinWriteFd_ = stdinPipe[1];
        stdoutReadFd_ = stdoutPipe[0];
        stderrReadFd_ = stderrPipe[0];
        inferiorPtyMasterFd_ = ptyMaster;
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
        breakpoints_.clear();
        nextToken_ = 1;
    }

    childPid_.store(pid);
    stopRequested_.store(false);
    active_.store(true);

    setState(DebuggerState::Starting);

    readerThread_ = std::jthread([this, timeout = config.stopTimeout](std::stop_token st) {
        readerLoop(st, timeout);
    });

    if (!inferiorTtyPath.empty()) {
        std::uint64_t tok = 0;
        std::lock_guard<std::mutex> lock(stateMutex_);
        (void)sendCommandLocked(PendingKind::SetInferiorTty,
                                "-inferior-tty-set " + GdbMiParser::quoteCString(inferiorTtyPath),
                                tok, errorOut);
    }

    if (!loadSymbols(sandboxExecPath, errorOut)) {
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
        if (!addBreakpoint(bp, errorOut)) {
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

bool GdbMiAdapter::sendExecutionControlCommand(PendingKind kind, std::string_view commandBody,
                                               DebuggerState requiredState, const char* actionName,
                                               std::string& errorOut) {
    errorOut.clear();
    if (!isActive()) {
        errorOut = std::string("Cannot ") + actionName + ": no active debug session.";
        return false;
    }
    std::uint64_t tok = 0;
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (state_ != requiredState) {
        errorOut = std::string("Cannot ") + actionName + " while debugger is in state " +
                   toString(state_) + ".";
        return false;
    }
    return sendCommandLocked(kind, commandBody, tok, errorOut);
}

bool GdbMiAdapter::continueExecution(std::string& errorOut) {
    return sendExecutionControlCommand(PendingKind::ExecContinue, "-exec-continue",
                                       DebuggerState::Paused, "continue", errorOut);
}

bool GdbMiAdapter::pauseExecution(std::string& errorOut) {
    errorOut.clear();
    if (!isActive()) {
        errorOut = "Cannot pause: no active debug session.";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (state_ != DebuggerState::Running) {
            errorOut = std::string("Cannot pause while debugger is in state ") +
                       toString(state_) + ".";
            return false;
        }
        std::uint64_t tok = 0;
        if (!sendCommandLocked(PendingKind::ExecInterrupt, "-exec-interrupt", tok, errorOut)) {
            return false;
        }
    }
    return true;
}

bool GdbMiAdapter::stepOver(std::string& errorOut) {
    return sendExecutionControlCommand(PendingKind::ExecStep, "-exec-next",
                                       DebuggerState::Paused, "step over", errorOut);
}

bool GdbMiAdapter::stepInto(std::string& errorOut) {
    return sendExecutionControlCommand(PendingKind::ExecStep, "-exec-step",
                                       DebuggerState::Paused, "step into", errorOut);
}

bool GdbMiAdapter::stepOut(std::string& errorOut) {
    return sendExecutionControlCommand(PendingKind::ExecStep, "-exec-finish",
                                       DebuggerState::Paused, "step out", errorOut);
}

bool GdbMiAdapter::addBreakpoint(const BreakpointSpec& breakpoint, std::string& errorOut) {
    errorOut.clear();
    if (!isActive()) {
        errorOut = "Cannot add breakpoint: no active debug session.";
        return false;
    }
    if (breakpoint.filePath.empty() || breakpoint.line == 0) {
        errorOut = "Invalid breakpoint location.";
        return false;
    }

    std::string bpCmd = "-break-insert";
    if (!breakpoint.enabled) {
        bpCmd += " -d";
    }
    bpCmd.push_back(' ');
    bpCmd += GdbMiParser::quoteCString(breakpoint.filePath + ":" + std::to_string(breakpoint.line));

    std::uint64_t tok = 0;
    std::lock_guard<std::mutex> lock(stateMutex_);
    return sendCommandLocked(PendingKind::BreakInsert, bpCmd, tok, errorOut, breakpoint);
}

bool GdbMiAdapter::removeBreakpoint(const std::string& filePath, std::uint32_t line,
                                    std::string& errorOut) {
    errorOut.clear();
    if (!isActive()) {
        errorOut = "Cannot remove breakpoint: no active debug session.";
        return false;
    }

    std::lock_guard<std::mutex> lock(stateMutex_);
    for (auto it = breakpoints_.begin(); it != breakpoints_.end(); ++it) {
        if (it->filePath == filePath && it->line == line) {
            if (it->gdbId < 0) {
                breakpoints_.erase(it);
                return true;
            }
            const int gdbId = it->gdbId;
            breakpoints_.erase(it);
            std::uint64_t tok = 0;
            return sendCommandLocked(PendingKind::BreakDelete,
                                     "-break-delete " + std::to_string(gdbId),
                                     tok, errorOut, BreakpointSpec{filePath, line, true}, gdbId);
        }
    }
    return true;
}

bool GdbMiAdapter::requestCallStack(std::string& errorOut) {
    return sendExecutionControlCommand(PendingKind::StackListFrames, "-stack-list-frames",
                                       DebuggerState::Paused, "query call stack", errorOut);
}

bool GdbMiAdapter::requestLocals(int frameLevel, std::string& errorOut) {
    errorOut.clear();
    if (!isActive()) {
        errorOut = "Cannot query locals: no active debug session.";
        return false;
    }
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (state_ != DebuggerState::Paused) {
        errorOut = std::string("Cannot query locals while debugger is in state ") +
                   toString(state_) + ".";
        return false;
    }
    std::uint64_t tok = 0;
    if (frameLevel >= 0) {
        if (!sendCommandLocked(PendingKind::StackSelectFrame,
                               "-stack-select-frame " + std::to_string(frameLevel),
                               tok, errorOut)) {
            return false;
        }
    }
    return sendCommandLocked(PendingKind::StackListVariables,
                             "-stack-list-variables --all-values", tok, errorOut);
}

bool GdbMiAdapter::evaluateExpression(std::string_view expression, int frameLevel,
                                        std::string& errorOut) {
    errorOut.clear();
    if (!isActive()) {
        errorOut = "Cannot evaluate expression: no active debug session.";
        return false;
    }
    if (expression.empty()) {
        errorOut = "Expression is empty.";
        return false;
    }
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (state_ != DebuggerState::Paused) {
        errorOut = std::string("Cannot evaluate expression while debugger is in state ") +
                   toString(state_) + ".";
        return false;
    }
    std::uint64_t tok = 0;
    if (frameLevel >= 0) {
        if (!sendCommandLocked(PendingKind::StackSelectFrame,
                               "-stack-select-frame " + std::to_string(frameLevel),
                               tok, errorOut)) {
            return false;
        }
    }
    const std::string cmd =
        "-data-evaluate-expression " + GdbMiParser::quoteCString(expression);
    return sendCommandLocked(PendingKind::EvalExpression, cmd, tok, errorOut, {}, -1,
                             std::string(expression));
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
                                     std::uint64_t& tokenOut, std::string& errorOut,
                                     BreakpointSpec breakpoint, int gdbId,
                                     std::string expression) {
    tokenOut = nextToken_++;
    pendingCommands_[tokenOut] =
        PendingCommand{kind, std::move(breakpoint), gdbId, std::move(expression)};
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
    GdbMiLineBuffer stdoutBuffer;
    GdbMiLineBuffer stderrBuffer;
    bool stdoutOpen = true;
    bool stderrOpen = true;
    bool ttyOpen = true;
    std::optional<std::chrono::steady_clock::time_point> stopDeadline;

    while (!stopToken.stop_requested() && (stdoutOpen || stderrOpen)) {
        if (stopRequested_.load() && !stopDeadline.has_value()) {
            stopDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
        }
        if (stopDeadline.has_value() && std::chrono::steady_clock::now() >= *stopDeadline) {
            break;
        }

        int outFd = -1;
        int errFd = -1;
        int ttyFd = -1;
        int wakeFd = -1;
        {
            std::lock_guard<std::mutex> lock(writeMutex_);
            outFd = stdoutOpen ? stdoutReadFd_ : -1;
            errFd = stderrOpen ? stderrReadFd_ : -1;
            ttyFd = ttyOpen ? inferiorPtyMasterFd_ : -1;
            wakeFd = wakeupPipe_[0];
        }

        std::vector<struct pollfd> fds;
        if (outFd >= 0) {
            fds.push_back(pollfd{outFd, POLLIN, 0});
        }
        if (errFd >= 0) {
            fds.push_back(pollfd{errFd, POLLIN, 0});
        }
        if (ttyFd >= 0) {
            fds.push_back(pollfd{ttyFd, POLLIN, 0});
        }
        if (wakeFd >= 0) {
            fds.push_back(pollfd{wakeFd, POLLIN, 0});
        }
        if (fds.empty()) {
            break;
        }

        const int ready = ::poll(fds.data(), static_cast<nfds_t>(fds.size()), 100);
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
                        stdoutBuffer.append(std::string_view(buf, static_cast<std::size_t>(n)));
                        const auto lines = stdoutBuffer.takeCompleteLines();
                        DebuggerCallbacks cb;
                        {
                            std::lock_guard<std::mutex> lock(stateMutex_);
                            cb = callbacks_;
                        }
                        for (const auto& line : lines) {
                            if (cb.onOutput) {
                                cb.onOutput("gdb-stdout", line);
                            }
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
                        stderrBuffer.append(std::string_view(buf, static_cast<std::size_t>(n)));
                        const auto lines = stderrBuffer.takeCompleteLines();
                        DebuggerCallbacks cb;
                        {
                            std::lock_guard<std::mutex> lock(stateMutex_);
                            cb = callbacks_;
                        }
                        if (cb.onOutput) {
                            for (const auto& line : lines) {
                                cb.onOutput("gdb-stderr", line);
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
            } else if (pfd.fd == ttyFd) {
                while (true) {
                    const ssize_t n = ::read(ttyFd, buf, sizeof(buf));
                    if (n > 0) {
                        DebuggerCallbacks cb;
                        {
                            std::lock_guard<std::mutex> lock(stateMutex_);
                            cb = callbacks_;
                        }
                        if (cb.onOutput) {
                            cb.onOutput("target",
                                        std::string_view(buf, static_cast<std::size_t>(n)));
                        }
                    } else if (n == 0) {
                        ttyOpen = false;
                        break;
                    } else {
                        if (errno == EAGAIN || errno == EWOULDBLOCK) {
                            break;
                        }
                        if (errno == EINTR) {
                            continue;
                        }
                        ttyOpen = false;
                        break;
                    }
                }
            }
        }
    }

    // Do NOT pass incomplete non-newline-terminated fragments (e.g. a split token) to the parser;
    // log any trailing incomplete bytes only as raw diagnostics if present.
    if (!stdoutBuffer.pendingData().empty()) {
        DebuggerCallbacks cb;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            cb = callbacks_;
        }
        if (cb.onOutput) {
            cb.onOutput("gdb-stdout-incomplete", stdoutBuffer.pendingData());
        }
    }

    int exitCode = 0;
    int termSignal = 0;
    terminateAndReapChild(stopTimeout, exitCode, termSignal);
    closePipeFds();
    active_.store(false);

    DebuggerCallbacks cb;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        cb = callbacks_;
    }

    if (cb.onLocationChanged) {
        cb.onLocationChanged(DebugFrameLocation{});
    }

    const bool unexpectedTermination =
        !stopRequested_.load() && (exitCode != 0 || termSignal != 0);
    if (unexpectedTermination) {
        setState(DebuggerState::Error);
        if (cb.onError) {
            cb.onError(DebuggerError{
                "GDB terminated unexpectedly (exitCode=" + std::to_string(exitCode) +
                    ", signal=" + std::to_string(termSignal) + ").",
                "gdb-unexpected-exit"});
        }
    } else if (state() != DebuggerState::Error) {
        setState(DebuggerState::Idle);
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
    std::optional<PendingCommand> pendingCmd;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        cb = callbacks_;
        if (record.kind == MiRecordKind::Result && record.token.has_value()) {
            auto it = pendingCommands_.find(*record.token);
            if (it != pendingCommands_.end()) {
                pendingCmd = it->second;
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

    const std::optional<PendingKind> pendingKind =
        pendingCmd ? std::optional<PendingKind>(pendingCmd->kind) : std::nullopt;

    if (record.kind == MiRecordKind::Result) {
        if (record.recordClass == "done") {
            if (pendingKind == PendingKind::LoadSymbols) {
                setState(DebuggerState::Ready);
            } else if (pendingKind == PendingKind::BreakInsert && pendingCmd) {
                BreakpointInfo info;
                info.filePath = pendingCmd->breakpoint.filePath;
                info.line = pendingCmd->breakpoint.line;
                info.enabled = pendingCmd->breakpoint.enabled;
                if (const MiValue* bkpt = record.findResult("bkpt")) {
                    if (const auto numStr = bkpt->getStringField("number")) {
                        info.gdbId = std::atoi(numStr->c_str());
                    }
                    if (const auto lineStr = bkpt->getStringField("line")) {
                        const int resolved = std::atoi(lineStr->c_str());
                        if (resolved > 0) {
                            info.line = static_cast<std::uint32_t>(resolved);
                        }
                    }
                    const auto pending = bkpt->getStringField("pending");
                    const auto addr = bkpt->getStringField("addr");
                    if (pending.has_value() || (addr && *addr == "<PENDING>")) {
                        info.status = BreakpointStatus::Unresolved;
                        info.message = "Pending / unresolved breakpoint location";
                    } else {
                        info.status = BreakpointStatus::Verified;
                        info.message = "Verified";
                    }
                } else {
                    info.status = BreakpointStatus::Verified;
                    info.message = "Verified";
                }
                {
                    std::lock_guard<std::mutex> lock(stateMutex_);
                    breakpoints_.push_back(info);
                }
                if (cb.onBreakpointUpdated) {
                    cb.onBreakpointUpdated(info);
                }
            } else if (pendingKind == PendingKind::StackListFrames) {
                std::vector<StackFrame> frames;
                if (const MiValue* stackVal = record.findResult("stack")) {
                    for (const MiValue& item : stackVal->listItems) {
                        const MiValue* frameTuple = item.findField("frame");
                        if (!frameTuple && item.kind == MiValue::Kind::Tuple) {
                            frameTuple = &item;
                        }
                        if (!frameTuple) {
                            continue;
                        }
                        StackFrame sf;
                        if (const auto lvlStr = frameTuple->getStringField("level")) {
                            sf.level = std::atoi(lvlStr->c_str());
                        }
                        sf.function = frameTuple->getStringField("func").value_or("<unknown>");
                        sf.file = frameTuple->getStringField("fullname")
                                      .value_or(frameTuple->getStringField("file").value_or(""));
                        if (const auto lineStr = frameTuple->getStringField("line")) {
                            sf.line = static_cast<std::uint32_t>(std::atoi(lineStr->c_str()));
                        }
                        sf.address = frameTuple->getStringField("addr").value_or("");
                        frames.push_back(std::move(sf));
                    }
                }
                if (cb.onCallStackUpdated) {
                    cb.onCallStackUpdated(frames);
                }
            } else if (pendingKind == PendingKind::StackListVariables) {
                std::vector<VariableEntry> locals;
                if (const MiValue* varsVal = record.findResult("variables")) {
                    for (const MiValue& item : varsVal->listItems) {
                        VariableEntry entry;
                        entry.name = item.getStringField("name").value_or("");
                        entry.type = item.getStringField("type").value_or("");
                        const std::string rawVal = item.getStringField("value").value_or("");
                        entry.value =
                            sanitizeVariableValue(rawVal, entry.unavailable, entry.truncated);
                        if (!entry.name.empty()) {
                            locals.push_back(std::move(entry));
                        }
                    }
                }
                if (cb.onLocalsUpdated) {
                    cb.onLocalsUpdated(locals);
                }
            } else if (pendingKind == PendingKind::EvalExpression && pendingCmd) {
                const std::string rawVal = record.getStringResult("value").value_or("");
                VariableEntry entry;
                entry.name = pendingCmd->expression;
                entry.value = sanitizeVariableValue(rawVal, entry.unavailable, entry.truncated);
                if (cb.onExpressionEvaluated) {
                    cb.onExpressionEvaluated(pendingCmd->expression, entry);
                }
            }
        } else if (record.recordClass == "running") {
            setState(DebuggerState::Running);
            if (cb.onLocationChanged) {
                cb.onLocationChanged(DebugFrameLocation{});
            }
            if (cb.onCallStackUpdated) {
                cb.onCallStackUpdated({});
            }
            if (cb.onLocalsUpdated) {
                cb.onLocalsUpdated({});
            }
        } else if (record.recordClass == "exit") {
            stopRequested_.store(true);
            setState(DebuggerState::Stopping);
        } else if (record.recordClass == "error") {
            if (pendingKind == PendingKind::SetInferiorTty) {
                return;
            }
            const std::string msg = record.getStringResult("msg").value_or("Unknown GDB/MI error.");
            const std::string code = record.getStringResult("code").value_or("");
            if (pendingKind == PendingKind::EvalExpression && pendingCmd) {
                VariableEntry entry;
                entry.name = pendingCmd->expression;
                entry.value = msg;
                entry.unavailable = true;
                if (cb.onExpressionEvaluated) {
                    cb.onExpressionEvaluated(pendingCmd->expression, entry);
                }
                return;
            }
            if (pendingKind == PendingKind::LoadSymbols) {
                setState(DebuggerState::Error);
            } else if (pendingKind == PendingKind::BreakInsert && pendingCmd) {
                BreakpointInfo info;
                info.filePath = pendingCmd->breakpoint.filePath;
                info.line = pendingCmd->breakpoint.line;
                info.enabled = pendingCmd->breakpoint.enabled;
                info.status = BreakpointStatus::Invalid;
                info.message = msg;
                if (cb.onBreakpointUpdated) {
                    cb.onBreakpointUpdated(info);
                }
            }
            if (cb.onError) {
                cb.onError(DebuggerError{msg, code});
            }
        }
    } else if (record.kind == MiRecordKind::ExecAsync) {
        if (record.recordClass == "running") {
            setState(DebuggerState::Running);
            if (cb.onLocationChanged) {
                cb.onLocationChanged(DebugFrameLocation{});
            }
            if (cb.onCallStackUpdated) {
                cb.onCallStackUpdated({});
            }
            if (cb.onLocalsUpdated) {
                cb.onLocalsUpdated({});
            }
        } else if (record.recordClass == "stopped") {
            const auto reason = record.getStringResult("reason");
            if (reason && (*reason == "exited-normally" || *reason == "exited" ||
                           *reason == "exited-signalled")) {
                if (cb.onLocationChanged) {
                    cb.onLocationChanged(DebugFrameLocation{});
                }
                if (cb.onCallStackUpdated) {
                    cb.onCallStackUpdated({});
                }
                if (cb.onLocalsUpdated) {
                    cb.onLocalsUpdated({});
                }
                int exitCode = 0;
                if (const auto codeStr = record.getStringResult("exit-code")) {
                    exitCode = static_cast<int>(std::strtol(codeStr->c_str(), nullptr, 0));
                }
                if (cb.onTargetTerminated) {
                    cb.onTargetTerminated(*reason, exitCode);
                }
                setState(DebuggerState::Ready);
            } else {
                DebugFrameLocation loc;
                if (const MiValue* frame = record.findResult("frame")) {
                    loc.file = frame->getStringField("fullname")
                                   .value_or(frame->getStringField("file").value_or(""));
                    if (const auto lineStr = frame->getStringField("line")) {
                        loc.line = static_cast<std::uint32_t>(std::atoi(lineStr->c_str()));
                    }
                    loc.function = frame->getStringField("func").value_or("");
                    loc.address = frame->getStringField("addr").value_or("");
                }
                if (cb.onLocationChanged) {
                    cb.onLocationChanged(loc);
                }
                if (reason && *reason == "signal-received") {
                    const std::string sigName =
                        record.getStringResult("signal-name").value_or("SIGNAL");
                    const std::string sigMean =
                        record.getStringResult("signal-meaning").value_or("Signal received");
                    if (sigName != "SIGINT") {
                        if (cb.onError) {
                            cb.onError(DebuggerError{
                                "Target received " + sigName + " (" + sigMean + ")",
                                sigName});
                        }
                        if (cb.onTargetTerminated) {
                            cb.onTargetTerminated("signal-received:" + sigName, -1);
                        }
                    }
                }
                setState(DebuggerState::Paused);
                {
                    std::lock_guard<std::mutex> lock(stateMutex_);
                    std::uint64_t tok = 0;
                    std::string ignoredErr;
                    (void)sendCommandLocked(PendingKind::StackListFrames,
                                            "-stack-list-frames", tok, ignoredErr);
                    (void)sendCommandLocked(PendingKind::StackListVariables,
                                            "-stack-list-variables --all-values", tok, ignoredErr);
                }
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
    closeFd(inferiorPtyMasterFd_);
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
