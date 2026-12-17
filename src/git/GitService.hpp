#pragma once

#include "git/GitTypes.hpp"

#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace forge::git {

/// Asynchronous Git service executing the installed `git` binary via ProcessRunner
/// on a dedicated serialized worker thread so index operations never race and the UI never blocks.
class GitService final {
public:
    explicit GitService(std::string gitBinary = "git");
    ~GitService();

    GitService(const GitService&) = delete;
    GitService& operator=(const GitService&) = delete;

    void refreshStatusAsync(const std::filesystem::path& directory,
                            std::function<void(GitRepoStatus)> callback);

    void diffFileAsync(const std::filesystem::path& repoRoot,
                       const std::string& filePath,
                       bool staged,
                       bool untracked,
                       std::function<void(GitOperationResult)> callback);

    void stageFileAsync(const std::filesystem::path& repoRoot,
                        const std::string& filePath,
                        std::function<void(GitOperationResult)> callback);

    void unstageFileAsync(const std::filesystem::path& repoRoot,
                          const std::string& filePath,
                          std::function<void(GitOperationResult)> callback);

    void commitAsync(const std::filesystem::path& repoRoot,
                     const std::string& message,
                     std::function<void(GitOperationResult)> callback);

    void switchBranchAsync(const std::filesystem::path& repoRoot,
                           const std::string& branchName,
                           std::function<void(GitOperationResult)> callback);

private:
    void enqueueTask(std::function<void()> task);
    void workerLoop(std::stop_token stopToken);
    [[nodiscard]] GitOperationResult runGitCommand(const std::filesystem::path& workDir,
                                                   std::vector<std::string> args,
                                                   bool allowExitCodeOne = false) const;

    std::string gitBinary_;
    std::mutex queueMutex_;
    std::condition_variable_any queueCv_;
    std::deque<std::function<void()>> tasks_;
    std::jthread worker_;
};

} // namespace forge::git
