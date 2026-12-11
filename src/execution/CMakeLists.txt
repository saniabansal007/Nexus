add_library(forge_execution STATIC
    CompilerConfig.cpp
    CompilerConfig.hpp
    DiagnosticParser.cpp
    DiagnosticParser.hpp
    ExecutionTypes.cpp
    ExecutionTypes.hpp
    GccClangBuildService.cpp
    GccClangBuildService.hpp
    IBuildService.hpp
    IExecutionService.hpp
    LocalExecutionService.cpp
    LocalExecutionService.hpp
    RequestValidator.cpp
    RequestValidator.hpp
)

target_include_directories(forge_execution PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(forge_execution PUBLIC
    forge_process
    forge_workspace
)

target_compile_features(forge_execution PUBLIC cxx_std_20)
forge_enable_warnings(forge_execution)
