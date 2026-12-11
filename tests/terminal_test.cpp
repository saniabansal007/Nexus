#include "terminal/PtySession.hpp"

#include <QtTest/QtTest>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <filesystem>
#include <mutex>
#include <string>
#include <sys/wait.h>
#include <thread>

namespace {

struct SessionCapture {
    std::mutex mutex;
    std::condition_variable cv;
    std::string output;
    bool exited{false};
    int exitCode{-1};
    int termSignal{-1};

    bool waitForOutput(std::string_view needle, std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex);
        return cv.wait_for(lock, timeout, [&]() {
            return output.find(needle) != std::string::npos;
        });
    }

    bool waitForExit(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex);
        return cv.wait_for(lock, timeout, [&]() { return exited; });
    }
};

std::size_t countOpenFileDescriptors() {
    std::size_t count = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd", ec)) {
        (void)entry;
        ++count;
    }
    return count;
}

} // namespace

class ForgeTerminalTest final : public QObject {
    Q_OBJECT

private slots:
    void discoversAvailableShells() {
        const auto shells = forge::terminal::TerminalConfig::availableShells();
        QVERIFY(!shells.empty());
        QVERIFY(forge::terminal::TerminalConfig::isExecutableShell(shells.front()));
        QVERIFY(!forge::terminal::TerminalConfig::isExecutableShell("/nonexistent/shell"));
    }

    void interactiveCommandAndWorkingDirectory() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.shellPath = "/bin/bash";
        cfg.workingDirectory = "/tmp";
        cfg.columns = 80;
        cfg.rows = 24;

        std::string err;
        const bool started = session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](int code, int sig) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitCode = code;
                    cap.termSignal = sig;
                }
                cap.cv.notify_all();
            },
            err);
        QVERIFY2(started, err.c_str());
        QVERIFY(session.isRunning());

        QVERIFY(session.writeInput("echo FORGE_PTY_HELLO\n"));
        QVERIFY(cap.waitForOutput("FORGE_PTY_HELLO", std::chrono::milliseconds(3000)));

        QVERIFY(session.writeInput("pwd\n"));
        QVERIFY(cap.waitForOutput("/tmp", std::chrono::milliseconds(3000)));

        session.stop();
        QVERIFY(!session.isRunning());
    }

    void interactivePromptAndAnsiSequences() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.shellPath = "/bin/bash";

        std::string err;
        QVERIFY(session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](int code, int sig) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitCode = code;
                    cap.termSignal = sig;
                }
                cap.cv.notify_all();
            },
            err));

        // Interactive read loop responding to stdin over PTY and emitting ANSI SGR color.
        QVERIFY(session.writeInput(
            "bash -c 'printf \"NAME?> \"; IFS= read -r n; printf \"\\033[32mHI:%s\\033[0m\\n\" \"$n\"'\n"));
        QVERIFY(cap.waitForOutput("NAME?> ", std::chrono::milliseconds(3000)));

        QVERIFY(session.writeInput("FORGE_USER\n"));
        QVERIFY(cap.waitForOutput("HI:FORGE_USER", std::chrono::milliseconds(3000)));
        QVERIFY(cap.waitForOutput("\x1b[32m", std::chrono::milliseconds(1000)));

        session.stop();
    }

    void terminalResizeUpdatesKernelWinsize() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.shellPath = "/bin/bash";
        cfg.columns = 80;
        cfg.rows = 24;

        std::string err;
        QVERIFY(session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](int code, int sig) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitCode = code;
                    cap.termSignal = sig;
                }
                cap.cv.notify_all();
            },
            err));

        QVERIFY(session.resize(120, 40));
        QVERIFY(session.writeInput("stty size\n"));
        QVERIFY(cap.waitForOutput("40 120", std::chrono::milliseconds(3000)));

        session.stop();
    }

    void ctrlCInterruptsForegroundCommand() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.shellPath = "/bin/bash";

        std::string err;
        QVERIFY(session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](int code, int sig) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitCode = code;
                    cap.termSignal = sig;
                }
                cap.cv.notify_all();
            },
            err));

        QVERIFY(session.writeInput("sleep 30\n"));
        std::this_thread::sleep_for(std::chrono::milliseconds(150));

        QVERIFY(session.writeInput("\x03"));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        QVERIFY(session.writeInput("echo AFTER_SIGINT\n"));
        QVERIFY(cap.waitForOutput("AFTER_SIGINT", std::chrono::milliseconds(3000)));

        session.stop();
    }

    void shellExitAndReapsWithoutZombie() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.shellPath = "/bin/bash";

        std::string err;
        QVERIFY(session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](int code, int sig) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitCode = code;
                    cap.termSignal = sig;
                }
                cap.cv.notify_all();
            },
            err));

        const pid_t pid = session.childPid();
        QVERIFY(pid > 0);

        QVERIFY(session.writeInput("exit 7\n"));
        QVERIFY(cap.waitForExit(std::chrono::milliseconds(3000)));
        QCOMPARE(cap.exitCode, 7);
        QCOMPARE(cap.termSignal, 0);

        int status = 0;
        const pid_t leftover = ::waitpid(pid, &status, WNOHANG);
        QCOMPARE(leftover, -1);
        QCOMPARE(errno, ECHILD);
    }

    void unexpectedSigkillTerminationAndCleanup() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.shellPath = "/bin/sh";

        std::string err;
        QVERIFY(session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](int code, int sig) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitCode = code;
                    cap.termSignal = sig;
                }
                cap.cv.notify_all();
            },
            err));

        const pid_t pid = session.childPid();
        QVERIFY(pid > 0);
        QCOMPARE(::kill(pid, SIGKILL), 0);

        QVERIFY(cap.waitForExit(std::chrono::milliseconds(3000)));
        QCOMPARE(cap.termSignal, SIGKILL);
        QVERIFY(!session.isRunning());

        int status = 0;
        const pid_t leftover = ::waitpid(pid, &status, WNOHANG);
        QCOMPARE(leftover, -1);
        QCOMPARE(errno, ECHILD);
    }

    void repeatedStartStopLeaksZeroFileDescriptors() {
        const std::size_t baselineFds = countOpenFileDescriptors();
        QVERIFY(baselineFds > 0);

        for (int i = 0; i < 5; ++i) {
            forge::terminal::PtySession session;
            SessionCapture cap;
            forge::terminal::TerminalConfig cfg;
            cfg.shellPath = "/bin/sh";

            std::string err;
            QVERIFY(session.start(
                cfg,
                [&](std::string_view bytes) {
                    {
                        std::scoped_lock lock(cap.mutex);
                        cap.output.append(bytes);
                    }
                    cap.cv.notify_all();
                },
                [&](int, int) {}, err));
            QVERIFY(session.writeInput("echo FD_CHECK\n"));
            QVERIFY(cap.waitForOutput("FD_CHECK", std::chrono::milliseconds(3000)));
            session.stop();
        }

        QCOMPARE(countOpenFileDescriptors(), baselineFds);
    }
};

QTEST_MAIN(ForgeTerminalTest)
#include "terminal_test.moc"
