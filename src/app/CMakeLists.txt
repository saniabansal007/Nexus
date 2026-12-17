find_package(QScintilla2 REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(VTERM REQUIRED IMPORTED_TARGET vterm)

qt_add_executable(forge_app
    main.cpp
    MainWindow.cpp
    MainWindow.hpp
    Theme.cpp
    Theme.hpp
    collab/CollabPanelWidget.cpp
    collab/CollabPanelWidget.hpp
    debugger/DebuggerWidget.cpp
    debugger/DebuggerWidget.hpp
    editor/FindReplaceBar.cpp
    editor/FindReplaceBar.hpp
    editor/IEditorView.hpp
    editor/QScintillaEditor.cpp
    editor/QScintillaEditor.hpp
    execution/BuildOutputWidget.cpp
    execution/BuildOutputWidget.hpp
    execution/RunOutputWidget.cpp
    execution/RunOutputWidget.hpp
    git/GitPanelWidget.cpp
    git/GitPanelWidget.hpp
    terminal/TerminalPanel.cpp
    terminal/TerminalPanel.hpp
    terminal/TerminalWidget.cpp
    terminal/TerminalWidget.hpp
)

target_link_libraries(forge_app PRIVATE
    Qt6::Core
    Qt6::Widgets
    QScintilla2::Qt6
    PkgConfig::VTERM
    forge_workspace
    forge_process
    forge_execution
    forge_terminal
    forge_debugger
    forge_git
    forge_collab
)

target_compile_features(forge_app PRIVATE cxx_std_20)
forge_enable_warnings(forge_app)
add_dependencies(forge_app forge-execd)
