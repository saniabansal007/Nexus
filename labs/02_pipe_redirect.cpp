/**
 * Lab 02: Redirecting child stdout and stderr through pipes.
 *
 * OS concepts:
 * - pipe2(fds, O_CLOEXEC) creates a kernel pipe: fds[0] is read, fds[1] is write.
 * - dup2(fd, targetFd) points STDOUT_FILENO / STDERR_FILENO to the pipe write ends.
 * - Both parent and child MUST close unused pipe ends; otherwise read() will
 *   never observe EOF (0) because a writer descriptor remains open.
 * - poll() lets the parent drain both stdout and stderr pipes concurrently
 *   without deadlocking if one pipe fills its kernel buffer.
 */

#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <poll.h>
#include <string>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

bool readAvailable(int fd, std::string& out, bool& eofReached) {
    std::array<char, 256> buffer{};
    const ssize_t n = ::read(fd, buffer.data(), buffer.size());
    if (n > 0) {
        out.append(buffer.data(), static_cast<std::size_t>(n));
        return true;
    }
    if (n == 0) {
        eofReached = true;
        return true;
    }
    if (errno == EINTR || errno == EAGAIN) {
        return true;
    }
    return false;
}

} // namespace

int main() {
    int stdoutPipe[2] = {-1, -1};
    int stderrPipe[2] = {-1, -1};

    if (::pipe2(stdoutPipe, O_CLOEXEC) != 0 || ::pipe2(stderrPipe, O_CLOEXEC) != 0) {
        std::cerr << "pipe2 failed: " << std::strerror(errno) << '\n';
        return EXIT_FAILURE;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        std::cerr << "fork failed: " << std::strerror(errno) << '\n';
        return EXIT_FAILURE;
    }

    if (pid == 0) {
        // Child: close read ends, wire write ends to stdout & stderr.
        ::close(stdoutPipe[0]);
        ::close(stderrPipe[0]);

        if (::dup2(stdoutPipe[1], STDOUT_FILENO) < 0 || ::dup2(stderrPipe[1], STDERR_FILENO) < 0) {
            ::_exit(126);
        }

        // Original write fds are no longer needed after dup2.
        ::close(stdoutPipe[1]);
        ::close(stderrPipe[1]);

        char sh[] = "/bin/sh";
        char flag[] = "-c";
        char script[] = "echo 'captured-stdout'; echo 'captured-stderr' >&2";
        char* const argv[] = {sh, flag, script, nullptr};
        ::execvp(sh, argv);
        ::_exit(127);
    }

    // Parent: close write ends so EOF is delivered when the child exits.
    ::close(stdoutPipe[1]);
    ::close(stderrPipe[1]);

    std::string capturedOut;
    std::string capturedErr;
    bool outEof = false;
    bool errEof = false;

    while (!outEof || !errEof) {
        std::array<pollfd, 2> fds{{
            {.fd = outEof ? -1 : stdoutPipe[0], .events = POLLIN, .revents = 0},
            {.fd = errEof ? -1 : stderrPipe[0], .events = POLLIN, .revents = 0},
        }};

        const int ready = ::poll(fds.data(), fds.size(), -1);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        if (!outEof && (fds[0].revents & (POLLIN | POLLHUP)) != 0) {
            readAvailable(stdoutPipe[0], capturedOut, outEof);
        }
        if (!errEof && (fds[1].revents & (POLLIN | POLLHUP)) != 0) {
            readAvailable(stderrPipe[0], capturedErr, errEof);
        }
    }

    ::close(stdoutPipe[0]);
    ::close(stderrPipe[0]);

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}

    if (capturedOut.find("captured-stdout") == std::string::npos ||
        capturedErr.find("captured-stderr") == std::string::npos) {
        std::cerr << "pipe capture mismatch\n";
        return EXIT_FAILURE;
    }

    std::cout << "[lab02] stdout=" << capturedOut;
    std::cout << "[lab02] stderr=" << capturedErr;
    return EXIT_SUCCESS;
}
