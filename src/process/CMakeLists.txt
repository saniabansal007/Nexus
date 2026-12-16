find_package(PkgConfig REQUIRED)
pkg_check_modules(SECCOMP REQUIRED IMPORTED_TARGET libseccomp)

add_library(forge_process STATIC
    CgroupScope.cpp
    CgroupScope.hpp
    ProcessRunner.cpp
    ProcessRunner.hpp
    ProcessTypes.cpp
    ProcessTypes.hpp
    SeccompFilter.cpp
    SeccompFilter.hpp
)

target_include_directories(forge_process PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(forge_process PUBLIC
    PkgConfig::SECCOMP
)

target_compile_features(forge_process PUBLIC cxx_std_20)
forge_enable_warnings(forge_process)
