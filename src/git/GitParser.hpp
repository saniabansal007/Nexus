#pragma once

#include "git/GitTypes.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace forge::git {

/// Stateless parser for Git CLI outputs and error classification.
class GitParser {
public:
    static void parsePorcelainV1Status(std::string_view output,
                                       std::string& branchOut,
                                       std::vector<GitStatusEntry>& entriesOut);

    [[nodiscard]] static std::vector<std::string> parseBranchList(std::string_view output);

    [[nodiscard]] static std::vector<GitCommitInfo> parseCommitLog(std::string_view output);

    [[nodiscard]] static std::string classifyGitError(int exitCode,
                                                        std::string_view stderrText,
                                                        std::string_view stdoutText);
};

} // namespace forge::git
