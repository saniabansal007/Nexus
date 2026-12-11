/**
 * Lab 04: Sending a signal to a child process.
 *
 * OS concepts:
 * - kill(pid, SIGTERM) sends SIGTERM to a running child process.
 * - This is the mechanism used by execution supervisors to cancel or time out
 *   a long-running or infinite-looping child process.
 */

#include <cerrno>
#include <csignal>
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
        // Child: sleep until signaled.
        for (;;) {
            ::pause();
        }
    }

    // Give child a brief moment to enter pause(), then send SIGTERM.
    ::usleep(20'000);
    if (::kill(pid, SIGTERM) != 0) {
        std::cerr << "kill failed: " << std::strerror(errno) << '\n';
        return EXIT_FAILURE;
    }

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}

    if (!WIFSIGNALED(status) || WTERMSIG(status) != SIGTERM) {
        std::cerr << "child was not terminated by SIGTERM\n";
        return EXIT_FAILURE;
    }

    std::cout << "[lab04] Sent SIGTERM to PID " << pid << "; confirmed WTERMSIG=" << WTERMSIG(status)
              << '\n';
    return EXIT_SUCCESS;
}
