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

    bool wait(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex);
        return cv.wait_for(lock, timeout, [&]() { return result.has_value(); });
    }
};

forge::execution::BuildResult buildHelper(const std::filesystem::path& root,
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
    if (!waiter.wait(std::chrono::milliseconds(20'000))) {
        return {};
    }
    return *waiter.result;
}

} // namespace

class ForgeSandboxTest final : public QObject {
    Q_OBJECT

private slots:
    void blocksHostFilesystemAndEnvSecrets() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const std::filesystem::path hostSecret = "/tmp/forge_host_secret_probe.txt";
        {
            std::ofstream out(hostSecret);
            out << "TOP_SECRET_VALUE";
        }

        const auto buildRes = buildHelper(
            root, "fs_probe.cpp",
            "#include <cerrno>\n"
            "#include <cstdlib>\n"
            "#include <fstream>\n"
            "#include <iostream>\n"
            "int main() {\n"
            "    std::cout << \"HOME=\" << (std::getenv(\"HOME\") ? std::getenv(\"HOME\") : \"NULL\") << \"\\n\";\n"
            "    std::cout << \"DISPLAY=\" << (std::getenv(\"DISPLAY\") ? std::getenv(\"DISPLAY\") : \"NULL\") << \"\\n\";\n"
            "    std::ifstream secret(\"/tmp/forge_host_secret_probe.txt\");\n"
            "    std::cout << \"SECRET_OPEN=\" << (secret.is_open() ? 1 : 0) << \"\\n\";\n"
            "    std::ofstream writeWs(\"/workspace/tamper.txt\");\n"
            "    std::cout << \"WS_WRITE=\" << (writeWs.is_open() ? 1 : 0) << \"\\n\";\n"
            "    return 0;\n"
            "}\n",
            1);
        QCOMPARE(buildRes.metadata.finalState, forge::execution::JobState::Completed);

        forge::execution::LocalExecutionService runner;
        ExecWaiter waiter;
        forge::execution::ExecutionRequest req;
        req.jobId = 10;
        req.workspaceRoot = root;
        req.executablePath = buildRes.outputBinary;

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
        QVERIFY(waiter.wait(std::chrono::milliseconds(10'000)));
        std::filesystem::remove(hostSecret);

        QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Completed);
        QVERIFY(waiter.result->stdoutText.find("HOME=NULL") != std::string::npos);
        QVERIFY(waiter.result->stdoutText.find("DISPLAY=NULL") != std::string::npos);
        QVERIFY(waiter.result->stdoutText.find("SECRET_OPEN=0") != std::string::npos);
        QVERIFY(waiter.result->stdoutText.find("WS_WRITE=0") != std::string::npos);
        QVERIFY(!std::filesystem::exists(root / "tamper.txt"));
    }

    void blocksNetworkAccess() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto buildRes = buildHelper(
            root, "net_probe.cpp",
            "#include <arpa/inet.h>\n"
            "#include <cerrno>\n"
            "#include <iostream>\n"
            "#include <sys/socket.h>\n"
            "#include <unistd.h>\n"
            "int main() {\n"
            "    int fd = ::socket(AF_INET, SOCK_STREAM, 0);\n"
            "    sockaddr_in addr{};\n"
            "    addr.sin_family = AF_INET;\n"
            "    addr.sin_port = htons(53);\n"
            "    ::inet_pton(AF_INET, \"8.8.8.8\", &addr.sin_addr);\n"
            "    int rc = ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));\n"
            "    std::cout << \"CONNECT_RC=\" << rc << \" ERRNO=\" << errno << \"\\n\";\n"
            "    ::close(fd);\n"
            "    return 0;\n"
            "}\n",
            2);
        QCOMPARE(buildRes.metadata.finalState, forge::execution::JobState::Completed);

        forge::execution::LocalExecutionService runner;
        ExecWaiter waiter;
        forge::execution::ExecutionRequest req;
        req.jobId = 20;
        req.workspaceRoot = root;
        req.executablePath = buildRes.outputBinary;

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
        QVERIFY(waiter.wait(std::chrono::milliseconds(10'000)));
        QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Completed);
        QVERIFY(waiter.result->stdoutText.find("CONNECT_RC=-1") != std::string::npos);
    }

    void seccompBlocksPtraceAndUserns() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto buildRes = buildHelper(
            root, "seccomp_probe.cpp",
            "#include <cerrno>\n"
            "#include <iostream>\n"
            "#include <sched.h>\n"
            "#include <sys/ptrace.h>\n"
            "int main() {\n"
            "    errno = 0;\n"
            "    long p = ::ptrace(PTRACE_TRACEME, 0, nullptr, nullptr);\n"
            "    int pErr = errno;\n"
            "    errno = 0;\n"
            "    int u = ::unshare(CLONE_NEWUSER);\n"
            "    int uErr = errno;\n"
            "    std::cout << \"PTRACE=\" << p << \":\" << pErr << \" UNSHARE=\" << u << \":\" << uErr << \"\\n\";\n"
            "    return 0;\n"
            "}\n",
            3);
        QCOMPARE(buildRes.metadata.finalState, forge::execution::JobState::Completed);

        forge::execution::LocalExecutionService runner;
        ExecWaiter waiter;
        forge::execution::ExecutionRequest req;
        req.jobId = 30;
        req.workspaceRoot = root;
        req.executablePath = buildRes.outputBinary;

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
        QVERIFY(waiter.wait(std::chrono::milliseconds(10'000)));
        QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Completed);
        const std::string expected =
            "PTRACE=-1:" + std::to_string(EPERM) + " UNSHARE=-1:" + std::to_string(EPERM);
        QVERIFY2(waiter.result->stdoutText.find(expected) != std::string::npos,
                 waiter.result->stdoutText.c_str());
    }

    void terminatesOutputFlooding() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const auto buildRes = buildHelper(
            root, "flood.cpp",
            "#include <cstdio>\n"
            "int main() {\n"
            "    for (;;) { std::puts(\"FLOOD_LINE_0123456789ABCDEF\"); }\n"
            "    return 0;\n"
            "}\n",
            4);
        QCOMPARE(buildRes.metadata.finalState, forge::execution::JobState::Completed);

        forge::execution::LocalExecutionService runner;
        ExecWaiter waiter;
        forge::execution::ExecutionRequest req;
        req.jobId = 40;
        req.workspaceRoot = root;
        req.executablePath = buildRes.outputBinary;
        req.maxCapturedBytes = 4096;
        req.limits.maxTotalOutputBytes = 64 * 1024;
        req.limits.timeout = std::chrono::milliseconds(5000);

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
        QVERIFY(waiter.wait(std::chrono::milliseconds(10'000)));
        QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Failed);
        QVERIFY(waiter.result->outputFlooded);
        QVERIFY(waiter.result->stdoutText.size() <= 4096);
    }

    void compilerSandboxBlocksHostInclude() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        const std::filesystem::path hostHeader = "/tmp/forge_compiler_secret.h";
        {
            std::ofstream out(hostHeader);
            out << "#define SECRET_KEY 12345\n";
        }

        const auto buildRes = buildHelper(
            root, "include_escape.cpp",
            "#include \"/tmp/forge_compiler_secret.h\"\n"
            "int main() { return SECRET_KEY; }\n",
            5);
        std::filesystem::remove(hostHeader);

        QCOMPARE(buildRes.metadata.finalState, forge::execution::JobState::Failed);
        QVERIFY(buildRes.outputBinary.empty());
    }
};

QTEST_MAIN(ForgeSandboxTest)
#include "sandbox_test.moc"
