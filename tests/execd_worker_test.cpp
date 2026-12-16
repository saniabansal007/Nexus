#include "execution/GccClangBuildService.hpp"
#include "execution/WorkerExecutionService.hpp"

#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <thread>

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
    if (!waiter.wait(std::chrono::milliseconds(20'000)) ||
        waiter.result->metadata.finalState != forge::execution::JobState::Completed) {
        return {};
    }
    return waiter.result->outputBinary;
}

} // namespace

class ForgeExecdWorkerTest final : public QObject {
    Q_OBJECT

private slots:
    void executesProgramThroughIsolatedWorkerOverAfUnix() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "worker_ok.cpp",
            "#include <cerrno>\n"
            "#include <cstdlib>\n"
            "#include <iostream>\n"
            "#include <string>\n"
            "#include <sys/ptrace.h>\n"
            "int main(int argc, char* argv[]) {\n"
            "    std::string in;\n"
            "    std::getline(std::cin, in);\n"
            "    errno = 0;\n"
            "    long pt = ::ptrace(PTRACE_TRACEME, 0, nullptr, nullptr);\n"
            "    std::cout << \"ARG=\" << (argc > 1 ? argv[1] : \"\")\n"
            "              << \" IN=\" << in\n"
            "              << \" HOME=\" << (std::getenv(\"HOME\") ? \"SET\" : \"NULL\")\n"
            "              << \" PTRACE=\" << pt << \":\" << errno << \"\\n\";\n"
            "    std::cerr << \"ERR_OK\\n\";\n"
            "    return 0;\n"
            "}\n",
            1);
        QVERIFY(!bin.empty());

        forge::execution::WorkerExecutionService service(FORGE_EXECD_PATH);
        ExecWaiter waiter;

        forge::execution::ExecutionRequest req;
        req.jobId = 10;
        req.workspaceRoot = root;
        req.executablePath = bin;
        req.arguments = {"HELLO_ARG"};
        req.stdinData = "STDIN_LINE\n";

        std::string err;
        QVERIFY2(service.startExecution(
                     req,
                     forge::execution::ExecutionCallbacks{
                         .onStateChanged = {},
                         .onStdout =
                             [&](forge::execution::JobId, std::string_view chunk) {
                                 std::scoped_lock lock(waiter.mutex);
                                 waiter.streamedStdout.append(chunk);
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
                     err),
                 err.c_str());

        QVERIFY(waiter.wait(std::chrono::milliseconds(10'000)));
        QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Completed);
        QCOMPARE(waiter.result->metadata.exitStatus.exitCode, 0);
        QVERIFY(waiter.result->stdoutText.find("ARG=HELLO_ARG") != std::string::npos);
        QVERIFY(waiter.result->stdoutText.find("IN=STDIN_LINE") != std::string::npos);
        QVERIFY(waiter.result->stdoutText.find("HOME=NULL") != std::string::npos);
        const std::string expectedPtrace = "PTRACE=-1:" + std::to_string(EPERM);
        QVERIFY(waiter.result->stdoutText.find(expectedPtrace) != std::string::npos);
        QCOMPARE(waiter.result->stderrText, std::string("ERR_OK\n"));
    }

    void handlesTimeoutAndCancellationViaWorker() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "worker_sleep.cpp",
            "#include <unistd.h>\n"
            "int main() { ::sleep(10); return 0; }\n",
            2);
        QVERIFY(!bin.empty());

        forge::execution::WorkerExecutionService service(FORGE_EXECD_PATH);

        // 1. Timeout.
        {
            ExecWaiter waiter;
            forge::execution::ExecutionRequest req;
            req.jobId = 20;
            req.workspaceRoot = root;
            req.executablePath = bin;
            req.limits.timeout = std::chrono::milliseconds(250);

            std::string err;
            QVERIFY(service.startExecution(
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
            QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::TimedOut);
            QVERIFY(waiter.result->metadata.exitStatus.timedOut);
        }

        // 2. Cancellation over AF_UNIX.
        {
            ExecWaiter waiter;
            forge::execution::ExecutionRequest req;
            req.jobId = 21;
            req.workspaceRoot = root;
            req.executablePath = bin;
            req.limits.timeout = std::chrono::milliseconds(10'000);

            std::string err;
            QVERIFY(service.startExecution(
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
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            QVERIFY(service.cancelExecution(21));
            QVERIFY(waiter.wait(std::chrono::milliseconds(5000)));
            QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Cancelled);
            QVERIFY(waiter.result->metadata.exitStatus.cancelled);
        }
    }

    void failsClosedWhenWorkerMissingOrCgroupsUnavailable() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "worker_fc.cpp", "int main() { return 0; }\n", 3);
        QVERIFY(!bin.empty());

        // 1. Missing forge-execd binary must fail closed.
        {
            forge::execution::WorkerExecutionService missingService("/nonexistent/forge-execd");
            forge::execution::ExecutionRequest req;
            req.jobId = 30;
            req.workspaceRoot = root;
            req.executablePath = bin;

            std::string err;
            QVERIFY(!missingService.startExecution(req, {}, err));
            QVERIFY(err.find("refusing unrestricted execution") != std::string::npos);
        }

        // 2. Required cgroups unavailable must fail closed inside forge-execd.
        {
            ::setenv("FORGE_CGROUP_ROOT", "/nonexistent/forge_cgroup_root", 1);
            forge::execution::WorkerExecutionService service(FORGE_EXECD_PATH);
            ExecWaiter waiter;

            forge::execution::ExecutionRequest req;
            req.jobId = 31;
            req.workspaceRoot = root;
            req.executablePath = bin;
            req.requireCgroups = true;

            std::string err;
            QVERIFY(service.startExecution(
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
            ::unsetenv("FORGE_CGROUP_ROOT");

            QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Failed);
            QVERIFY(waiter.result->stderrText.find("Isolation/launch failed closed") !=
                    std::string::npos);
        }
    }
};

QTEST_MAIN(ForgeExecdWorkerTest)
#include "execd_worker_test.moc"
