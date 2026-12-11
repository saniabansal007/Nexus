#include "terminal/PtySession.hpp"

#include <QtTest/QtTest>
#include <cerrno>
#include <chrono>
#include <condition_variable>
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

} // namespace

class ForgeTerminalTest final : public QObject {
    Q_OBJECT

private slots:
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

        // Send Ctrl+C (0x03); PTY line discipline delivers SIGINT to foreground sleep.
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
};

QTEST_MAIN(ForgeTerminalTest)
#include "terminal_test.moc"
