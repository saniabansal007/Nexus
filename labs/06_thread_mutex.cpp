/**
 * Lab 06: Running work on separate threads and protecting shared state with a mutex.
 *
 * OS / Concurrency concepts:
 * - std::jthread spawns OS threads (pthreads on Linux) and automatically joins
 *   on destruction, keeping blocking work off the UI/main thread.
 * - std::mutex + std::scoped_lock enforce mutual exclusion so concurrent
 *   updates to shared state cannot race or corrupt memory.
 */

#include <cstdlib>
#include <iostream>
#include <mutex>
#include <thread>
#include <vector>

namespace {

struct SharedLog {
    std::mutex mutex;
    int totalIncrements{0};
    std::vector<int> workerIds;
};

} // namespace

int main() {
    constexpr int kWorkers = 4;
    constexpr int kIterationsPerWorker = 10'000;

    SharedLog shared;
    {
        std::vector<std::jthread> threads;
        threads.reserve(kWorkers);

        for (int workerId = 0; workerId < kWorkers; ++workerId) {
            threads.emplace_back([workerId, &shared]() {
                for (int i = 0; i < kIterationsPerWorker; ++i) {
                    std::scoped_lock lock(shared.mutex);
                    ++shared.totalIncrements;
                }
                std::scoped_lock lock(shared.mutex);
                shared.workerIds.push_back(workerId);
            });
        }
    } // All std::jthread instances join here cleanly.

    const int expected = kWorkers * kIterationsPerWorker;
    if (shared.totalIncrements != expected || shared.workerIds.size() != kWorkers) {
        std::cerr << "race condition or missed update detected\n";
        return EXIT_FAILURE;
    }

    std::cout << "[lab06] Completed " << shared.totalIncrements
              << " mutex-protected updates across " << shared.workerIds.size() << " threads\n";
    return EXIT_SUCCESS;
}
