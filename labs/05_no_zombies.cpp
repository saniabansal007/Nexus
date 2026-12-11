/**
 * Lab 05: Handling child termination without leaving a zombie process.
 *
 * OS concepts:
 * - A terminated child becomes a zombie ('Z') until its parent calls waitpid().
 * - Installing a SIGCHLD handler with sigaction(SA_RESTART | SA_NOCLDSTOP)
 *   notifies the parent whenever a child exits.
 * - Signals coalesce (multiple exits can produce a single SIGCHLD), so the
 *   handler MUST loop waitpid(-1, &status, WNOHANG) until <= 0.
 * - Only async-signal-safe functions (like waitpid) may run inside the handler.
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

volatile sig_atomic_t gReapedCount = 0;

void handleSigchld(int /*signum*/) {
    const int savedErrno = errno;
    int status = 0;
    while (::waitpid(-1, &status, WNOHANG) > 0) {
        gReapedCount = gReapedCount + 1;
    }
    errno = savedErrno;
}

} // namespace

int main() {
    struct sigaction sa{};
    sa.sa_handler = handleSigchld;
    ::sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;

    if (::sigaction(SIGCHLD, &sa, nullptr) != 0) {
        std::cerr << "sigaction failed: " << std::strerror(errno) << '\n';
        return EXIT_FAILURE;
    }

    constexpr int kChildCount = 3;
    for (int i = 0; i < kChildCount; ++i) {
        const pid_t pid = ::fork();
        if (pid < 0) {
            return EXIT_FAILURE;
        }
        if (pid == 0) {
            ::usleep(static_cast<useconds_t>((i + 1) * 10'000));
            ::_exit(0);
        }
    }

    // Wait until SIGCHLD handler has reaped all children.
    for (int attempt = 0; attempt < 200 && gReapedCount < kChildCount; ++attempt) {
        ::usleep(5'000);
    }

    if (gReapedCount != kChildCount) {
        std::cerr << "expected " << kChildCount << " reaped children, got " << gReapedCount << '\n';
        return EXIT_FAILURE;
    }

    // Verify no unreaped children (zombies or running) remain: ECHILD expected.
    int leftoverStatus = 0;
    const pid_t leftover = ::waitpid(-1, &leftoverStatus, WNOHANG);
    if (leftover != -1 || errno != ECHILD) {
        std::cerr << "unexpected unreaped child remained\n";
        return EXIT_FAILURE;
    }

    std::cout << "[lab05] Reaped " << gReapedCount
              << " children via SIGCHLD; zero zombies remain (ECHILD verified)\n";
    return EXIT_SUCCESS;
}
