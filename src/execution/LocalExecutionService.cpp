#include "execution/LocalExecutionService.hpp"

#include "execution/RequestValidator.hpp"
#include "process/ProcessRunner.hpp"
#include "workspace/WorkspaceManager.hpp"

#include <chrono>
#include <system_error>
#include <unistd.h>

namespace forge::execution {

LocalExecutionService::~LocalExecutionService() {
    std::unordered_map<JobId, std::shared_ptr<ActiveJob>> jobsToJoin;
    {
        std::scoped_lock lock(jobsMutex_);
        for (auto& [id, job] : activeJobs_) {
            (void)id;
            job->cancelRequested.store(true, std::memory_order_release);
        }
        jobsToJoin.swap(activeJobs_);
    }
    for (auto& [id, job] : jobsToJoin) {
        (void)id;
        if (job->worker.joinable()) {
            job->worker.join();
        }
    }
}

bool LocalExecutionService::startExecution(const ExecutionRequest& request,
                                           ExecutionCallbacks callbacks,
                                           std::string& errorOut) {
    const auto validation = RequestValidator::validateExecutionRequest(request);
    if (!validation.ok) {
        errorOut = validation.error;
        return false;
    }

    auto job = std::make_shared<ActiveJob>();
    {
        std::scoped_lock lock(jobsMutex_);
        if (activeJobs_.contains(request.jobId)) {
            errorOut = "Execution job ID is already active.";
            return false;
        }
        activeJobs_.emplace(request.jobId, job);
    }

    const Timestamp queuedAt = std::chrono::system_clock::now();
    job->worker = std::jthread([this, request, callbacks = std::move(callbacks), job, queuedAt]() mutable {
        runJob(std::move(request), std::move(callbacks), std::move(job), queuedAt);
    });
    return true;
}

bool LocalExecutionService::writeStdin(JobId jobId, std::string_view data) {
    std::shared_ptr<ActiveJob> job;
    {
        std::scoped_lock lock(jobsMutex_);
        const auto it = activeJobs_.find(jobId);
        if (it == activeJobs_.end()) {
            return false;
        }
        job = it->second;
    }
    job->stdinChannel.write(data);
    return true;
}

bool LocalExecutionService::closeStdin(JobId jobId) {
    std::shared_ptr<ActiveJob> job;
    {
        std::scoped_lock lock(jobsMutex_);
        const auto it = activeJobs_.find(jobId);
        if (it == activeJobs_.end()) {
            return false;
        }
        job = it->second;
    }
    job->stdinChannel.closeEof();
    return true;
}

bool LocalExecutionService::cancelExecution(JobId jobId) {
    std::scoped_lock lock(jobsMutex_);
    const auto it = activeJobs_.find(jobId);
    if (it == activeJobs_.end()) {
        return false;
    }
    it->second->cancelRequested.store(true, std::memory_order_release);
    return true;
}

void LocalExecutionService::runJob(ExecutionRequest request, ExecutionCallbacks callbacks,
                                   std::shared_ptr<ActiveJob> job, Timestamp queuedAt) {
    JobStateMachine stateMachine(request.jobId, queuedAt);
    std::string stateErr;

    auto emitState = [&](JobState next) {
        if (stateMachine.transitionTo(next, stateErr) && callbacks.onStateChanged) {
            callbacks.onStateChanged(request.jobId, next);
        }
    };

    auto finishWith = [&](JobState finalState, ExecutionResult result) {
        // Clean up any workspace-scoped temporary files/directories regardless of outcome.
        if (!request.cleanupPaths.empty()) {
            forge::workspace::WorkspaceManager cleanupWs;
            if (cleanupWs.open(forge::workspace::WorkspaceInfo::fromPath(request.workspaceRoot)).ok) {
                for (const auto& path : request.cleanupPaths) {
                    const auto resolved = cleanupWs.resolveInsideWorkspace(path);
                    if (resolved.ok) {
                        std::error_code removeEc;
                        std::filesystem::remove_all(resolved.path, removeEc);
                    }
                }
            }
        }

        if (!isTerminalState(stateMachine.state())) {
            emitState(finalState);
        }
        result.metadata.jobId = request.jobId;
        result.metadata.finalState = stateMachine.state();
        result.metadata.queuedAt = stateMachine.queuedAt();
        result.metadata.startedAt = stateMachine.startedAt();
        result.metadata.finishedAt = stateMachine.finishedAt();
        if (result.metadata.startedAt.has_value() && result.metadata.finishedAt.has_value()) {
            result.metadata.duration = std::chrono::duration_cast<std::chrono::milliseconds>(
                *result.metadata.finishedAt - *result.metadata.startedAt);
        }

        if (callbacks.onCompleted) {
            callbacks.onCompleted(result);
        }

        std::scoped_lock lock(jobsMutex_);
        const auto it = activeJobs_.find(request.jobId);
        if (it != activeJobs_.end() && it->second == job) {
            if (it->second->worker.joinable()) {
                it->second->worker.detach();
            }
            activeJobs_.erase(it);
        }
    };

    emitState(JobState::Running);

    forge::workspace::WorkspaceManager ws;
    const auto openRes = ws.open(forge::workspace::WorkspaceInfo::fromPath(request.workspaceRoot));
    if (!openRes.ok) {
        ExecutionResult res;
        res.stderrText = openRes.error;
        finishWith(JobState::Failed, std::move(res));
        return;
    }

    const auto resolvedExe = ws.resolveInsideWorkspace(request.executablePath);
    std::error_code ec;
    if (!resolvedExe.ok || !std::filesystem::exists(resolvedExe.path, ec) ||
        !std::filesystem::is_regular_file(resolvedExe.path, ec) ||
        ::access(resolvedExe.path.c_str(), X_OK) != 0) {
        ExecutionResult res;
        res.stderrText = "Executable missing or not runnable: " + request.executablePath.string();
        finishWith(JobState::Failed, std::move(res));
        return;
    }

    std::filesystem::path cwd = ws.current().rootPath;
    if (!request.workingDirectory.empty()) {
        const auto resolvedCwd = ws.resolveInsideWorkspace(request.workingDirectory);
        if (!resolvedCwd.ok || !std::filesystem::is_directory(resolvedCwd.path, ec)) {
            ExecutionResult res;
            res.stderrText = "Invalid working directory: " + request.workingDirectory.string();
            finishWith(JobState::Failed, std::move(res));
            return;
        }
        cwd = resolvedCwd.path;
    }

    std::filesystem::path exeForProcess = resolvedExe.path;
    std::filesystem::path relCwd = ".";
    if (request.enableSandbox) {
        std::error_code relEc;
        const auto relExe =
            std::filesystem::relative(resolvedExe.path, ws.current().rootPath, relEc);
        exeForProcess = std::filesystem::path("/workspace") / (relEc ? resolvedExe.path.filename() : relExe);
        relCwd = std::filesystem::relative(cwd, ws.current().rootPath, relEc);
        if (relEc) {
            relCwd = ".";
        }
    }

    std::vector<std::string> argv;
    argv.reserve(1 + request.arguments.size());
    argv.push_back(exeForProcess.string());
    for (const auto& arg : request.arguments) {
        argv.push_back(arg);
    }

    forge::process::ProcessRunRequest procReq{
        .executable = exeForProcess.string(),
        .argv = std::move(argv),
        .workingDirectory = cwd,
        .stdinData = std::move(request.stdinData),
        .timeout = request.limits.timeout,
        .maxCapturedBytes = request.maxCapturedBytes,
        .limits = request.limits,
    };
    if (request.enableSandbox) {
        procReq.sandbox.enabled = true;
        procReq.sandbox.workspaceRoot = ws.current().rootPath;
        procReq.sandbox.workspaceReadOnly = true;
        procReq.sandbox.workingSubdir = relCwd;
        procReq.sandbox.allowNetwork = false;
        procReq.sandbox.enableSeccomp = true;
        procReq.sandbox.applyResourceLimits = true;
    }

    const auto procRes = forge::process::ProcessRunner::run(
        procReq, &job->cancelRequested,
        [&](std::string_view chunk) {
            if (callbacks.onStdout) {
                callbacks.onStdout(request.jobId, chunk);
            }
        },
        [&](std::string_view chunk) {
            if (callbacks.onStderr) {
                callbacks.onStderr(request.jobId, chunk);
            }
        },
        request.interactiveStdin ? &job->stdinChannel : nullptr);

    ExecutionResult execRes;
    execRes.stdoutText = std::move(procRes.stdoutText);
    execRes.stderrText = std::move(procRes.stderrText);
    execRes.stdoutTruncated = procRes.stdoutTruncated;
    execRes.stderrTruncated = procRes.stderrTruncated;
    execRes.outputFlooded = procRes.outputFlooded;
    execRes.metadata.rootPid = procRes.rootPid;
    execRes.metadata.processGroupId = procRes.processGroupId;
    execRes.metadata.exitStatus = ExitStatus{
        .exitedNormally = procRes.exitedNormally,
        .exitCode = procRes.exitCode,
        .termSignal = procRes.termSignal,
        .timedOut = procRes.timedOut,
        .cancelled = procRes.cancelled,
    };

    if (!procRes.launched) {
        execRes.stderrText = "Failed to launch executable: " + procRes.launchError;
        finishWith(JobState::Failed, std::move(execRes));
        return;
    }
    if (procRes.cancelled) {
        finishWith(JobState::Cancelled, std::move(execRes));
        return;
    }
    if (procRes.outputFlooded) {
        execRes.stderrText.append("\n[FORGE] Execution terminated: output flood limit exceeded.\n");
        finishWith(JobState::Failed, std::move(execRes));
        return;
    }
    if (procRes.timedOut) {
        finishWith(JobState::TimedOut, std::move(execRes));
        return;
    }
    if (!procRes.exitedNormally || procRes.exitCode != 0) {
        finishWith(JobState::Failed, std::move(execRes));
        return;
    }

    finishWith(JobState::Completed, std::move(execRes));
}

} // namespace forge::execution
