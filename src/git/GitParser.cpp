#include "git/GitParser.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace forge::git {
namespace {

std::string trimCr(std::string_view sv) {
    while (!sv.empty() && (sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return std::string(sv);
}

std::string unquoteIfQuoted(std::string_view sv) {
    if (sv.size() >= 2 && sv.front() == '"' && sv.back() == '"') {
        sv.remove_prefix(1);
        sv.remove_suffix(1);
    }
    return std::string(sv);
}

GitFileState mapStatusChar(char ch) noexcept {
    switch (ch) {
    case 'M':
        return GitFileState::Modified;
    case 'A':
        return GitFileState::Added;
    case 'D':
        return GitFileState::Deleted;
    case 'R':
        return GitFileState::Renamed;
    case 'C':
        return GitFileState::Copied;
    case '?':
        return GitFileState::Untracked;
    case 'U':
        return GitFileState::Conflicted;
    case ' ':
    default:
        return GitFileState::Unmodified;
    }
}

bool isConflictPair(char x, char y) noexcept {
    if (x == 'U' || y == 'U') {
        return true;
    }
    return (x == 'D' && y == 'D') || (x == 'A' && y == 'A');
}

bool containsInsensitive(std::string_view haystack, std::string_view needle) {
    if (needle.empty() || haystack.size() < needle.size()) {
        return false;
    }
    auto it = std::search(
        haystack.begin(), haystack.end(), needle.begin(), needle.end(),
        [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) ==
                   std::tolower(static_cast<unsigned char>(b));
        });
    return it != haystack.end();
}

} // namespace

void GitParser::parsePorcelainV1Status(std::string_view output,
                                       std::string& branchOut,
                                       std::vector<GitStatusEntry>& entriesOut) {
    branchOut.clear();
    entriesOut.clear();

    std::size_t pos = 0;
    while (pos < output.size()) {
        std::size_t nl = output.find('\n', pos);
        if (nl == std::string_view::npos) {
            nl = output.size();
        }
        std::string line = trimCr(output.substr(pos, nl - pos));
        pos = nl + 1;

        if (line.empty()) {
            continue;
        }

        if (line.rfind("## ", 0) == 0) {
            std::string_view header(line.data() + 3, line.size() - 3);
            static constexpr std::string_view kNoCommits = "No commits yet on ";
            static constexpr std::string_view kInitialCommit = "Initial commit on ";
            if (header.rfind(kNoCommits, 0) == 0) {
                header.remove_prefix(kNoCommits.size());
            } else if (header.rfind(kInitialCommit, 0) == 0) {
                header.remove_prefix(kInitialCommit.size());
            }
            if (header.rfind("HEAD (no branch)", 0) == 0) {
                branchOut = "HEAD (detached)";
            } else {
                const std::size_t dots = header.find("...");
                if (dots != std::string_view::npos) {
                    header = header.substr(0, dots);
                }
                const std::size_t bracket = header.find(" [");
                if (bracket != std::string_view::npos) {
                    header = header.substr(0, bracket);
                }
                branchOut = std::string(header);
            }
            continue;
        }

        if (line.size() < 4 || line[2] != ' ') {
            continue;
        }

        const char x = line[0];
        const char y = line[1];
        std::string_view pathPart(line.data() + 3, line.size() - 3);

        GitStatusEntry entry;
        if (x == '?' && y == '?') {
            entry.indexStatus = GitFileState::Untracked;
            entry.worktreeStatus = GitFileState::Untracked;
        } else if (isConflictPair(x, y)) {
            entry.indexStatus = GitFileState::Conflicted;
            entry.worktreeStatus = GitFileState::Conflicted;
        } else {
            entry.indexStatus = mapStatusChar(x);
            entry.worktreeStatus = mapStatusChar(y);
        }

        if (x == 'R' || x == 'C') {
            const std::size_t arrow = pathPart.find(" -> ");
            if (arrow != std::string_view::npos) {
                entry.originalPath = unquoteIfQuoted(pathPart.substr(0, arrow));
                entry.path = unquoteIfQuoted(pathPart.substr(arrow + 4));
            } else {
                entry.path = unquoteIfQuoted(pathPart);
            }
        } else {
            entry.path = unquoteIfQuoted(pathPart);
        }

        if (!entry.path.empty()) {
            entriesOut.push_back(std::move(entry));
        }
    }
}

std::vector<std::string> GitParser::parseBranchList(std::string_view output) {
    std::vector<std::string> branches;
    std::size_t pos = 0;
    while (pos < output.size()) {
        std::size_t nl = output.find('\n', pos);
        if (nl == std::string_view::npos) {
            nl = output.size();
        }
        std::string line = trimCr(output.substr(pos, nl - pos));
        pos = nl + 1;
        while (!line.empty() && (line.front() == ' ' || line.front() == '*' || line.front() == '\t')) {
            line.erase(line.begin());
        }
        if (!line.empty()) {
            branches.push_back(std::move(line));
        }
    }
    return branches;
}

std::vector<GitCommitInfo> GitParser::parseCommitLog(std::string_view output) {
    std::vector<GitCommitInfo> commits;
    std::size_t pos = 0;
    while (pos < output.size()) {
        std::size_t nl = output.find('\n', pos);
        if (nl == std::string_view::npos) {
            nl = output.size();
        }
        const std::string line = trimCr(output.substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty()) {
            continue;
        }

        std::vector<std::string> fields;
        std::stringstream ss(line);
        std::string part;
        while (std::getline(ss, part, '\x1f')) {
            fields.push_back(part);
        }
        if (fields.size() >= 4) {
            GitCommitInfo info;
            info.shortHash = std::move(fields[0]);
            info.author = std::move(fields[1]);
            info.date = std::move(fields[2]);
            info.subject = std::move(fields[3]);
            commits.push_back(std::move(info));
        }
    }
    return commits;
}

std::string GitParser::classifyGitError(int exitCode,
                                        std::string_view stderrText,
                                        std::string_view stdoutText) {
    std::string combined;
    combined.reserve(stderrText.size() + stdoutText.size() + 1);
    combined.append(stderrText);
    if (!stderrText.empty() && !stdoutText.empty()) {
        combined.push_back('\n');
    }
    combined.append(stdoutText);

    if (containsInsensitive(combined, "not a git repository")) {
        return "Not a valid Git repository. Initialize a repository or open a folder inside one.";
    }
    if (containsInsensitive(combined, "Author identity unknown") ||
        containsInsensitive(combined, "Please tell me who you are") ||
        containsInsensitive(combined, "unable to auto-detect email address")) {
        return "Git identity is not configured (user.name / user.email). Set them with `git config user.name` and `git config user.email`.";
    }
    if (containsInsensitive(combined, "unmerged") ||
        containsInsensitive(combined, "fix conflicts") ||
        containsInsensitive(combined, "unresolved conflict") ||
        containsInsensitive(combined, "CONFLICT")) {
        return "Merge conflict detected. Resolve conflicted files and stage them before committing or switching branches.";
    }
    if (containsInsensitive(combined, "would be overwritten by checkout") ||
        containsInsensitive(combined, "would be overwritten by merge") ||
        containsInsensitive(combined, "commit your changes or stash them")) {
        return "Cannot switch branch safely because local uncommitted changes would be overwritten. Commit or discard changes first.";
    }
    if (containsInsensitive(combined, "nothing to commit")) {
        return "Nothing to commit: stage modified or untracked files first.";
    }
    if (containsInsensitive(combined, "No such file") ||
        containsInsensitive(combined, "not found")) {
        return std::string(stderrText.empty() ? stdoutText : stderrText);
    }

    if (!stderrText.empty()) {
        return trimCr(stderrText);
    }
    if (!stdoutText.empty()) {
        return trimCr(stdoutText);
    }
    return "Git command failed with exit code " + std::to_string(exitCode) + ".";
}

} // namespace forge::git
