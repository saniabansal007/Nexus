#include "git/GitParser.hpp"
#include "git/GitService.hpp"

#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <condition_variable>
#include <fstream>
#include <mutex>

using namespace forge::git;

namespace {

bool runGitSync(const QString& dir, const QStringList& args,
                const QProcessEnvironment* env = nullptr) {
    QProcess p;
    p.setWorkingDirectory(dir);
    if (env) {
        p.setProcessEnvironment(*env);
    }
    p.start(QStringLiteral("git"), args);
    return p.waitForFinished(10'000) && p.exitStatus() == QProcess::NormalExit &&
           p.exitCode() == 0;
}

template <typename T>
T awaitAsync(const std::function<void(std::function<void(T)>)>& fn) {
    std::mutex mtx;
    std::condition_variable cv;
    bool done = false;
    T result{};
    fn([&](T value) {
        std::lock_guard<std::mutex> lock(mtx);
        result = std::move(value);
        done = true;
        cv.notify_one();
    });
    std::unique_lock<std::mutex> lock(mtx);
    cv.wait_for(lock, std::chrono::seconds(10), [&]() { return done; });
    return result;
}

} // namespace

class ForgeGitTest final : public QObject {
    Q_OBJECT

private slots:
    void parsesPorcelainStatusModifiedAddedDeletedUntrackedAndConflicted();
    void classifiesErrorsForConflictsMissingIdentityAndInvalidRepo();
    void handlesNonRepositoryAndCommandFailures();
    void stagesUnstagesDiffsCommitsAndSwitchesBranches();
};

void ForgeGitTest::parsesPorcelainStatusModifiedAddedDeletedUntrackedAndConflicted() {
    const std::string output =
        "## main...origin/main [ahead 1]\n"
        "M  src/main.cpp\n"
        " M include/app.hpp\n"
        "A  new_file.cpp\n"
        "D  removed.cpp\n"
        "R  old.txt -> renamed.txt\n"
        "?? untracked.txt\n"
        "UU conflict.cpp\n";

    std::string branch;
    std::vector<GitStatusEntry> entries;
    GitParser::parsePorcelainV1Status(output, branch, entries);

    QCOMPARE(branch, std::string("main"));
    QCOMPARE(entries.size(), std::size_t{7});

    QCOMPARE(entries[0].path, std::string("src/main.cpp"));
    QCOMPARE(entries[0].indexStatus, GitFileState::Modified);
    QCOMPARE(entries[0].worktreeStatus, GitFileState::Unmodified);
    QVERIFY(entries[0].isStaged());

    QCOMPARE(entries[1].path, std::string("include/app.hpp"));
    QCOMPARE(entries[1].worktreeStatus, GitFileState::Modified);
    QVERIFY(entries[1].hasUnstagedChanges());

    QCOMPARE(entries[2].indexStatus, GitFileState::Added);
    QCOMPARE(entries[3].indexStatus, GitFileState::Deleted);
    QCOMPARE(entries[4].indexStatus, GitFileState::Renamed);
    QCOMPARE(entries[4].originalPath, std::string("old.txt"));
    QCOMPARE(entries[4].path, std::string("renamed.txt"));
    QCOMPARE(entries[5].worktreeStatus, GitFileState::Untracked);
    QVERIFY(entries[6].isConflicted());

    GitParser::parsePorcelainV1Status("## No commits yet on feature/init\n", branch, entries);
    QCOMPARE(branch, std::string("feature/init"));

    GitParser::parsePorcelainV1Status("## HEAD (no branch)\n", branch, entries);
    QCOMPARE(branch, std::string("HEAD (detached)"));
}

void ForgeGitTest::classifiesErrorsForConflictsMissingIdentityAndInvalidRepo() {
    QVERIFY(GitParser::classifyGitError(128, "fatal: not a git repository (or any of the parent directories): .git", "")
                .find("Not a valid Git repository") != std::string::npos);

    QVERIFY(GitParser::classifyGitError(128, "Author identity unknown\n*** Please tell me who you are.", "")
                .find("Git identity is not configured") != std::string::npos);

    QVERIFY(GitParser::classifyGitError(1, "error: Committing is not possible because you have unmerged files.", "")
                .find("Merge conflict") != std::string::npos);

    QVERIFY(GitParser::classifyGitError(1, "error: Your local changes to the following files would be overwritten by checkout:", "")
                .find("Cannot switch branch safely") != std::string::npos);
}

void ForgeGitTest::handlesNonRepositoryAndCommandFailures() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
        QSKIP("git executable not installed");
    }

    QTemporaryDir nonRepoDir;
    QVERIFY(nonRepoDir.isValid());

    GitService git;
    const auto nonRepoStatus = awaitAsync<GitRepoStatus>([&](auto cb) {
        git.refreshStatusAsync(nonRepoDir.path().toStdString(), std::move(cb));
    });
    QVERIFY(!nonRepoStatus.isRepository);
    QVERIFY(nonRepoStatus.errorMessage.find("Not a valid Git repository") != std::string::npos);

    // Real repository with empty commit message and invalid branch switch.
    QTemporaryDir repoDir;
    QVERIFY(repoDir.isValid());
    QVERIFY(runGitSync(repoDir.path(), {"init", "-b", "main"}));
    QVERIFY(runGitSync(repoDir.path(), {"config", "user.name", "FORGE Tester"}));
    QVERIFY(runGitSync(repoDir.path(), {"config", "user.email", "tester@forge.local"}));

    const auto emptyCommit = awaitAsync<GitOperationResult>([&](auto cb) {
        git.commitAsync(repoDir.path().toStdString(), "", std::move(cb));
    });
    QVERIFY(!emptyCommit.ok);
    QVERIFY(!emptyCommit.friendlyError.empty());

    const auto badBranch = awaitAsync<GitOperationResult>([&](auto cb) {
        git.switchBranchAsync(repoDir.path().toStdString(), "nonexistent-branch", std::move(cb));
    });
    QVERIFY(!badBranch.ok);
    QVERIFY(!badBranch.friendlyError.empty());

    // Simulate a merge conflict and verify status reports hasConflicts = true.
    const QString fileA = repoDir.filePath(QStringLiteral("shared.txt"));
    {
        std::ofstream out(fileA.toStdString());
        out << "base\n";
    }
    QVERIFY(runGitSync(repoDir.path(), {"add", "shared.txt"}));
    QVERIFY(runGitSync(repoDir.path(), {"commit", "-m", "base"}));
    QVERIFY(runGitSync(repoDir.path(), {"checkout", "-b", "side"}));
    {
        std::ofstream out(fileA.toStdString());
        out << "side change\n";
    }
    QVERIFY(runGitSync(repoDir.path(), {"commit", "-am", "side"}));
    QVERIFY(runGitSync(repoDir.path(), {"checkout", "main"}));
    {
        std::ofstream out(fileA.toStdString());
        out << "main change\n";
    }
    QVERIFY(runGitSync(repoDir.path(), {"commit", "-am", "main"}));

    // Merge returns non-zero due to conflict.
    QVERIFY(!runGitSync(repoDir.path(), {"merge", "side"}));

    const auto conflictStatus = awaitAsync<GitRepoStatus>([&](auto cb) {
        git.refreshStatusAsync(repoDir.path().toStdString(), std::move(cb));
    });
    QVERIFY(conflictStatus.isRepository);
    QVERIFY(conflictStatus.hasConflicts);
    QVERIFY(conflictStatus.errorMessage.find("Merge conflict") != std::string::npos);

    const auto conflictCommit = awaitAsync<GitOperationResult>([&](auto cb) {
        git.commitAsync(repoDir.path().toStdString(), "should fail", std::move(cb));
    });
    QVERIFY(!conflictCommit.ok);
    QVERIFY(conflictCommit.friendlyError.find("Merge conflict") != std::string::npos);
}

