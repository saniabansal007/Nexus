#include "execution/GccClangBuildService.hpp"
#include "process/ProcessRunner.hpp"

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
    std::vector<forge::execution::JobState> states;

    bool wait(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex);
        return cv.wait_for(lock, timeout, [&]() { return result.has_value(); });
    }
};

} // namespace

class ForgeBuildServiceTest final : public QObject {
    Q_OBJECT

private slots:
    void successfulCompilationAndExecutableRuns() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());
        const auto srcFile = root / "hello.cpp";
        {
            std::ofstream out(srcFile);
            out << "#include <iostream>\n"
                   "int main() {\n"
                   "    std::cout << \"BUILD_OK\\n\";\n"
                   "    return 0;\n"
                   "}\n";
        }

        forge::execution::GccClangBuildService service;
        BuildWaiter waiter;

        forge::execution::BuildRequest req;
        req.jobId = 1;
        req.toolchain = forge::execution::CompilerToolchain::Gcc;
        req.workspaceRoot = root;
        req.sourceFiles = {"hello.cpp"};
        req.outputBinary = "out/hello";
        req.cppStandard = "c++20";
        req.debugSymbols = true;
        req.extraFlags = {"-Wall", "-Wextra"};

        std::string startErr;
        const bool started = service.startBuild(
            req,
            forge::execution::BuildCallbacks{
                .onStateChanged =
                    [&](forge::execution::JobId, forge::execution::JobState st) {
                        std::scoped_lock lock(waiter.mutex);
                        waiter.states.push_back(st);
                    },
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
            startErr);
        QVERIFY2(started, startErr.c_str());
        QVERIFY(waiter.wait(std::chrono::milliseconds(15'000)));

        const auto& res = *waiter.result;
        QCOMPARE(res.metadata.finalState, forge::execution::JobState::Completed);
        QCOMPARE(res.metadata.exitStatus.exitCode, 0);
        QVERIFY(std::filesystem::exists(res.outputBinary));

        const auto runRes = forge::process::ProcessRunner::run(
            {.executable = res.outputBinary.string(),
             .argv = {res.outputBinary.string()},
             .workingDirectory = root,
             .stdinData = {}});
        QVERIFY(runRes.launched);
        QCOMPARE(runRes.exitCode, 0);
        QCOMPARE(runRes.stdoutText, std::string("BUILD_OK\n"));
    }

    void syntaxErrorProducesDiagnosticsAndFails() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());
        const auto srcFile = root / "broken.cpp";
        {
            std::ofstream out(srcFile);
            out << "int main() {\n"
                   "    int x = ;\n"
                   "    return 0;\n"
                   "}\n";
        }

        forge::execution::GccClangBuildService service;
        BuildWaiter waiter;

        forge::execution::BuildRequest req;
        req.jobId = 2;
        req.toolchain = forge::execution::CompilerToolchain::Gcc;
        req.workspaceRoot = root;
        req.sourceFiles = {"broken.cpp"};
        req.outputBinary = "out/broken";

        std::string startErr;
        QVERIFY(service.startBuild(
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
            startErr));
        QVERIFY(waiter.wait(std::chrono::milliseconds(15'000)));

        const auto& res = *waiter.result;
        QCOMPARE(res.metadata.finalState, forge::execution::JobState::Failed);
        QVERIFY(res.metadata.exitStatus.exitCode != 0);
        QVERIFY(!res.stderrText.empty());
        QVERIFY(!res.diagnostics.empty());
        QCOMPARE(res.diagnostics.front().severity, forge::execution::DiagnosticSeverity::Error);
        QCOMPARE(res.diagnostics.front().line, static_cast<std::uint32_t>(2));
        QVERIFY(res.outputBinary.empty());

        qInfo().noquote() << "Sample compiler error:\n" << QString::fromStdString(res.stderrText);
    }

    void missingSourceFileFailsGracefully() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        forge::execution::GccClangBuildService service;
        BuildWaiter waiter;

        forge::execution::BuildRequest req;
        req.jobId = 3;
        req.workspaceRoot = root;
        req.sourceFiles = {"does_not_exist.cpp"};
        req.outputBinary = "out/missing";

        std::string startErr;
        QVERIFY(service.startBuild(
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
            startErr));
        QVERIFY(waiter.wait(std::chrono::milliseconds(5'000)));

        QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Failed);
        QVERIFY(waiter.result->stderrText.find("Missing or invalid source file") !=
                std::string::npos);
    }

    void compilerNotFoundFailsGracefully() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());
        {
            std::ofstream out(root / "ok.cpp");
            out << "int main() { return 0; }\n";
        }

        forge::execution::GccClangBuildService service;
        BuildWaiter waiter;

        forge::execution::BuildRequest req;
        req.jobId = 4;
        req.workspaceRoot = root;
        req.sourceFiles = {"ok.cpp"};
        req.outputBinary = "out/ok";
        req.compilerOverride = "nonexistent_compiler_xyz";

        std::string startErr;
        QVERIFY(service.startBuild(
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
            startErr));
        QVERIFY(waiter.wait(std::chrono::milliseconds(5'000)));

        QCOMPARE(waiter.result->metadata.finalState, forge::execution::JobState::Failed);
        QVERIFY(waiter.result->stderrText.find("Compiler not found") != std::string::npos);
    }
};

QTEST_MAIN(ForgeBuildServiceTest)
#include "build_service_test.moc"
