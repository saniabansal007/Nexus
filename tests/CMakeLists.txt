find_package(Qt6 REQUIRED COMPONENTS Test Widgets)
find_package(QScintilla2 REQUIRED)

qt_add_executable(forge_tests
    smoke_test.cpp
)

target_link_libraries(forge_tests PRIVATE
    Qt6::Test
    forge_workspace
    forge_process
    forge_execution
    forge_terminal
    forge_debugger
    forge_collab
)

target_compile_features(forge_tests PRIVATE cxx_std_20)
forge_enable_warnings(forge_tests)

add_test(NAME forge_smoke_test COMMAND forge_tests)

qt_add_executable(forge_workspace_tests
    workspace_test.cpp
)

target_link_libraries(forge_workspace_tests PRIVATE
    Qt6::Test
    forge_workspace
)

target_compile_features(forge_workspace_tests PRIVATE cxx_std_20)
forge_enable_warnings(forge_workspace_tests)

add_test(NAME forge_workspace_test COMMAND forge_workspace_tests)

qt_add_executable(forge_editor_tests
    editor_test.cpp
    ${CMAKE_SOURCE_DIR}/src/app/editor/IEditorView.hpp
    ${CMAKE_SOURCE_DIR}/src/app/editor/QScintillaEditor.cpp
    ${CMAKE_SOURCE_DIR}/src/app/editor/QScintillaEditor.hpp
)

target_include_directories(forge_editor_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)

target_compile_definitions(forge_editor_tests PRIVATE
    FORGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)

target_link_libraries(forge_editor_tests PRIVATE
    Qt6::Test
    Qt6::Widgets
    QScintilla2::Qt6
    forge_workspace
)

target_compile_features(forge_editor_tests PRIVATE cxx_std_20)
forge_enable_warnings(forge_editor_tests)

add_test(NAME forge_editor_test COMMAND forge_editor_tests)

qt_add_executable(forge_terminal_tests
    terminal_test.cpp
)

target_link_libraries(forge_terminal_tests PRIVATE
    Qt6::Test
    forge_terminal
)

target_compile_features(forge_terminal_tests PRIVATE cxx_std_20)
forge_enable_warnings(forge_terminal_tests)

add_test(NAME forge_terminal_test COMMAND forge_terminal_tests)

qt_add_executable(forge_execution_api_tests
    execution_api_test.cpp
)

target_link_libraries(forge_execution_api_tests PRIVATE
    Qt6::Test
    forge_execution
)

target_compile_features(forge_execution_api_tests PRIVATE cxx_std_20)
forge_enable_warnings(forge_execution_api_tests)

add_test(NAME forge_execution_api_test COMMAND forge_execution_api_tests)

qt_add_executable(forge_build_service_tests
    build_service_test.cpp
)

target_link_libraries(forge_build_service_tests PRIVATE
    Qt6::Test
    forge_execution
)

target_compile_features(forge_build_service_tests PRIVATE cxx_std_20)
forge_enable_warnings(forge_build_service_tests)

add_test(NAME forge_build_service_test COMMAND forge_build_service_tests)

qt_add_executable(forge_execution_service_tests
    execution_service_test.cpp
)

target_link_libraries(forge_execution_service_tests PRIVATE
    Qt6::Test
    forge_execution
)

target_compile_features(forge_execution_service_tests PRIVATE cxx_std_20)
forge_enable_warnings(forge_execution_service_tests)

add_test(NAME forge_execution_service_test COMMAND forge_execution_service_tests)

qt_add_executable(forge_supervision_tests
    supervision_test.cpp
)

target_link_libraries(forge_supervision_tests PRIVATE
    Qt6::Test
    forge_execution
)

target_compile_features(forge_supervision_tests PRIVATE cxx_std_20)
forge_enable_warnings(forge_supervision_tests)

add_test(NAME forge_supervision_test COMMAND forge_supervision_tests)

find_package(PkgConfig REQUIRED)
pkg_check_modules(VTERM REQUIRED IMPORTED_TARGET vterm)

