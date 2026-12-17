add_library(forge_git STATIC
    GitParser.cpp
    GitParser.hpp
    GitService.cpp
    GitService.hpp
    GitTypes.cpp
    GitTypes.hpp
)

target_include_directories(forge_git PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(forge_git PUBLIC
    forge_process
)

target_compile_features(forge_git PUBLIC cxx_std_20)
forge_enable_warnings(forge_git)
