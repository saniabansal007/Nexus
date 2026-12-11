/**
 * Lab 01: Creating a child process and waiting for it.
 *
 * OS concepts:
 * - fork() duplicates the calling process; it returns 0 in the child and the
 *   child's PID (> 0) in the parent.
 * - execvp() replaces the child's memory image with a new program.
 * - _exit() (not std::exit) is used if execvp() fails so stdio buffers from
 *   the parent are not flushed twice.
 * - waitpid() blocks the parent until the child terminates and reaps it.
 */

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

int main() {
    const pid_t pid = ::fork();
    if (pid < 0) {
        std::cerr << "fork failed: " << std::strerror(errno) << '\n';
        return EXIT_FAILURE;
    }

    if (pid == 0) {
        // Child process: replace image with /bin/echo.
        char cmd[] = "/bin/echo";
        char arg1[] = "Hello from child process!";
        char* const argv[] = {cmd, arg1, nullptr};

        ::execvp(cmd, argv);

        // Only reached if execvp fails.
        ::_exit(127);
    }

    // Parent process: wait for the specific child PID.
    int status = 0;
    pid_t waited = -1;
    do {
        waited = ::waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);

    if (waited != pid) {
        std::cerr << "waitpid failed: " << std::strerror(errno) << '\n';
        return EXIT_FAILURE;
    }

    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        std::cerr << "child did not exit cleanly\n";
        return EXIT_FAILURE;
    }

    std::cout << "[lab01] Parent reaped child PID " << pid
              << " with exit code " << WEXITSTATUS(status) << '\n';
    return EXIT_SUCCESS;
}
