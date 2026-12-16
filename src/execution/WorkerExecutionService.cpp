#include "execution/WorkerExecutionService.hpp"

#include "execution/RequestValidator.hpp"

#include <nlohmann/json.hpp>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace forge::execution {

namespace {

bool isExecutableFile(const std::filesystem::path& p) noexcept {
    if (p.empty()) {
        return false;
    }
    std::error_code ec;
    return std::filesystem::exists(p, ec) && !std::filesystem::is_directory(p, ec) &&
           ::access(p.c_str(), X_OK) == 0;
}

bool sendJsonLine(int fd, std::mutex& mutex, const nlohmann::json& msg) {
    if (fd < 0) {
        return false;
    }
    const std::string line = msg.dump() + "\n";
    std::scoped_lock lock(mutex);
    std::size_t written = 0;
    while (written < line.size()) {
        const ssize_t n = ::write(fd, line.data() + written, line.size() - written);
        if (n > 0) {
            written += static_cast<std::size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        return false;
    }
    return true;
}

bool readJsonLine(int fd, std::string& buffer, std::string& outLine) {
    for (;;) {
        const auto nl = buffer.find('\n');
        if (nl != std::string::npos) {
            outLine = buffer.substr(0, nl);
            buffer.erase(0, nl + 1);
            return true;
        }
        char chunk[4096];
        const ssize_t n = ::read(fd, chunk, sizeof(chunk));
        if (n > 0) {
            buffer.append(chunk, static_cast<std::size_t>(n));
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        return false;
    }
}

} // namespace

WorkerExecutionService::WorkerExecutionService(std::filesystem::path workerExecutable)
    : workerExecutable_(std::move(workerExecutable)) {}

WorkerExecutionService::~WorkerExecutionService() {
    std::unordered_map<JobId, std::shared_ptr<ActiveWorker>> toClean;
    {
        std::scoped_lock lock(jobsMutex_);
        toClean.swap(activeJobs_);
    }
    for (auto& [id, w] : toClean) {
        (void)id;
        sendJsonLine(w->ipcFd, w->writeMutex, {{"type", "cancel"}});
        if (w->workerPid > 0) {
            ::kill(w->workerPid, SIGTERM);
        }
        if (w->readerThread.joinable()) {
            w->readerThread.join();
        }
    }
}

std::filesystem::path WorkerExecutionService::discoverWorkerExecutable(
    const std::filesystem::path& explicitPath) {
    if (!explicitPath.empty()) {
        return isExecutableFile(explicitPath) ? explicitPath : std::filesystem::path{};
    }
    if (const char* envPath = std::getenv("FORGE_EXECD_PATH");
        envPath != nullptr && envPath[0] != '\0') {
        const std::filesystem::path p(envPath);
        if (isExecutableFile(p)) {
            return p;
        }
        return {};
    }

    std::error_code ec;
    const auto selfExe = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec && !selfExe.empty()) {
        const auto selfDir = selfExe.parent_path();
        for (const auto& candidate :
             {selfDir / "forge-execd", selfDir / "../execd/forge-execd",
              selfDir / "../src/execd/forge-execd", selfDir / "../../src/execd/forge-execd"}) {
            if (isExecutableFile(candidate)) {
                return std::filesystem::weakly_canonical(candidate, ec);
            }
        }
    }
    return {};
}

bool WorkerExecutionService::startExecution(const ExecutionRequest& request,
                                            ExecutionCallbacks callbacks,
                                            std::string& errorOut) {
    const auto validation = RequestValidator::validateExecutionRequest(request);
    if (!validation.ok) {
        errorOut = validation.error;
        return false;
    }

    const auto workerPath = discoverWorkerExecutable(workerExecutable_);
    if (workerPath.empty()) {
        errorOut = "Isolated execution worker (forge-execd) not found; refusing unrestricted execution.";
        return false;
    }

    int sockets[2] = {-1, -1};
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) != 0) {
        errorOut = std::string("socketpair(AF_UNIX) failed: ") + std::strerror(errno);
        return false;
    }

    // Parent end is FD_CLOEXEC; child end stays open across execvp for --ipc-fd.
    ::fcntl(sockets[0], F_SETFD, FD_CLOEXEC);

    const pid_t pid = ::fork();
    if (pid < 0) {
        errorOut = std::string("fork failed: ") + std::strerror(errno);
        ::close(sockets[0]);
        ::close(sockets[1]);
        return false;
    }

    if (pid == 0) {
        ::close(sockets[0]);
        std::string exeStr = workerPath.string();
        std::string flag = "--ipc-fd";
        std::string fdStr = std::to_string(sockets[1]);
        char* const argv[] = {exeStr.data(), flag.data(), fdStr.data(), nullptr};
        ::execvp(exeStr.c_str(), argv);
        ::_exit(127);
    }

    ::close(sockets[1]);

    auto worker = std::make_shared<ActiveWorker>();
    worker->ipcFd = sockets[0];
    worker->workerPid = pid;

    {
        std::scoped_lock lock(jobsMutex_);
        if (activeJobs_.contains(request.jobId)) {
            ::close(sockets[0]);
            ::kill(pid, SIGKILL);
            int st = 0;
            while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
            errorOut = "Execution job ID is already active.";
            return false;
        }
        activeJobs_.emplace(request.jobId, worker);
    }

    const nlohmann::json reqJson = {
        {"jobId", request.jobId},
        {"workspaceRoot", request.workspaceRoot.string()},
        {"executablePath", request.executablePath.string()},
        {"arguments", request.arguments},
        {"stdinData", request.stdinData},
        {"interactiveStdin", request.interactiveStdin},
        {"workingDirectory", request.workingDirectory.string()},
        {"maxCapturedBytes", request.maxCapturedBytes},
        {"requireCgroups", request.requireCgroups},
        {"timeoutMs", request.limits.timeout.count()},
        {"maxMemoryBytes", request.limits.maxMemoryBytes},
        {"maxCpuSeconds", request.limits.maxCpuSeconds},
        {"maxFileSizeBytes", request.limits.maxFileSizeBytes},
        {"maxOpenFiles", request.limits.maxOpenFiles},
        {"maxProcesses", request.limits.maxProcesses},
        {"maxTotalOutputBytes", request.limits.maxTotalOutputBytes},
    };

    if (!sendJsonLine(worker->ipcFd, worker->writeMutex, reqJson)) {
        {
            std::scoped_lock lock(jobsMutex_);
            activeJobs_.erase(request.jobId);
        }
        ::close(worker->ipcFd);
        ::kill(pid, SIGKILL);
        int st = 0;
        while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        errorOut = "Failed to send job request to forge-execd.";
        return false;
    }

    const Timestamp queuedAt = std::chrono::system_clock::now();
    worker->readerThread = std::jthread([this, request, callbacks = std::move(callbacks), worker,
                                         queuedAt]() mutable {
        monitorWorker(std::move(request), std::move(callbacks), std::move(worker), queuedAt);
    });
    return true;
}

