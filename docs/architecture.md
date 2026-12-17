# FORGE Architecture Overview

FORGE is organized into focused C++20 modules so non-UI domain logic stays decoupled from Qt Widgets and can be tested independently:

- `src/app/` (`forge_app`): Qt 6 desktop shell and UI entry point.
- `src/workspace/` (`forge_workspace`): Project/workspace metadata, path resolution, and file discovery.
- `src/process/` (`forge_process`): Process supervision, timeouts, cancellation, and OS resource limits.
- `src/execution/` (`forge_execution`): Compilation and sandboxed program execution orchestration.
- `src/terminal/` (`forge_terminal`): Integrated PTY terminal backend and configuration.
- `src/debugger/` (`forge_debugger`): GDB/MI integration and breakpoint/inspection models.
- `src/collab/` (`forge_collab`): Real-time collaborative editing state and workspace permissions.
- `tests/` (`forge_tests`): Unit and integration tests executed via CTest.
- `examples/`: Sample C++20 programs used for testing workspace, build, and debug flows.

## Main UI Components (`src/app/`)

- **`main.cpp` & `Theme` (`Theme.hpp` / `Theme.cpp`)**: Bootstraps `QApplication`, applies the Fusion dark palette and stylesheet, optionally opens a workspace passed on the command line, and shows `MainWindow`.
- **`MainWindow` (`MainWindow.hpp` / `MainWindow.cpp`)**: Top-level `QMainWindow` coordinating four UI regions without blocking the main event loop:
  1. **Menu Bar & Toolbar**: Provides `File -> Open Workspace...`, `View` dock toggles, and explicitly disabled placeholders for future `Build`, `Run`, `Start Debugger`, and `Collaborate` actions.
  2. **Left File Explorer Dock (`QDockWidget` + `QTreeView` + `QFileSystemModel`)**: Displays the active workspace header and directory tree. `QFileSystemModel` scans directories asynchronously on its own internal thread so browsing large folders does not freeze the UI.
  3. **Central Editor Area (`QTabWidget` + `FindReplaceBar` + `IEditorView`)**: Hosts a welcome tab, a toggleable Find/Replace bar (`Ctrl+F` / `Ctrl+H`), and closable code-editor tabs behind the `IEditorView` interface (`src/app/editor/IEditorView.hpp`). The current implementation (`QScintillaEditor`) wraps **QScintilla2** (`libqscintilla2-qt6-dev`) for C++/CMake syntax highlighting, line numbers, current-line highlighting, 4-space auto-indentation, brace matching, and find/replace.
  4. **Bottom Panel Dock (`QDockWidget` + `QTabWidget`)**: Hosts the interactive **Terminal** (`TerminalWidget` backed by `forge_terminal::PtySession` + `libvterm`) alongside reserved `Build Output` and `Debugger` tabs. All PTY reading/polling runs on a background `std::jthread` and marshals output to the UI thread via queued `QMetaObject::invokeMethod`.
  5. **Status Bar (`QStatusBar`)**: Shows the active workspace path and current editor cursor position (`Ln`, `Col`).
- **Separation of Concerns**: Workspace path resolution and directory validation live in `forge_workspace` (`WorkspaceInfo`, `WorkspaceManager`), keeping filesystem rules independent of Qt Widgets. Similarly, `MainWindow` interacts only with `IEditorView` so the QScintilla2 backend can be replaced later without changing the window shell.

## Build & Execution Engine Internal API (`src/execution/`)

- **Separation of Compilation and Execution**:
  - `IBuildService` (`src/execution/IBuildService.hpp`) handles C++ compilation (`BuildRequest` -> `BuildResult` with structured `CompilerDiagnostic` items).
  - `IExecutionService` (`src/execution/IExecutionService.hpp`) handles running compiled binaries (`ExecutionRequest` with `stdinData` and `ResourceLimits` -> `ExecutionResult` with `stdoutText`, `stderrText`, `ExitStatus`, and `ExecutionMetadata`).
  - Keeping these behind abstract interfaces ensures UI widgets never spawn `g++`, `clang++`, or untrusted binaries directly on the UI thread.
- **Job State Machine**:
  - `JobStateMachine` enforces valid transitions across `QUEUED`, `BUILDING`, `RUNNING`, `COMPLETED`, `FAILED`, `TIMED_OUT`, and `CANCELLED`, recording `queuedAt`, `startedAt`, and `finishedAt` timestamps. Terminal states cannot transition further.
- **No Shell String Construction**:
  - `RequestValidator` validates workspace containment for all source, output, executable, and working-directory paths, restricts `cppStandard` (`c++17`, `c++20`, `c++23`), rejects compiler flags containing whitespace or shell metacharacters, and constructs explicit `argv` arrays (`buildCompilerArgv`) for `execvp`/`posix_spawn` rather than shell command strings.

## Editor Dependency & Licensing Considerations

