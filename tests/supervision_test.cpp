#include "execution/GccClangBuildService.hpp"
#include "execution/LocalExecutionService.hpp"

#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <sys/wait.h>
#include <thread>
#include <vector>

namespace {

struct BuildWaiter {
    std::mutex mutex;
    std::condition_variable cv;
    std::optional<forge::execution::BuildResult> result;

    bool wait(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex);
        return cv.wait_for(lock, timeout, [&]() { return result.has_value(); });
    }
};

struct ExecWaiter {
    std::mutex mutex;
    std::condition_variable cv;
    std::optional<forge::execution::ExecutionResult> result;
    std::string streamedStdout;

    bool wait(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex);
        return cv.wait_for(lock, timeout, [&]() { return result.has_value(); });
    }
};

std::filesystem::path compileHelper(const std::filesystem::path& root,
                                    const std::string& fileName,
                                    const std::string& sourceCode,
                                    forge::execution::JobId jobId) {
    const auto srcPath = root / fileName;
    {
        std::ofstream out(srcPath);
        out << sourceCode;
    }

    forge::execution::GccClangBuildService builder;
    BuildWaiter waiter;

    forge::execution::BuildRequest req;
    req.jobId = jobId;
    req.workspaceRoot = root;
    req.sourceFiles = {fileName};
    req.outputBinary = std::filesystem::path("bin") / srcPath.stem();

    std::string err;
    if (!builder.startBuild(
            req,
            forge::execution::BuildCallbacks{
                .onStateChanged = {},
                .onCompilerOutput = {},
                .onCompleted =
                    [&](const forge::execution::BuildResult& res) {
                        {
                            std::scoped_lock lock(waiter.mutex);
                            waiter.result = res;
                        }
                        waiter.cv.notify_all();
                    },
            },
            err)) {
        return {};
    }
    if (!waiter.wait(std::chrono::milliseconds(15'000)) ||
        waiter.result->metadata.finalState != forge::execution::JobState::Completed) {
        return {};
    }
    return waiter.result->outputBinary;
}

std::size_t countOpenFileDescriptors() {
    std::size_t count = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd", ec)) {
        (void)entry;
        ++count;
    }
    return count;
}

std::vector<pid_t> parseChildPids(const std::string& output) {
    std::vector<pid_t> pids;
    const auto pos = output.find("CHILD_PIDS:");
    if (pos == std::string::npos) {
        return pids;
    }
    const auto lineEnd = output.find('\n', pos);
    const std::string slice =
        output.substr(pos + 11, lineEnd == std::string::npos ? std::string::npos : lineEnd - (pos + 11));
    std::stringstream ss(slice);
    std::string token;
    while (std::getline(ss, token, ',')) {
        if (!token.empty()) {
            pids.push_back(static_cast<pid_t>(std::stol(token)));
        }
    }
    return pids;
}

} // namespace

