#include "execution/GccClangBuildService.hpp"
#include "execution/LocalExecutionService.hpp"

#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>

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
    std::string streamedStderr;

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

} // namespace

class ForgeExecutionServiceTest final : public QObject {
    Q_OBJECT

private slots:
    void normalOutputWithArgumentsAndWorkingDir() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());
        std::filesystem::create_directories(root / "sub");

        const auto bin = compileHelper(
            root, "normal.cpp",
            "#include <filesystem>\n"
            "#include <iostream>\n"
            "int main(int argc, char* argv[]) {\n"
            "    std::cout << \"ARG=\" << (argc > 1 ? argv[1] : \"\") << \"\\n\";\n"
            "    std::cout << \"CWD=\" << std::filesystem::current_path().filename().string() << \"\\n\";\n"
            "    std::cerr << \"ERR_STREAM\\n\";\n"
            "    return 0;\n"
            "}\n",
            1);
        QVERIFY(!bin.empty());

        forge::execution::LocalExecutionService runner;
        ExecWaiter waiter;

        forge::execution::ExecutionRequest req;
        req.jobId = 10;
        req.workspaceRoot = root;
        req.executablePath = bin;
        req.arguments = {"ARG_OK"};
        req.workingDirectory = "sub";

        std::string err;
        QVERIFY2(runner.startExecution(
                     req,
                     forge::execution::ExecutionCallbacks{
                         .onStateChanged = {},
                         .onStdout =
                             [&](forge::execution::JobId, std::string_view chunk) {
                                 std::scoped_lock lock(waiter.mutex);
                                 waiter.streamedStdout.append(chunk);
                             },
                         .onStderr =
                             [&](forge::execution::JobId, std::string_view chunk) {
                                 std::scoped_lock lock(waiter.mutex);
                                 waiter.streamedStderr.append(chunk);
                             },
                         .onCompleted =
                             [&](const forge::execution::ExecutionResult& res) {
                                 {
                                     std::scoped_lock lock(waiter.mutex);
                                     waiter.result = res;
                                 }
                                 waiter.cv.notify_all();
                             },
                     },
                     err),
                 err.c_str());

        QVERIFY(waiter.wait(std::chrono::milliseconds(5'000)));
        const auto& res = *waiter.result;
        QCOMPARE(res.metadata.finalState, forge::execution::JobState::Completed);
        QVERIFY(res.metadata.exitStatus.exitedNormally);
        QCOMPARE(res.metadata.exitStatus.exitCode, 0);
        QVERIFY(res.metadata.startedAt.has_value());
        QVERIFY(res.metadata.finishedAt.has_value());
        QVERIFY(*res.metadata.finishedAt >= *res.metadata.startedAt);
        QVERIFY(res.stdoutText.find("ARG=ARG_OK") != std::string::npos);
        QVERIFY(res.stdoutText.find("CWD=sub") != std::string::npos);
        QCOMPARE(res.stderrText, std::string("ERR_STREAM\n"));
        QCOMPARE(waiter.streamedStdout, res.stdoutText);
        QCOMPARE(waiter.streamedStderr, res.stderrText);
    }

    void readsStandardInput() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "echo_stdin.cpp",
            "#include <iostream>\n"
            "#include <string>\n"
            "int main() {\n"
            "    std::string line;\n"
            "    while (std::getline(std::cin, line)) {\n"
            "        std::cout << \"IN:\" << line << \"\\n\";\n"
            "    }\n"
            "    return 0;\n"
            "}\n",
            2);
        QVERIFY(!bin.empty());

        forge::execution::LocalExecutionService runner;
        ExecWaiter waiter;

        forge::execution::ExecutionRequest req;
        req.jobId = 20;
        req.workspaceRoot = root;
        req.executablePath = bin;
        req.stdinData = "alpha\nbeta\n";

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

        QVERIFY(waiter.wait(std::chrono::milliseconds(5'000)));
        QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Completed);
        QCOMPARE(waiter.result->stdoutText, std::string("IN:alpha\nIN:beta\n"));
    }

    void capturesNonZeroExitCode() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "exit42.cpp", "int main() { return 42; }\n", 3);
        QVERIFY(!bin.empty());

        forge::execution::LocalExecutionService runner;
        ExecWaiter waiter;

        forge::execution::ExecutionRequest req;
        req.jobId = 30;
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

        QVERIFY(waiter.wait(std::chrono::milliseconds(5'000)));
        QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Failed);
        QVERIFY(waiter.result->metadata.exitStatus.exitedNormally);
        QCOMPARE(waiter.result->metadata.exitStatus.exitCode, 42);
    }

    void handlesEmptyOutput() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "silent.cpp", "int main() { return 0; }\n", 4);
        QVERIFY(!bin.empty());

        forge::execution::LocalExecutionService runner;
        ExecWaiter waiter;

        forge::execution::ExecutionRequest req;
        req.jobId = 40;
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

        QVERIFY(waiter.wait(std::chrono::milliseconds(5'000)));
        QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Completed);
        QCOMPARE(waiter.result->metadata.exitStatus.exitCode, 0);
        QVERIFY(waiter.result->stdoutText.empty());
        QVERIFY(waiter.result->stderrText.empty());
    }

    void boundsLargeOutputWithoutHanging() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        // Emit 256 KiB of stdout (4096 lines x 64 bytes).
        const auto bin = compileHelper(
            root, "noisy.cpp",
            "#include <iostream>\n"
            "#include <string>\n"
            "int main() {\n"
            "    const std::string line(63, 'A');\n"
            "    for (int i = 0; i < 4096; ++i) {\n"
            "        std::cout << line << '\\n';\n"
            "    }\n"
            "    return 0;\n"
            "}\n",
            5);
        QVERIFY(!bin.empty());

        forge::execution::LocalExecutionService runner;
        ExecWaiter waiter;
        std::size_t streamedBytes = 0;

        forge::execution::ExecutionRequest req;
        req.jobId = 50;
        req.workspaceRoot = root;
        req.executablePath = bin;
        req.maxCapturedBytes = 4096;

        std::string err;
        QVERIFY(runner.startExecution(
            req,
            forge::execution::ExecutionCallbacks{
                .onStateChanged = {},
                .onStdout =
                    [&](forge::execution::JobId, std::string_view chunk) {
                        std::scoped_lock lock(waiter.mutex);
                        streamedBytes += chunk.size();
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

        QVERIFY(waiter.wait(std::chrono::milliseconds(10'000)));
        QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Completed);
        QCOMPARE(waiter.result->metadata.exitStatus.exitCode, 0);
        QVERIFY(waiter.result->stdoutTruncated);
        QCOMPARE(waiter.result->stdoutText.size(), static_cast<std::size_t>(4096));
        QCOMPARE(streamedBytes, static_cast<std::size_t>(4096 * 64));
    }

    void interactiveStdinWaitsAndReceivesInputWhileRunning() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "interactive.cpp",
            "#include <iostream>\n"
            "#include <string>\n"
            "int main() {\n"
            "    std::cout << \"NAME?> \" << std::flush;\n"
            "    std::string name;\n"
            "    if (std::getline(std::cin, name)) {\n"
            "        std::cout << \"HELLO:\" << name << \"\\n\";\n"
            "    }\n"
            "    return 0;\n"
            "}\n",
            6);
        QVERIFY(!bin.empty());

        forge::execution::LocalExecutionService runner;
        ExecWaiter waiter;

        forge::execution::ExecutionRequest req;
        req.jobId = 60;
        req.workspaceRoot = root;
        req.executablePath = bin;
        req.interactiveStdin = true;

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
                return waiter.streamedStdout.find("NAME?> ") != std::string::npos;
            }));
            QVERIFY(!waiter.result.has_value());
        }

        QVERIFY(runner.writeStdin(60, "FORGE\n"));
        QVERIFY(waiter.wait(std::chrono::milliseconds(5000)));
        QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Completed);
        QCOMPARE(waiter.result->stdoutText, std::string("NAME?> HELLO:FORGE\n"));
    }
};

QTEST_MAIN(ForgeExecutionServiceTest)
#include "execution_service_test.moc"
