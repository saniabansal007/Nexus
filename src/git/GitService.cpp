#include "git/GitService.hpp"

#include "git/GitParser.hpp"
#include "process/ProcessRunner.hpp"

#include <algorithm>

namespace forge::git {
namespace {

std::string trimTrailingWhitespace(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) {
        s.pop_back();
    }
    return s;
}

} // namespace

GitService::GitService(std::string gitBinary)
    : gitBinary_(std::move(gitBinary)),
      worker_([this](std::stop_token st) { workerLoop(st); }) {}

GitService::~GitService() {
    worker_.request_stop();
    queueCv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void GitService::enqueueTask(std::function<void()> task) {
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        tasks_.push_back(std::move(task));
    }
    queueCv_.notify_one();
}

void GitService::workerLoop(std::stop_token stopToken) {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(queueMutex_);
            queueCv_.wait(lock, stopToken, [this]() { return !tasks_.empty(); });
            if (stopToken.stop_requested() && tasks_.empty()) {
                return;
            }
            if (tasks_.empty()) {
                continue;
            }
            task = std::move(tasks_.front());
            tasks_.pop_front();
        }
        if (task) {
            task();
        }
    }
}

GitOperationResult GitService::runGitCommand(const std::filesystem::path& workDir,
                                             std::vector<std::string> args,
                                             bool allowExitCodeOne) const {
    GitOperationResult res;
    std::error_code ec;
    if (workDir.empty() || !std::filesystem::is_directory(workDir, ec)) {
        res.friendlyError = "Invalid repository directory.";
        return res;
    }

    forge::process::ProcessRunRequest req;
    req.executable = gitBinary_;
    req.argv.reserve(args.size() + 1);
    req.argv.push_back(gitBinary_);
    for (auto& arg : args) {
        req.argv.push_back(std::move(arg));
    }
    req.workingDirectory = workDir;
    req.timeout = std::chrono::milliseconds(15'000);

    const auto procRes = forge::process::ProcessRunner::run(req);
    if (!procRes.launched) {
        res.friendlyError = procRes.launchError.empty()
                                ? "Failed to launch git executable."
                                : procRes.launchError;
        return res;
    }

    res.exitCode = procRes.exitCode;
    res.stdoutText = procRes.stdoutText;
    res.stderrText = procRes.stderrText;

    if (procRes.timedOut) {
        res.friendlyError = "Git command timed out.";
        return res;
    }

    const bool exitOk = procRes.exitedNormally &&
                        (procRes.exitCode == 0 || (allowExitCodeOne && procRes.exitCode == 1));
    if (exitOk) {
        res.ok = true;
    } else {
        res.friendlyError =
            GitParser::classifyGitError(procRes.exitCode, procRes.stderrText, procRes.stdoutText);
    }
    return res;
}

void GitService::refreshStatusAsync(const std::filesystem::path& directory,
                                      std::function<void(GitRepoStatus)> callback) {
    enqueueTask([this, directory, callback = std::move(callback)]() {
        GitRepoStatus status;

        const auto topRes = runGitCommand(directory, {"rev-parse", "--show-toplevel"});
        if (!topRes.ok) {
            status.isRepository = false;
            status.errorMessage = topRes.friendlyError;
            if (callback) {
                callback(std::move(status));
            }
            return;
        }

        status.isRepository = true;
        status.repoRoot = trimTrailingWhitespace(topRes.stdoutText);
        const std::filesystem::path rootPath(status.repoRoot);

        const auto stRes = runGitCommand(rootPath, {"status", "--porcelain=v1", "-b"});
        if (!stRes.ok) {
            status.errorMessage = stRes.friendlyError;
            if (callback) {
                callback(std::move(status));
            }
            return;
        }

        GitParser::parsePorcelainV1Status(stRes.stdoutText, status.branch, status.entries);
        status.hasConflicts =
            std::any_of(status.entries.begin(), status.entries.end(),
                        [](const GitStatusEntry& e) { return e.isConflicted(); });
        if (status.hasConflicts) {
            status.errorMessage =
                "Merge conflict detected. Resolve conflicted files and stage them.";
        }

        const auto brRes =
            runGitCommand(rootPath, {"branch", "--format=%(refname:short)"});
        if (brRes.ok) {
            status.branches = GitParser::parseBranchList(brRes.stdoutText);
        }

        const auto logRes = runGitCommand(
            rootPath,
            {"log", "-n", "15", "--format=%h%x1f%an%x1f%ad%x1f%s", "--date=short"});
        if (logRes.ok) {
            status.recentCommits = GitParser::parseCommitLog(logRes.stdoutText);
        }

        if (callback) {
            callback(std::move(status));
        }
    });
}

void GitService::diffFileAsync(const std::filesystem::path& repoRoot,
                               const std::string& filePath,
                               bool staged,
                               bool untracked,
                               std::function<void(GitOperationResult)> callback) {
    enqueueTask([this, repoRoot, filePath, staged, untracked, callback = std::move(callback)]() {
        GitOperationResult res;
        if (filePath.empty()) {
            res.friendlyError = "No file selected for diff.";
        } else if (untracked && !staged) {
            res = runGitCommand(repoRoot, {"diff", "--no-index", "--", "/dev/null", filePath}, true);
        } else if (staged) {
            res = runGitCommand(repoRoot, {"diff", "--cached", "--", filePath});
        } else {
            res = runGitCommand(repoRoot, {"diff", "--", filePath});
        }
        if (callback) {
            callback(std::move(res));
        }
    });
}

void GitService::stageFileAsync(const std::filesystem::path& repoRoot,
                                const std::string& filePath,
                                std::function<void(GitOperationResult)> callback) {
    enqueueTask([this, repoRoot, filePath, callback = std::move(callback)]() {
        GitOperationResult res;
        if (filePath.empty()) {
            res.friendlyError = "No file selected to stage.";
        } else {
            res = runGitCommand(repoRoot, {"add", "--", filePath});
        }
        if (callback) {
            callback(std::move(res));
        }
    });
}

void GitService::unstageFileAsync(const std::filesystem::path& repoRoot,
                                  const std::string& filePath,
                                  std::function<void(GitOperationResult)> callback) {
    enqueueTask([this, repoRoot, filePath, callback = std::move(callback)]() {
        GitOperationResult res;
        if (filePath.empty()) {
            res.friendlyError = "No file selected to unstage.";
        } else {
            res = runGitCommand(repoRoot, {"restore", "--staged", "--", filePath});
            if (!res.ok) {
                // Fallback for repositories with no initial commit yet (unborn HEAD).
                res = runGitCommand(repoRoot, {"rm", "--cached", "-q", "--", filePath});
            }
        }
        if (callback) {
            callback(std::move(res));
        }
    });
}

void GitService::commitAsync(const std::filesystem::path& repoRoot,
                             const std::string& message,
                             std::function<void(GitOperationResult)> callback) {
    enqueueTask([this, repoRoot, message, callback = std::move(callback)]() {
        GitOperationResult res;
        if (message.empty()) {
            res.friendlyError = "Commit message cannot be empty.";
        } else {
            res = runGitCommand(repoRoot, {"commit", "-m", message});
        }
        if (callback) {
            callback(std::move(res));
        }
    });
}

void GitService::switchBranchAsync(const std::filesystem::path& repoRoot,
                                   const std::string& branchName,
                                   std::function<void(GitOperationResult)> callback) {
    enqueueTask([this, repoRoot, branchName, callback = std::move(callback)]() {
        GitOperationResult res;
        if (branchName.empty()) {
            res.friendlyError = "Branch name cannot be empty.";
        } else {
            res = runGitCommand(repoRoot, {"switch", branchName});
        }
        if (callback) {
            callback(std::move(res));
        }
    });
}

} // namespace forge::git
