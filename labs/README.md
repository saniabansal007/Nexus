# FORGE Systems Labs

Small, standalone Linux/POSIX + C++20 experiments that demonstrate the OS primitives FORGE's execution engine will later rely on. These targets are completely separate from the `src/` production modules.

## OS Concepts Covered

1. **`01_fork_wait` (`lab01_fork_wait`) — Process Creation & Waiting**
   - `fork()` clones the current process into parent and child.
   - `execvp()` replaces the child's memory image with a target program.
   - `waitpid()` pauses the parent until the child finishes and frees its kernel process entry.

2. **`02_pipe_redirect` (`lab02_pipe_redirect`) — Redirecting `stdout` and `stderr` via Pipes**
   - `pipe2(..., O_CLOEXEC)` creates a unidirectional kernel byte buffer (read fd, write fd).
   - `dup2()` duplicates the pipe's write end onto `STDOUT_FILENO` and `STDERR_FILENO` in the child.
   - Closing unused pipe ends in both parent and child is essential so `read()` receives EOF (`0`) when the child exits.

3. **`03_exit_status` (`lab03_exit_status`) — Reading Exit Status & Termination Cause**
   - `waitpid()` returns a packed integer status, not a raw exit code.
   - `WIFEXITED(status)` + `WEXITSTATUS(status)` extract normal exit codes (`0..255`).
   - `WIFSIGNALED(status)` + `WTERMSIG(status)` detect when a process was killed by a signal.

4. **`04_signals` (`lab04_signals`) — Sending Signals to a Child Process**
   - `kill(pid, SIGTERM)` asks the kernel to deliver a termination signal to a specific child PID.
   - This is the foundation for execution timeouts and user-initiated "Stop/Cancel" in FORGE.

5. **`05_no_zombies` (`lab05_no_zombies`) — Reaping Children Without Zombies**
   - When a child exits before the parent calls `waitpid()`, it becomes a **zombie (`Z`)** holding a PID slot until reaped.
   - Installing a `SIGCHLD` handler with `sigaction` (`SA_RESTART | SA_NOCLDSTOP`) and looping `waitpid(-1, &status, WNOHANG)` reaps all terminated children asynchronously without leaving zombies.

6. **`06_thread_mutex` (`lab06_thread_mutex`) — Worker Threads & Mutex Protection**
   - `std::jthread` runs work off the main thread so blocking tasks never freeze a UI.
   - `std::mutex` + `std::scoped_lock` serialize access to shared state, preventing data races.

## Building and Running

```bash
cmake -S /mnt/d/ide -B /mnt/d/ide/build -DCMAKE_BUILD_TYPE=Debug
cmake --build /mnt/d/ide/build -j
```

Run each lab individually from `/mnt/d/ide/build`:

```bash
./labs/lab01_fork_wait
./labs/lab02_pipe_redirect
./labs/lab03_exit_status
./labs/lab04_signals
./labs/lab05_no_zombies
./labs/lab06_thread_mutex
```

Or run all labs + smoke tests via CTest:

```bash
QT_QPA_PLATFORM=offscreen ctest --test-dir /mnt/d/ide/build --output-on-failure
```
