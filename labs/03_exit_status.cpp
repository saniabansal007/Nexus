/**
 * Lab 03: Reading a child's exit status and termination cause.
 *
 * OS concepts:
 * - waitpid() writes an encoded integer into `status`.
 * - WIFEXITED(status) is true on normal exit; WEXITSTATUS(status) gives 0..255.
 * - WIFSIGNALED(status) is true when killed by a signal; WTERMSIG(status) gives
 *   the signal number.
 */

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

int waitAndReport(pid_t pid, int& outStatus) {
    pid_t waited = -1;
    do {
        waited = ::waitpid(pid, &outStatus, 0);
    } while (waited < 0 && errno == EINTR);
    return waited == pid ? 0 : -1;
}

} // namespace

int main() {
    // Case 1: Child exits normally with non-zero code 42.
    const pid_t child1 = ::fork();
    if (child1 < 0) {
        return EXIT_FAILURE;
    }
    if (child1 == 0) {
        ::_exit(42);
    }

    int status1 = 0;
    if (waitAndReport(child1, status1) != 0 || !WIFEXITED(status1) || WEXITSTATUS(status1) != 42) {
        std::cerr << "unexpected status for child1\n";
        return EXIT_FAILURE;
    }
    std::cout << "[lab03] Child1 exited normally with code " << WEXITSTATUS(status1) << '\n';

    // Case 2: Child terminates via SIGUSR1.
    const pid_t child2 = ::fork();
    if (child2 < 0) {
        return EXIT_FAILURE;
    }
    if (child2 == 0) {
        ::raise(SIGUSR1);
        ::_exit(0);
    }

    int status2 = 0;
    if (waitAndReport(child2, status2) != 0 || !WIFSIGNALED(status2) ||
        WTERMSIG(status2) != SIGUSR1) {
        std::cerr << "unexpected status for child2\n";
        return EXIT_FAILURE;
    }
    std::cout << "[lab03] Child2 terminated by signal " << WTERMSIG(status2) << " ("
              << ::strsignal(WTERMSIG(status2)) << ")\n";

    return EXIT_SUCCESS;
}
