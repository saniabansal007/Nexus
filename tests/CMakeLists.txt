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