- **Dependency**: `libqscintilla2-qt6-dev` (`2.14.1+dfsg-2` on Ubuntu 26.04, built against Qt 6.10).
- **Licensing**: The underlying Scintilla engine is permissively licensed (MIT/BSD-style), while **QScintilla2** itself is dual-licensed by Riverbank Computing under **GNU GPL v3** or a commercial license. Linking `forge_app` against the open-source QScintilla2 package requires GPL v3 compatibility for distribution unless a commercial QScintilla2 license is obtained or `IEditorView` is swapped to an alternative backend (such as a custom `QPlainTextEdit` + `QSyntaxHighlighter` or MIT/LGPL editor component).

## Debugger Adapter Architecture (`src/debugger/`)

- **UI / Protocol Separation**:
  - `IDebuggerAdapter` (`src/debugger/IDebuggerAdapter.hpp`) defines a pure C++20 interface (`startSession`, `loadSymbols`, `runTarget`, `stopSession`, `sendRawCommand`, `state`, `isActive`) with asynchronous callbacks (`DebuggerCallbacks`) so Qt UI widgets never parse GDB/MI text or manage GDB pipes directly.
  - `GdbMiAdapter` (`src/debugger/GdbMiAdapter.hpp` / `.cpp`) implements `IDebuggerAdapter` by spawning `gdb --interpreter=mi3 --quiet` via `fork`/`execvp` with `stdin`, `stdout`, `stderr`, and `wakeup` pipes (`O_CLOEXEC`, child `setpgid(0, 0)`).
- **Asynchronous I/O Loop**:
  - `GdbMiAdapter` reads `stdout` and `stderr` on a dedicated background `std::jthread` using non-blocking I/O and `poll()`, never blocking the caller or UI thread.
  - Complete lines are passed to `GdbMiParser::parseLine`, which parses GDB/MI tokens, result records (`^done`, `^running`, `^error`, `^exit`), async records (`*stopped`, `*running`, `+`, `=`), stream records (`~`, `@`, `&`), and recursive tuples/lists (`MiValue`).
- **State Machine & Cleanup**:
  - Session states progress across `Idle`, `Starting`, `LoadingSymbols` (`-file-exec-and-symbols`), `Ready`, `Running` (`-exec-run` / `*running`), `Paused` (`*stopped`), `Stopping`, and `Error` (e.g., symbol load failure or missing GDB/executable).
  - `stopSession()` and `~GdbMiAdapter()` send `-gdb-exit`, wake the reader thread, wait up to `stopTimeout`, and fall back to `SIGTERM`/`SIGKILL` on the child process group followed by `waitpid` reaping so no zombie processes remain.
- **Runtime Requirement**: Live debugging requires `gdb` with `--interpreter=mi3` installed on the host. If `gdb` is missing, `GdbMiAdapter::startSession()` fails cleanly with a descriptive error.
- **Stack & Variable Inspection (`GDB/MI`)**:
  - When the target pauses, `GdbMiAdapter` issues `-stack-list-frames` and `-stack-list-variables --all-values` automatically, and supports frame selection (`-stack-select-frame`) and expression evaluation (`-data-evaluate-expression`) for the selected variable inspector in `DebuggerWidget`.
  - **Limitations**:
    - Values optimized out by the compiler (`<optimized out>`), unavailable memory (`<unavailable>`), or invalid expressions are flagged as `Unavailable` rather than inferred from source text.
    - Variable values longer than 256 characters (for example large arrays or structs) are truncated in the UI (`[Truncated]`) to keep updates responsive; individual elements can be inspected via expressions (e.g. `arr[1]`).
    - Multi-threaded thread-switching and expandable MI variable-object trees (`-var-create` / `-var-list-children`) are not yet implemented; inspection targets the active stopped thread.
12. **Collaborative Sandboxed Debugging (`forge-debugd` + `CollabServer`)**:
    - `forge-debugd` (`src/debugd/main.cpp`) launches `gdb --interpreter=mi3 --quiet --nh --nx` strictly inside `bubblewrap` (`--unshare-all`, no network, `--clearenv`, read-only `/workspace` mount), `setrlimit` caps (`RLIMIT_AS`, `RLIMIT_CPU`, `RLIMIT_FSIZE`, `RLIMIT_NOFILE`), and a debugger-specific `libseccomp` BPF profile (`createDebuggerSeccompBpfFd`) that permits `ptrace` only inside the isolated PID namespace while blocking namespace escapes, `mount`, `bpf`, and kernel module syscalls.
    - Fail-closed: if `bwrap` or `seccomp` initialization fails, `forge-debugd` and `GdbMiAdapter` refuse to run and never fall back to host GDB.
    - `CollabServer` enforces a single-controller model: only the `Host` may start a shared debug session, explicit control transfer (`DEBUG_TRANSFER_CONTROL`) is permitted only to connected `Host`/`Executor` members, every debug action is validated against an allowlist (`continue`, `pause`, `step_over`, `step_into`, `step_out`, `request_stack`, `request_locals`, `DEBUG_BREAKPOINT_OP`) with `sendRawCommand()` never exposed, paths are sanitized to workspace-relative paths, and controller/host disconnects automatically revoke control or terminate the debugged process.
