# FORGE Architecture Overview

FORGE is organized into focused C++20 modules so non-UI domain logic stays decoupled from Qt Widgets and can be tested independently:

- `src/app/` (`forge_app`): Qt 6 desktop shell and UI entry point (`MainWindow`).
- `src/workspace/` (`forge_workspace`): Project/workspace metadata, path safety, and file discovery.
- `src/process/` (`forge_process`): Process supervision, timeouts, cancellation, and OS resource limits.
- `src/execution/` (`forge_execution`): Compilation and sandboxed program execution orchestration.
- `src/terminal/` (`forge_terminal`): Integrated PTY terminal backend and configuration.
- `src/debugger/` (`forge_debugger`): GDB/MI integration and breakpoint/inspection models.
- `src/collab/` (`forge_collab`): Real-time collaborative editing state and workspace permissions.
- `tests/` (`forge_tests`): Unit and integration tests executed via CTest.
- `examples/`: Sample C++20 programs used for testing workspace, build, and debug flows.