bool WorkerExecutionService::writeStdin(JobId jobId, std::string_view data) {
    std::shared_ptr<ActiveWorker> worker;
    {
        std::scoped_lock lock(jobsMutex_);
        const auto it = activeJobs_.find(jobId);
        if (it == activeJobs_.end()) {
            return false;
        }
        worker = it->second;
    }
    return sendJsonLine(worker->ipcFd, worker->writeMutex,
                        {{"type", "stdin"}, {"data", std::string(data)}});
}

bool WorkerExecutionService::closeStdin(JobId jobId) {
    std::shared_ptr<ActiveWorker> worker;
    {
        std::scoped_lock lock(jobsMutex_);
        const auto it = activeJobs_.find(jobId);
        if (it == activeJobs_.end()) {
            return false;
        }
        worker = it->second;
    }
    return sendJsonLine(worker->ipcFd, worker->writeMutex, {{"type", "eof"}});
}

bool WorkerExecutionService::cancelExecution(JobId jobId) {
    std::shared_ptr<ActiveWorker> worker;
    {
        std::scoped_lock lock(jobsMutex_);
        const auto it = activeJobs_.find(jobId);
        if (it == activeJobs_.end()) {
            return false;
        }
        worker = it->second;
    }
    return sendJsonLine(worker->ipcFd, worker->writeMutex, {{"type", "cancel"}});
}

