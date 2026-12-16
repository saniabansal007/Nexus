#include "execution/GccClangBuildService.hpp"
#include "execution/WorkerExecutionService.hpp"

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

forge::execution::ExecutionResult runViaWorker(
    forge::execution::WorkerExecutionService& service,
    const forge::execution::ExecutionRequest& req,
    std::chrono::milliseconds waitMs = std::chrono::milliseconds(10'000)) {
    ExecWaiter waiter;
    std::string err;
    if (!service.startExecution(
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
            err)) {
        forge::execution::ExecutionResult failed;
        failed.metadata.finalState = forge::execution::JobState::Failed;
        failed.stderrText = err;
        return failed;
    }
    if (!waiter.wait(waitMs)) {
        forge::execution::ExecutionResult timedOut;
        timedOut.metadata.finalState = forge::execution::JobState::Failed;
        timedOut.stderrText = "Test waiter timed out";
        return timedOut;
    }
    return *waiter.result;
}

} // namespace

class ForgeWorkerSecuritySuiteTest final : public QObject {
    Q_OBJECT

private slots:
    void infiniteLoopTerminatesOnTimeout() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "infinite.cpp",
            "int main() { volatile unsigned long x = 0; while (true) { ++x; } return 0; }\n",
            1);
        QVERIFY(!bin.empty());

        forge::execution::WorkerExecutionService service(FORGE_EXECD_PATH);
        forge::execution::ExecutionRequest req;
        req.jobId = 101;
        req.workspaceRoot = root;
        req.executablePath = bin;
        req.limits.timeout = std::chrono::milliseconds(300);

        const auto res = runViaWorker(service, req);
        QCOMPARE(res.metadata.finalState, forge::execution::JobState::TimedOut);
        QVERIFY(res.metadata.exitStatus.timedOut);
    }

    void memoryLimitStopsExcessiveAllocation() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "mem_limit.cpp",
            "#include <cstdlib>\n"
            "#include <cstring>\n"
            "#include <iostream>\n"
            "int main() {\n"
            "    constexpr std::size_t kChunk = 4ULL * 1024ULL * 1024ULL;\n"
            "    std::size_t totalMb = 0;\n"
            "    for (int i = 0; i < 64; ++i) {\n"
            "        void* p = std::malloc(kChunk);\n"
            "        if (!p) {\n"
            "            std::cout << \"ALLOC_STOPPED_MB=\" << totalMb << \"\\n\";\n"
            "            return 0;\n"
            "        }\n"
            "        std::memset(p, 1, kChunk);\n"
            "        totalMb += 4;\n"
            "    }\n"
            "    std::cout << \"ALLOC_COMPLETED_MB=\" << totalMb << \"\\n\";\n"
            "    return 0;\n"
            "}\n",
            2);
        QVERIFY(!bin.empty());

        forge::execution::WorkerExecutionService service(FORGE_EXECD_PATH);
        forge::execution::ExecutionRequest req;
        req.jobId = 102;
        req.workspaceRoot = root;
        req.executablePath = bin;
        req.limits.maxMemoryBytes = 128ULL * 1024ULL * 1024ULL; // 128 MiB RLIMIT_AS

        const auto res = runViaWorker(service, req);
        QCOMPARE(res.metadata.finalState, forge::execution::JobState::Completed);
        QVERIFY2(res.stdoutText.find("ALLOC_STOPPED_MB=") != std::string::npos,
                 res.stdoutText.c_str());
    }

    void boundedForksContainedInPidNamespace() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "many_children.cpp",
            "#include <iostream>\n"
            "#include <sys/wait.h>\n"
            "#include <unistd.h>\n"
            "int main() {\n"
            "    int spawned = 0;\n"
            "    for (int i = 0; i < 16; ++i) {\n"
            "        pid_t p = ::fork();\n"
            "        if (p == 0) { ::_exit(0); }\n"
            "        if (p > 0) {\n"
            "            ++spawned;\n"
            "            int st = 0;\n"
            "            ::waitpid(p, &st, 0);\n"
            "        }\n"
            "    }\n"
            "    std::cout << \"PID=\" << ::getpid() << \" SPAWNED=\" << spawned << \"\\n\";\n"
            "    return 0;\n"
            "}\n",
            3);
        QVERIFY(!bin.empty());

        forge::execution::WorkerExecutionService service(FORGE_EXECD_PATH);
        forge::execution::ExecutionRequest req;
        req.jobId = 103;
        req.workspaceRoot = root;
        req.executablePath = bin;

        const auto res = runViaWorker(service, req);
        QCOMPARE(res.metadata.finalState, forge::execution::JobState::Completed);
        // Inside --unshare-pid, root process is PID 1 (or 2 under bwrap reaper), never host PID.
        QVERIFY(res.stdoutText.find("SPAWNED=16") != std::string::npos);
        QVERIFY(res.stdoutText.find("PID=1 ") != std::string::npos ||
                res.stdoutText.find("PID=2 ") != std::string::npos);
    }

    void outputFloodingIsTerminatedAndBounded() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "flood_both.cpp",
            "#include <cstdio>\n"
            "int main() {\n"
            "    for (;;) {\n"
            "        std::puts(\"STDOUT_FLOOD_0123456789ABCDEF\");\n"
            "        std::fputs(\"STDERR_FLOOD_0123456789ABCDEF\\n\", stderr);\n"
            "    }\n"
            "    return 0;\n"
            "}\n",
            4);
        QVERIFY(!bin.empty());

        forge::execution::WorkerExecutionService service(FORGE_EXECD_PATH);
        forge::execution::ExecutionRequest req;
        req.jobId = 104;
        req.workspaceRoot = root;
        req.executablePath = bin;
        req.maxCapturedBytes = 4096;
        req.limits.maxTotalOutputBytes = 64 * 1024;
        req.limits.timeout = std::chrono::milliseconds(5000);

        const auto res = runViaWorker(service, req);
        QCOMPARE(res.metadata.finalState, forge::execution::JobState::Failed);
        QVERIFY(res.outputFlooded);
        QVERIFY(res.stdoutText.size() <= 4096);
        QVERIFY(res.stderrText.size() <= 4096 + 128);
    }

    void capturesNonZeroExitStatus() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(root, "exit37.cpp", "int main() { return 37; }\n", 5);
        QVERIFY(!bin.empty());

        forge::execution::WorkerExecutionService service(FORGE_EXECD_PATH);
        forge::execution::ExecutionRequest req;
        req.jobId = 105;
        req.workspaceRoot = root;
        req.executablePath = bin;

        const auto res = runViaWorker(service, req);
        QCOMPARE(res.metadata.finalState, forge::execution::JobState::Failed);
        QVERIFY(res.metadata.exitStatus.exitedNormally);
        QCOMPARE(res.metadata.exitStatus.exitCode, 37);
    }

    void blocksReadingFilesOutsideWorkspace() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const std::filesystem::path marker = "/tmp/forge_outside_ws_marker.txt";
        {
            std::ofstream out(marker);
            out << "OUTSIDE_SECRET";
        }

        const auto bin = compileHelper(
            root, "read_outside.cpp",
            "#include <fstream>\n"
            "#include <iostream>\n"
            "int main() {\n"
            "    std::ifstream f1(\"/tmp/forge_outside_ws_marker.txt\");\n"
            "    std::ifstream f2(\"/etc/shadow\");\n"
            "    std::cout << \"TMP=\" << (f1.is_open() ? 1 : 0)\n"
            "              << \" SHADOW=\" << (f2.is_open() ? 1 : 0) << \"\\n\";\n"
            "    return 0;\n"
            "}\n",
            6);
        QVERIFY(!bin.empty());

        forge::execution::WorkerExecutionService service(FORGE_EXECD_PATH);
        forge::execution::ExecutionRequest req;
        req.jobId = 106;
        req.workspaceRoot = root;
        req.executablePath = bin;

        const auto res = runViaWorker(service, req);
        std::filesystem::remove(marker);

        QCOMPARE(res.metadata.finalState, forge::execution::JobState::Completed);
        QVERIFY(res.stdoutText.find("TMP=0 SHADOW=0") != std::string::npos);
    }

    void blocksNetworkConnections() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "net_attempt.cpp",
            "#include <arpa/inet.h>\n"
            "#include <cerrno>\n"
            "#include <iostream>\n"
            "#include <sys/socket.h>\n"
            "#include <unistd.h>\n"
            "int main() {\n"
            "    int fd = ::socket(AF_INET, SOCK_STREAM, 0);\n"
            "    sockaddr_in addr{};\n"
            "    addr.sin_family = AF_INET;\n"
            "    addr.sin_port = htons(80);\n"
            "    ::inet_pton(AF_INET, \"127.0.0.1\", &addr.sin_addr);\n"
            "    int rc1 = ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));\n"
            "    ::close(fd);\n"
            "    std::cout << \"LOCAL_RC=\" << rc1 << \" ERR=\" << errno << \"\\n\";\n"
            "    return 0;\n"
            "}\n",
            7);
        QVERIFY(!bin.empty());

        forge::execution::WorkerExecutionService service(FORGE_EXECD_PATH);
        forge::execution::ExecutionRequest req;
        req.jobId = 107;
        req.workspaceRoot = root;
        req.executablePath = bin;

        const auto res = runViaWorker(service, req);
        QCOMPARE(res.metadata.finalState, forge::execution::JobState::Completed);
        QVERIFY(res.stdoutText.find("LOCAL_RC=-1") != std::string::npos);
    }

    void blocksRestrictedSyscallsViaSeccomp() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto bin = compileHelper(
            root, "syscall_attempt.cpp",
            "#include <cerrno>\n"
            "#include <iostream>\n"
            "#include <sched.h>\n"
            "#include <sys/mount.h>\n"
            "#include <sys/ptrace.h>\n"
            "int main() {\n"
            "    errno = 0;\n"
            "    long r1 = ::ptrace(PTRACE_TRACEME, 0, nullptr, nullptr);\n"
            "    int e1 = errno;\n"
            "    errno = 0;\n"
            "    int r2 = ::unshare(CLONE_NEWUSER);\n"
            "    int e2 = errno;\n"
            "    errno = 0;\n"
            "    int r3 = ::mount(\"none\", \"/tmp\", \"tmpfs\", 0, nullptr);\n"
            "    int e3 = errno;\n"
            "    std::cout << r1 << \":\" << e1 << \" \"\n"
            "              << r2 << \":\" << e2 << \" \"\n"
            "              << r3 << \":\" << e3 << \"\\n\";\n"
            "    return 0;\n"
            "}\n",
            8);
        QVERIFY(!bin.empty());

        forge::execution::WorkerExecutionService service(FORGE_EXECD_PATH);
        forge::execution::ExecutionRequest req;
        req.jobId = 108;
        req.workspaceRoot = root;
        req.executablePath = bin;

        const auto res = runViaWorker(service, req);
        QCOMPARE(res.metadata.finalState, forge::execution::JobState::Completed);
        const std::string expected = "-1:" + std::to_string(EPERM) + " -1:" +
                                     std::to_string(EPERM) + " -1:" + std::to_string(EPERM);
        QVERIFY2(res.stdoutText.find(expected) != std::string::npos, res.stdoutText.c_str());
    }
};

QTEST_MAIN(ForgeWorkerSecuritySuiteTest)
#include "worker_security_suite_test.moc"
