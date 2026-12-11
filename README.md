# FORGE

**FORGE** is a Linux-first collaborative desktop developer environment built with **C++20**, **Qt 6**, **CMake**, and Linux OS primitives.

> **Status:** Initial repository skeleton and build/test setup. Product features are not implemented yet.

## Prerequisites (Ubuntu / WSL 2)

Currently required to build and run the skeleton:
- C++20 compiler (`g++` 13+ or `clang++` 16+)
- `cmake` (>= 3.22)
- `qt6-base-dev` (Qt 6 Core, Widgets, Test)
- `libqscintilla2-qt6-dev` (QScintilla2 for Qt 6 code editor widget)
- `libvterm-dev` and `pkg-config` (VT100/ANSI terminal emulation library)
- Optional: `ninja-build`, `clang-format`, `clang-tidy`

## Build Instructions

From the repository root on Linux (or inside Ubuntu WSL 2 at `/mnt/d/ide`):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
```

> **WSL 2 Performance Tip:** You can place the build directory on native Linux storage for faster incremental builds:
> ```bash
> cmake -S /mnt/d/ide -B ~/.cache/forge-build -DCMAKE_BUILD_TYPE=Debug
> cmake --build ~/.cache/forge-build -j
> ```

## Run Tests

```bash
ctest --test-dir build --output-on-failure
```

(If running headless without a display server, set `QT_QPA_PLATFORM=offscreen`.)

## Run the Minimal Desktop App

```bash
./build/src/app/forge_app
```

## Formatting & Static Analysis

- Formatting rules are defined in `.clang-format`.
- Static-analysis rules are defined in `.clang-tidy` (with `compile_commands.json` exported automatically by CMake).
