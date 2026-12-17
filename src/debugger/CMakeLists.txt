add_library(forge_debugger STATIC
    DebuggerTypes.cpp
    DebuggerTypes.hpp
    GdbMiAdapter.cpp
    GdbMiAdapter.hpp
    GdbMiParser.cpp
    GdbMiParser.hpp
    IDebuggerAdapter.hpp
)

target_include_directories(forge_debugger PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(forge_debugger PUBLIC
    forge_process
)

target_compile_features(forge_debugger PUBLIC cxx_std_20)
forge_enable_warnings(forge_debugger)
