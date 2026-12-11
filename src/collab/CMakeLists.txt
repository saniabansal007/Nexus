add_library(forge_collab STATIC
    CollabTypes.cpp
    CollabTypes.hpp
)

target_include_directories(forge_collab PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_compile_features(forge_collab PUBLIC cxx_std_20)
forge_enable_warnings(forge_collab)
