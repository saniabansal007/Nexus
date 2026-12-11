add_library(forge_process STATIC
    ProcessRunner.cpp
    ProcessRunner.hpp
    ProcessTypes.cpp
    ProcessTypes.hpp
)

target_include_directories(forge_process PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_compile_features(forge_process PUBLIC cxx_std_20)
forge_enable_warnings(forge_process)
