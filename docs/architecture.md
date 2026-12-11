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
  3. **Central Editor Area (`QTabWidget`)**: Hosts a welcome tab and opens activated files in monospace `QPlainTextEdit` tabs.
  4. **Bottom Panel Dock (`QDockWidget` + `QTabWidget`)**: Reserves dedicated `Terminal`, `Build Output`, and `Debugger` tabs for upcoming milestones.
  5. **Status Bar (`QStatusBar`)**: Shows the active workspace path and current editor cursor position (`Ln`, `Col`).
- **Separation of Concerns**: Workspace path resolution and directory validation live in `forge_workspace` (`WorkspaceInfo::fromPath`, `WorkspaceInfo::hasValidRoot`), keeping filesystem rules independent of Qt Widgets.
