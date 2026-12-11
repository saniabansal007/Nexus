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
