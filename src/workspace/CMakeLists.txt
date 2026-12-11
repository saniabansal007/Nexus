add_library(forge_workspace STATIC
    WorkspaceInfo.cpp
    WorkspaceInfo.hpp
    WorkspaceManager.cpp
    WorkspaceManager.hpp
)

target_include_directories(forge_workspace PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_compile_features(forge_workspace PUBLIC cxx_std_20)
forge_enable_warnings(forge_workspace)
