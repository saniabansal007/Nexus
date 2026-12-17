#pragma once

#include <string>
#include <vector>

namespace forge::git {

enum class GitFileState {
    Unmodified,
    Modified,
    Added,
    Deleted,
    Renamed,
    Copied,
    Untracked,
    Conflicted
};

[[nodiscard]] const char* toString(GitFileState state) noexcept;
[[nodiscard]] const char* shortBadge(GitFileState state) noexcept;

struct GitStatusEntry {
    std::string path;
    std::string originalPath;
    GitFileState indexStatus{GitFileState::Unmodified};
    GitFileState worktreeStatus{GitFileState::Unmodified};

    [[nodiscard]] bool isStaged() const noexcept;
    [[nodiscard]] bool hasUnstagedChanges() const noexcept;
    [[nodiscard]] bool isConflicted() const noexcept;
};

struct GitCommitInfo {
    std::string shortHash;
    std::string author;
    std::string date;
    std::string subject;
};

struct GitRepoStatus {
    bool isRepository{false};
    std::string repoRoot;
    std::string branch;
    std::vector<GitStatusEntry> entries;
    std::vector<std::string> branches;
    std::vector<GitCommitInfo> recentCommits;
    bool hasConflicts{false};
    std::string errorMessage;
};

struct GitOperationResult {
    bool ok{false};
    int exitCode{0};
    std::string stdoutText;
    std::string stderrText;
    std::string friendlyError;
};

} // namespace forge::git