void ForgeGitTest::stagesUnstagesDiffsCommitsAndSwitchesBranches() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
        QSKIP("git executable not installed");
    }

    QTemporaryDir repoDir;
    QVERIFY(repoDir.isValid());
    QVERIFY(runGitSync(repoDir.path(), {"init", "-b", "main"}));
    QVERIFY(runGitSync(repoDir.path(), {"config", "user.name", "FORGE Tester"}));
    QVERIFY(runGitSync(repoDir.path(), {"config", "user.email", "tester@forge.local"}));

    const QString filePath = repoDir.filePath(QStringLiteral("hello.cpp"));
    {
        std::ofstream out(filePath.toStdString());
        out << "int x = 1;\n";
    }
    QVERIFY(runGitSync(repoDir.path(), {"add", "hello.cpp"}));
    QVERIFY(runGitSync(repoDir.path(), {"commit", "-m", "initial commit"}));
    QVERIFY(runGitSync(repoDir.path(), {"branch", "feature"}));

    // Edit hello.cpp
    {
        std::ofstream out(filePath.toStdString());
        out << "int x = 2;\n";
    }

    GitService git;
    const auto root = std::filesystem::path(repoDir.path().toStdString());

    const auto diffRes = awaitAsync<GitOperationResult>([&](auto cb) {
        git.diffFileAsync(root, "hello.cpp", false, false, std::move(cb));
    });
    QVERIFY(diffRes.ok);
    QVERIFY(diffRes.stdoutText.find("-int x = 1;") != std::string::npos);
    QVERIFY(diffRes.stdoutText.find("+int x = 2;") != std::string::npos);

    // Stage and unstage
    const auto stageRes = awaitAsync<GitOperationResult>([&](auto cb) {
        git.stageFileAsync(root, "hello.cpp", std::move(cb));
    });
    QVERIFY(stageRes.ok);

    auto st = awaitAsync<GitRepoStatus>([&](auto cb) {
        git.refreshStatusAsync(root, std::move(cb));
    });
    QCOMPARE(st.entries.size(), std::size_t{1});
    QCOMPARE(st.entries[0].indexStatus, GitFileState::Modified);

    const auto unstageRes = awaitAsync<GitOperationResult>([&](auto cb) {
        git.unstageFileAsync(root, "hello.cpp", std::move(cb));
    });
    QVERIFY(unstageRes.ok);

    st = awaitAsync<GitRepoStatus>([&](auto cb) {
        git.refreshStatusAsync(root, std::move(cb));
    });
    QCOMPARE(st.entries[0].indexStatus, GitFileState::Unmodified);
    QCOMPARE(st.entries[0].worktreeStatus, GitFileState::Modified);

    // Re-stage and commit
    QVERIFY(awaitAsync<GitOperationResult>([&](auto cb) {
        git.stageFileAsync(root, "hello.cpp", std::move(cb));
    }).ok);
    QVERIFY(awaitAsync<GitOperationResult>([&](auto cb) {
        git.commitAsync(root, "update x to 2", std::move(cb));
    }).ok);

    // Switch branch and verify commit history
    QVERIFY(awaitAsync<GitOperationResult>([&](auto cb) {
        git.switchBranchAsync(root, "feature", std::move(cb));
    }).ok);

    st = awaitAsync<GitRepoStatus>([&](auto cb) {
        git.refreshStatusAsync(root, std::move(cb));
    });
    QCOMPARE(st.branch, std::string("feature"));
    QVERIFY(!st.recentCommits.empty());
    QCOMPARE(st.recentCommits[0].subject, std::string("initial commit"));

    QVERIFY(awaitAsync<GitOperationResult>([&](auto cb) {
        git.switchBranchAsync(root, "main", std::move(cb));
    }).ok);
    st = awaitAsync<GitRepoStatus>([&](auto cb) {
        git.refreshStatusAsync(root, std::move(cb));
    });
    QCOMPARE(st.branch, std::string("main"));
    QCOMPARE(st.recentCommits.size(), std::size_t{2});
    QCOMPARE(st.recentCommits[0].subject, std::string("update x to 2"));
}

QTEST_MAIN(ForgeGitTest)
#include "git_test.moc"