void WorkerExecutionService::monitorWorker(ExecutionRequest request, ExecutionCallbacks callbacks,
                                           std::shared_ptr<ActiveWorker> worker,
                                           Timestamp queuedAt) {
    JobStateMachine sm(request.jobId, queuedAt);
    std::string stateErr;
    if (sm.transitionTo(JobState::Running, stateErr) && callbacks.onStateChanged) {
        callbacks.onStateChanged(request.jobId, JobState::Running);
    }

    ExecutionResult result;
    bool receivedCompleted = false;

    std::string buffer;
    std::string line;
    while (readJsonLine(worker->ipcFd, buffer, line)) {
        try {
            const auto msg = nlohmann::json::parse(line);
            const std::string type = msg.value("type", std::string{});
            if (type == "stdout") {
                if (callbacks.onStdout) {
                    callbacks.onStdout(request.jobId, msg.value("data", std::string{}));
                }
            } else if (type == "stderr") {
                if (callbacks.onStderr) {
                    callbacks.onStderr(request.jobId, msg.value("data", std::string{}));
                }
            } else if (type == "completed") {
                receivedCompleted = true;
                const auto finalState = static_cast<JobState>(
                    msg.value("finalState", static_cast<int>(JobState::Failed)));
                sm.transitionTo(finalState, stateErr);
                result.stdoutText = msg.value("stdout", std::string{});
                result.stderrText = msg.value("stderr", std::string{});
                result.stdoutTruncated = msg.value("stdoutTruncated", false);
                result.stderrTruncated = msg.value("stderrTruncated", false);
                result.outputFlooded = msg.value("outputFlooded", false);
                result.metadata.duration =
                    std::chrono::milliseconds(msg.value("durationMs", 0LL));
                result.metadata.exitStatus = ExitStatus{
                    .exitedNormally = msg.value("exitedNormally", false),
                    .exitCode = msg.value("exitCode", -1),
                    .termSignal = msg.value("termSignal", 0),
                    .timedOut = msg.value("timedOut", false),
                    .cancelled = msg.value("cancelled", false),
                };
                break;
            }
        } catch (...) {
            // Ignore malformed worker line.
        }
    }

    if (!receivedCompleted) {
        sm.transitionTo(JobState::Failed, stateErr);
        result.stderrText = "Isolated execution worker terminated unexpectedly.";
    }

    {
        std::scoped_lock lock(worker->writeMutex);
        if (worker->ipcFd >= 0) {
            ::close(worker->ipcFd);
            worker->ipcFd = -1;
        }
    }

    if (worker->workerPid > 0) {
        int st = 0;
        while (::waitpid(worker->workerPid, &st, 0) < 0 && errno == EINTR) {}
        worker->workerPid = -1;
    }

    if (!request.cleanupPaths.empty()) {
        for (const auto& p : request.cleanupPaths) {
            std::error_code ec;
            std::filesystem::remove_all(request.workspaceRoot / p, ec);
        }
    }

    result.metadata.jobId = request.jobId;
    result.metadata.finalState = sm.state();
    result.metadata.queuedAt = sm.queuedAt();
    result.metadata.startedAt = sm.startedAt();
    result.metadata.finishedAt = sm.finishedAt();
    if (result.metadata.duration.count() == 0 && result.metadata.startedAt.has_value() &&
        result.metadata.finishedAt.has_value()) {
        result.metadata.duration = std::chrono::duration_cast<std::chrono::milliseconds>(
            *result.metadata.finishedAt - *result.metadata.startedAt);
    }

    if (callbacks.onStateChanged) {
        callbacks.onStateChanged(request.jobId, sm.state());
    }
    if (callbacks.onCompleted) {
        callbacks.onCompleted(result);
    }

    std::scoped_lock lock(jobsMutex_);
    const auto it = activeJobs_.find(request.jobId);
    if (it != activeJobs_.end() && it->second == worker) {
        if (it->second->readerThread.joinable()) {
            it->second->readerThread.detach();
        }
        activeJobs_.erase(it);
    }
}

} // namespace forge::execution
