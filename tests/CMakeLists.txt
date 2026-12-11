find_package(Qt6 REQUIRED COMPONENTS Test)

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
