add_library(forge_terminal STATIC
    PtySession.cpp
    PtySession.hpp
    TerminalConfig.cpp
    TerminalConfig.hpp
)

target_include_directories(forge_terminal PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_compile_features(forge_terminal PUBLIC cxx_std_20)
forge_enable_warnings(forge_terminal)