qt_add_executable(forge_ui_workflow_tests
    ui_workflow_test.cpp
    ${CMAKE_SOURCE_DIR}/src/app/MainWindow.cpp
    ${CMAKE_SOURCE_DIR}/src/app/MainWindow.hpp
    ${CMAKE_SOURCE_DIR}/src/app/collab/CollabPanelWidget.cpp
    ${CMAKE_SOURCE_DIR}/src/app/collab/CollabPanelWidget.hpp
    ${CMAKE_SOURCE_DIR}/src/app/debugger/DebuggerWidget.cpp
    ${CMAKE_SOURCE_DIR}/src/app/debugger/DebuggerWidget.hpp
    ${CMAKE_SOURCE_DIR}/src/app/editor/FindReplaceBar.cpp
    ${CMAKE_SOURCE_DIR}/src/app/editor/FindReplaceBar.hpp
    ${CMAKE_SOURCE_DIR}/src/app/editor/IEditorView.hpp
    ${CMAKE_SOURCE_DIR}/src/app/editor/QScintillaEditor.cpp
    ${CMAKE_SOURCE_DIR}/src/app/editor/QScintillaEditor.hpp
    ${CMAKE_SOURCE_DIR}/src/app/execution/BuildOutputWidget.cpp
    ${CMAKE_SOURCE_DIR}/src/app/execution/BuildOutputWidget.hpp
    ${CMAKE_SOURCE_DIR}/src/app/execution/RunOutputWidget.cpp
    ${CMAKE_SOURCE_DIR}/src/app/execution/RunOutputWidget.hpp
    ${CMAKE_SOURCE_DIR}/src/app/git/GitPanelWidget.cpp
    ${CMAKE_SOURCE_DIR}/src/app/git/GitPanelWidget.hpp
    ${CMAKE_SOURCE_DIR}/src/app/terminal/TerminalPanel.cpp
    ${CMAKE_SOURCE_DIR}/src/app/terminal/TerminalPanel.hpp
    ${CMAKE_SOURCE_DIR}/src/app/terminal/TerminalWidget.cpp
    ${CMAKE_SOURCE_DIR}/src/app/terminal/TerminalWidget.hpp
)

target_include_directories(forge_ui_workflow_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/app
)

target_link_libraries(forge_ui_workflow_tests PRIVATE
    Qt6::Test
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

target_compile_features(forge_ui_workflow_tests PRIVATE cxx_std_20)
forge_enable_warnings(forge_ui_workflow_tests)

add_test(NAME forge_ui_workflow_test COMMAND forge_ui_workflow_tests)

qt_add_executable(forge_sandbox_tests
    sandbox_test.cpp
)

target_link_libraries(forge_sandbox_tests PRIVATE
    Qt6::Test
    forge_execution
)

target_compile_features(forge_sandbox_tests PRIVATE cxx_std_20)
forge_enable_warnings(forge_sandbox_tests)

add_test(NAME forge_sandbox_test COMMAND forge_sandbox_tests)

qt_add_executable(forge_execd_worker_tests
    execd_worker_test.cpp
)

target_compile_definitions(forge_execd_worker_tests PRIVATE
    FORGE_EXECD_PATH="$<TARGET_FILE:forge-execd>"
)

target_link_libraries(forge_execd_worker_tests PRIVATE
    Qt6::Test
    forge_execution
)

target_compile_features(forge_execd_worker_tests PRIVATE cxx_std_20)
forge_enable_warnings(forge_execd_worker_tests)
add_dependencies(forge_execd_worker_tests forge-execd)

add_test(NAME forge_execd_worker_test COMMAND forge_execd_worker_tests)

qt_add_executable(forge_worker_security_tests
    worker_security_suite_test.cpp
)

target_compile_definitions(forge_worker_security_tests PRIVATE
    FORGE_EXECD_PATH="$<TARGET_FILE:forge-execd>"
)

target_link_libraries(forge_worker_security_tests PRIVATE
    Qt6::Test
    forge_execution
)

target_compile_features(forge_worker_security_tests PRIVATE cxx_std_20)
forge_enable_warnings(forge_worker_security_tests)
add_dependencies(forge_worker_security_tests forge-execd)

add_test(NAME forge_worker_security_test COMMAND forge_worker_security_tests)

add_executable(forge_mock_gdb
    mock_gdb_mi.cpp
)
target_compile_features(forge_mock_gdb PRIVATE cxx_std_20)
forge_enable_warnings(forge_mock_gdb)

qt_add_executable(forge_debugger_tests
    debugger_test.cpp
)

target_compile_definitions(forge_debugger_tests PRIVATE
    FORGE_MOCK_GDB_PATH="$<TARGET_FILE:forge_mock_gdb>"
)

target_link_libraries(forge_debugger_tests PRIVATE
    Qt6::Test
    forge_debugger
    forge_git
    forge_collab
)

target_compile_features(forge_debugger_tests PRIVATE cxx_std_20)
forge_enable_warnings(forge_debugger_tests)
add_dependencies(forge_debugger_tests forge_mock_gdb)

add_test(NAME forge_debugger_test COMMAND forge_debugger_tests)

qt_add_executable(forge_git_tests
    git_test.cpp
)

target_link_libraries(forge_git_tests PRIVATE
    Qt6::Test
    forge_git
)

target_compile_features(forge_git_tests PRIVATE cxx_std_20)
forge_enable_warnings(forge_git_tests)

add_test(NAME forge_git_test COMMAND forge_git_tests)

qt_add_executable(forge_collab_tests
    collab_test.cpp
)

target_compile_definitions(forge_collab_tests PRIVATE
    FORGE_DEBUGD_PATH="$<TARGET_FILE:forge-debugd>"
)

target_link_libraries(forge_collab_tests PRIVATE
    Qt6::Test
    forge_collab
)

target_compile_features(forge_collab_tests PRIVATE cxx_std_20)
forge_enable_warnings(forge_collab_tests)

add_test(NAME forge_collab_test COMMAND forge_collab_tests)