class ForgeSupervisionTest final : public QObject {
    Q_OBJECT

private slots:
    void timeoutTerminatesProcessAndCleansTempFiles() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "sleeper.cpp",
            "#include <unistd.h>\n"
            "int main() { ::sleep(10); return 0; }\n",
            1);
        QVERIFY(!bin.empty());

        const auto scratchFile = root / "scratch.tmp";
        {
            std::ofstream out(scratchFile);
            out << "temp";
        }
        QVERIFY(std::filesystem::exists(scratchFile));

        forge::execution::LocalExecutionService runner;
        ExecWaiter waiter;

        forge::execution::ExecutionRequest req;
        req.jobId = 100;
        req.workspaceRoot = root;
        req.executablePath = bin;
        req.cleanupPaths = {"scratch.tmp"};
        req.limits.timeout = std::chrono::milliseconds(200);

        std::string err;
        QVERIFY(runner.startExecution(
            req,
            forge::execution::ExecutionCallbacks{
                .onStateChanged = {},
                .onStdout = {},
                .onStderr = {},
                .onCompleted =
                    [&](const forge::execution::ExecutionResult& res) {
                        {
                            std::scoped_lock lock(waiter.mutex);
                            waiter.result = res;
                        }
                        waiter.cv.notify_all();
                    },
            },
            err));

        QVERIFY(waiter.wait(std::chrono::milliseconds(5000)));
        const auto& res = *waiter.result;
        QCOMPARE(res.metadata.finalState, forge::execution::JobState::TimedOut);
        QVERIFY(res.metadata.exitStatus.timedOut);
        QVERIFY(res.metadata.rootPid > 0);
        QCOMPARE(res.metadata.processGroupId, res.metadata.rootPid);
        QVERIFY(!std::filesystem::exists(scratchFile));

        int status = 0;
        QCOMPARE(::waitpid(res.metadata.rootPid, &status, WNOHANG), -1);
        QCOMPARE(errno, ECHILD);
    }

    void cancellationTerminatesProcess() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "sleeper_cancel.cpp",
            "#include <unistd.h>\n"
            "int main() { ::sleep(10); return 0; }\n",
            2);
        QVERIFY(!bin.empty());

        forge::execution::LocalExecutionService runner;
        ExecWaiter waiter;

        forge::execution::ExecutionRequest req;
        req.jobId = 200;
        req.workspaceRoot = root;
        req.executablePath = bin;
        req.limits.timeout = std::chrono::milliseconds(10'000);

        std::string err;
        QVERIFY(runner.startExecution(
            req,
            forge::execution::ExecutionCallbacks{
                .onStateChanged = {},
                .onStdout = {},
                .onStderr = {},
                .onCompleted =
                    [&](const forge::execution::ExecutionResult& res) {
                        {
                            std::scoped_lock lock(waiter.mutex);
                            waiter.result = res;
                        }
                        waiter.cv.notify_all();
                    },
            },
            err));

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        QVERIFY(runner.cancelExecution(200));

        QVERIFY(waiter.wait(std::chrono::milliseconds(5000)));
        QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Cancelled);
        QVERIFY(waiter.result->metadata.exitStatus.cancelled);

        int status = 0;
        QCOMPARE(::waitpid(waiter.result->metadata.rootPid, &status, WNOHANG), -1);
        QCOMPARE(errno, ECHILD);
    }

    void terminatesSpawnedChildProcessesWithoutOrphans() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "forker.cpp",
            "#include <iostream>\n"
            "#include <unistd.h>\n"
            "int main() {\n"
            "    pid_t p1 = ::fork();\n"
            "    if (p1 == 0) { ::sleep(30); ::_exit(0); }\n"
            "    pid_t p2 = ::fork();\n"
            "    if (p2 == 0) { ::sleep(30); ::_exit(0); }\n"
            "    std::cout << \"CHILD_PIDS:\" << p1 << \",\" << p2 << \"\\n\" << std::flush;\n"
            "    ::sleep(30);\n"
            "    return 0;\n"
            "}\n",
            3);
        QVERIFY(!bin.empty());

        forge::execution::LocalExecutionService runner;
        ExecWaiter waiter;

        forge::execution::ExecutionRequest req;
        req.jobId = 300;
        req.workspaceRoot = root;
        req.executablePath = bin;
        req.enableSandbox = false;
        req.limits.timeout = std::chrono::milliseconds(10'000);

        std::string err;
        QVERIFY(runner.startExecution(
            req,
            forge::execution::ExecutionCallbacks{
                .onStateChanged = {},
                .onStdout =
                    [&](forge::execution::JobId, std::string_view chunk) {
                        {
                            std::scoped_lock lock(waiter.mutex);
                            waiter.streamedStdout.append(chunk);
                        }
                        waiter.cv.notify_all();
                    },
                .onStderr = {},
                .onCompleted =
                    [&](const forge::execution::ExecutionResult& res) {
                        {
                            std::scoped_lock lock(waiter.mutex);
                            waiter.result = res;
                        }
                        waiter.cv.notify_all();
                    },
            },
            err));

        {
            std::unique_lock lock(waiter.mutex);
            QVERIFY(waiter.cv.wait_for(lock, std::chrono::milliseconds(3000), [&]() {
                return waiter.streamedStdout.find('\n') != std::string::npos;
            }));
        }

        const auto childPids = parseChildPids(waiter.streamedStdout);
        QCOMPARE(childPids.size(), static_cast<std::size_t>(2));

        QVERIFY(runner.cancelExecution(300));
        QVERIFY(waiter.wait(std::chrono::milliseconds(5000)));
        QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Cancelled);

        // Give kernel a brief moment to finalize process cleanup, then verify zero orphans.
        for (const pid_t childPid : childPids) {
            for (int attempt = 0; attempt < 30 && ::kill(childPid, 0) == 0; ++attempt) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            QCOMPARE(::kill(childPid, 0), -1);
            QCOMPARE(errno, ESRCH);
        }
    }

    void handlesCancelRaceOnFastExitingProcess() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "fast.cpp", "int main() { return 0; }\n", 4);
        QVERIFY(!bin.empty());

        forge::execution::LocalExecutionService runner;
        for (int i = 0; i < 5; ++i) {
            ExecWaiter waiter;
            forge::execution::ExecutionRequest req;
            req.jobId = static_cast<forge::execution::JobId>(400 + i);
            req.workspaceRoot = root;
            req.executablePath = bin;

            std::string err;
            QVERIFY(runner.startExecution(
                req,
                forge::execution::ExecutionCallbacks{
                    .onStateChanged = {},
                    .onStdout = {},
                    .onStderr = {},
                    .onCompleted =
                        [&](const forge::execution::ExecutionResult& res) {
                            {
                                std::scoped_lock lock(waiter.mutex);
                                waiter.result = res;
                            }
                            waiter.cv.notify_all();
                        },
                },
                err));

            runner.cancelExecution(req.jobId);
            QVERIFY(waiter.wait(std::chrono::milliseconds(5000)));
            const auto st = waiter.result->metadata.finalState;
            QVERIFY(st == forge::execution::JobState::Completed ||
                    st == forge::execution::JobState::Cancelled);

            int status = 0;
            QCOMPARE(::waitpid(waiter.result->metadata.rootPid, &status, WNOHANG), -1);
            QCOMPARE(errno, ECHILD);
        }
    }

    void repeatedExecutionsLeakZeroFileDescriptors() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "repeat.cpp",
            "#include <iostream>\n"
            "int main() { std::cout << \"OK\\n\"; return 0; }\n",
            5);
        QVERIFY(!bin.empty());

        const std::size_t baselineFds = countOpenFileDescriptors();
        forge::execution::LocalExecutionService runner;

        for (int i = 0; i < 8; ++i) {
            ExecWaiter waiter;
            forge::execution::ExecutionRequest req;
            req.jobId = static_cast<forge::execution::JobId>(500 + i);
            req.workspaceRoot = root;
            req.executablePath = bin;

            std::string err;
            QVERIFY(runner.startExecution(
                req,
                forge::execution::ExecutionCallbacks{
                    .onStateChanged = {},
                    .onStdout = {},
                    .onStderr = {},
                    .onCompleted =
                        [&](const forge::execution::ExecutionResult& res) {
                            {
                                std::scoped_lock lock(waiter.mutex);
                                waiter.result = res;
                            }
                            waiter.cv.notify_all();
                        },
                },
                err));
            QVERIFY(waiter.wait(std::chrono::milliseconds(5000)));
            QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Completed);
        }

        QCOMPARE(countOpenFileDescriptors(), baselineFds);
    }
};

QTEST_MAIN(ForgeSupervisionTest)
#include "supervision_test.moc"
