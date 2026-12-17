#include "execution/GccClangBuildService.hpp"

#include "execution/DiagnosticParser.hpp"
#include "execution/RequestValidator.hpp"
#include "process/ProcessRunner.hpp"
#include "workspace/WorkspaceManager.hpp"

#include <chrono>
#include <system_error>

namespace forge::execution {

GccClangBuildService::GccClangBuildService(CompilerConfig config)
    : config_(std::move(config)) {}

GccClangBuildService::~GccClangBuildService() {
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

bool GccClangBuildService::startBuild(const BuildRequest& request, BuildCallbacks callbacks,
                                      std::string& errorOut) {
    const auto validation = RequestValidator::validateBuildRequest(request);
    if (!validation.ok) {
        errorOut = validation.error;
        return false;
    }

    auto job = std::make_shared<ActiveJob>();
    {
        std::scoped_lock lock(jobsMutex_);
        if (activeJobs_.contains(request.jobId)) {
            errorOut = "Build job ID is already active.";
            return false;
        }
        activeJobs_.emplace(request.jobId, job);
    }

    const Timestamp queuedAt = std::chrono::system_clock::now();
    job->worker = std::jthread([this, request, callbacks = std::move(callbacks), job, queuedAt]() mutable {
        runBuildJob(std::move(request), std::move(callbacks), std::move(job), queuedAt);
    });
    return true;
}

bool GccClangBuildService::cancelBuild(JobId jobId) {
    std::scoped_lock lock(jobsMutex_);
    const auto it = activeJobs_.find(jobId);
    if (it == activeJobs_.end()) {
        return false;
    }
    it->second->cancelRequested.store(true, std::memory_order_release);
    return true;
}

void GccClangBuildService::runBuildJob(BuildRequest request, BuildCallbacks callbacks,
                                       std::shared_ptr<ActiveJob> job, Timestamp queuedAt) {
    JobStateMachine stateMachine(request.jobId, queuedAt);
    std::string stateErr;

    auto emitState = [&](JobState next) {
        if (stateMachine.transitionTo(next, stateErr) && callbacks.onStateChanged) {
            callbacks.onStateChanged(request.jobId, next);
        }
    };

    auto finishWith = [&](JobState finalState, BuildResult result) {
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

    emitState(JobState::Building);

    // Step 2: Verify source files and working directory inside workspace.
    forge::workspace::WorkspaceManager ws;
    const auto openRes = ws.open(forge::workspace::WorkspaceInfo::fromPath(request.workspaceRoot));
    if (!openRes.ok) {
        BuildResult res;
        res.stderrText = openRes.error;
        finishWith(JobState::Failed, std::move(res));
        return;
    }

    for (const auto& src : request.sourceFiles) {
        const auto resolved = ws.resolveInsideWorkspace(src);
        std::error_code ec;
        if (!resolved.ok || !std::filesystem::exists(resolved.path, ec) ||
            !std::filesystem::is_regular_file(resolved.path, ec)) {
            BuildResult res;
            res.stderrText = "Missing or invalid source file: " + src.string();
            finishWith(JobState::Failed, std::move(res));
            return;
        }
    }

    const auto resolvedOut = ws.resolveInsideWorkspace(request.outputBinary);
    if (!resolvedOut.ok) {
        BuildResult res;
        res.stderrText = resolvedOut.error;
        finishWith(JobState::Failed, std::move(res));
        return;
    }

    if (resolvedOut.path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(resolvedOut.path.parent_path(), ec);
        if (ec) {
            BuildResult res;
            res.stderrText = "Failed to create output directory: " + ec.message();
            finishWith(JobState::Failed, std::move(res));
            return;
        }
    }

    // Step 3: Discover/resolve compiler executable without hard-coded machine paths.
    const auto compilerPath =
        config_.resolveCompiler(request.toolchain, request.compilerOverride);
    if (!compilerPath.has_value()) {
        BuildResult res;
        const std::string requested = request.compilerOverride.empty()
                                          ? toolchainName(request.toolchain)
                                          : request.compilerOverride.string();
        res.stderrText = "Compiler not found: " + requested;
        finishWith(JobState::Failed, std::move(res));
        return;
    }

    std::vector<std::string> argv = RequestValidator::buildCompilerArgv(request);
    argv[0] = compilerPath->string();

    forge::process::ProcessRunRequest procReq{
        .executable = compilerPath->string(),
        .argv = std::move(argv),
        .workingDirectory = ws.current().rootPath,
        .stdinData = {},
        .timeout = request.timeout,
    };

    if (request.enableSandbox) {
        std::error_code relEc;
        std::vector<std::string> sandboxArgv;
        sandboxArgv.push_back(compilerPath->string());
        sandboxArgv.push_back("-std=" + request.cppStandard);
        if (request.debugSymbols) {
            sandboxArgv.push_back("-g");
        }
        for (const auto& flag : request.extraFlags) {
            sandboxArgv.push_back(flag);
        }
        for (const auto& src : request.sourceFiles) {
            const auto resolvedSrc = ws.resolveInsideWorkspace(src);
            const auto relSrc =
                std::filesystem::relative(resolvedSrc.path, ws.current().rootPath, relEc);
            sandboxArgv.push_back(relEc ? src.string() : relSrc.string());
        }
        const auto relOut =
            std::filesystem::relative(resolvedOut.path, ws.current().rootPath, relEc);
        sandboxArgv.push_back("-o");
        sandboxArgv.push_back(relEc ? request.outputBinary.string() : relOut.string());
        procReq.argv = std::move(sandboxArgv);

        procReq.limits.timeout = request.timeout;
        procReq.limits.maxMemoryBytes = 1536ULL * 1024ULL * 1024ULL;
        procReq.limits.maxCpuSeconds = 30;
        procReq.limits.maxFileSizeBytes = 64ULL * 1024ULL * 1024ULL;
        procReq.limits.maxOpenFiles = 256;
        // Leave RLIMIT_NPROC unset (0): Linux counts it per host UID, so a low
        // cap blocks bwrap clone() when the user's session already has >=64 threads.
        procReq.limits.maxProcesses = 0;

        procReq.sandbox.enabled = true;
        procReq.sandbox.workspaceRoot = ws.current().rootPath;
        procReq.sandbox.workspaceReadOnly = true;
        procReq.sandbox.writableSubdir = resolvedOut.path.parent_path();
        procReq.sandbox.allowNetwork = false;
        procReq.sandbox.enableSeccomp = true;
        procReq.sandbox.applyResourceLimits = true;
    }

    const auto streamCb = [&](std::string_view chunk) {
        if (callbacks.onCompilerOutput) {
            callbacks.onCompilerOutput(request.jobId, chunk);
        }
    };

    const auto procRes =
        forge::process::ProcessRunner::run(procReq, &job->cancelRequested, streamCb, streamCb);

    BuildResult buildRes;
    buildRes.stdoutText = procRes.stdoutText;
    buildRes.stderrText = procRes.stderrText;
    buildRes.metadata.exitStatus = ExitStatus{
        .exitedNormally = procRes.exitedNormally,
        .exitCode = procRes.exitCode,
        .termSignal = procRes.termSignal,
        .timedOut = procRes.timedOut,
        .cancelled = procRes.cancelled,
    };

    if (!procRes.launched) {
        buildRes.stderrText = "Failed to launch compiler: " + procRes.launchError;
        finishWith(JobState::Failed, std::move(buildRes));
        return;
    }

    buildRes.diagnostics = DiagnosticParser::parse(procRes.stderrText);

    if (procRes.cancelled) {
        finishWith(JobState::Cancelled, std::move(buildRes));
        return;
    }
    if (procRes.timedOut) {
        finishWith(JobState::TimedOut, std::move(buildRes));
        return;
    }
    if (!procRes.exitedNormally || procRes.exitCode != 0) {
        finishWith(JobState::Failed, std::move(buildRes));
        return;
    }

    buildRes.outputBinary = resolvedOut.path;
    finishWith(JobState::Completed, std::move(buildRes));
}

} // namespace forge::execution
