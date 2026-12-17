#include "git/GitTypes.hpp"

namespace forge::git {

const char* toString(GitFileState state) noexcept {
    switch (state) {
    case GitFileState::Unmodified:
        return "Unmodified";
    case GitFileState::Modified:
        return "Modified";
    case GitFileState::Added:
        return "Added";
    case GitFileState::Deleted:
        return "Deleted";
    case GitFileState::Renamed:
        return "Renamed";
    case GitFileState::Copied:
        return "Copied";
    case GitFileState::Untracked:
        return "Untracked";
    case GitFileState::Conflicted:
        return "Conflicted";
    }
    return "Unknown";
}

const char* shortBadge(GitFileState state) noexcept {
    switch (state) {
    case GitFileState::Unmodified:
        return " ";
    case GitFileState::Modified:
        return "M";
    case GitFileState::Added:
        return "A";
    case GitFileState::Deleted:
        return "D";
    case GitFileState::Renamed:
        return "R";
    case GitFileState::Copied:
        return "C";
    case GitFileState::Untracked:
        return "?";
    case GitFileState::Conflicted:
        return "!";
    }
    return " ";
}

bool GitStatusEntry::isStaged() const noexcept {
    return indexStatus != GitFileState::Unmodified &&
           indexStatus != GitFileState::Untracked &&
           indexStatus != GitFileState::Conflicted;
}

bool GitStatusEntry::hasUnstagedChanges() const noexcept {
    return worktreeStatus != GitFileState::Unmodified;
}

bool GitStatusEntry::isConflicted() const noexcept {
    return indexStatus == GitFileState::Conflicted ||
           worktreeStatus == GitFileState::Conflicted;
}

} // namespace forge::git
