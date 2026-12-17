find_package(Qt6 REQUIRED COMPONENTS Core WebSockets)
find_package(nlohmann_json REQUIRED)

set(YRS_ROOT "${CMAKE_BINARY_DIR}/_deps/y-crdt")
set(YRS_INCLUDE_DIR "${YRS_ROOT}/tests-ffi/include")
set(YRS_STATIC_LIB "${YRS_ROOT}/target/release/libyrs.a")

if(NOT EXISTS "${YRS_STATIC_LIB}" OR NOT EXISTS "${YRS_INCLUDE_DIR}/libyrs.h")
    message(FATAL_ERROR "libyrs not found at ${YRS_STATIC_LIB}; build y-crdt/yffi first.")
endif()

add_library(forge_yrs STATIC IMPORTED GLOBAL)
set_target_properties(forge_yrs PROPERTIES
    IMPORTED_LOCATION "${YRS_STATIC_LIB}"
    INTERFACE_INCLUDE_DIRECTORIES "${YRS_INCLUDE_DIR}"
)

add_library(forge_collab STATIC
    CollabClient.cpp
    CollabClient.hpp
    CollabServer.cpp
    CollabServer.hpp
    CollabSessionManager.cpp
    CollabSessionManager.hpp
    CollabTypes.cpp
    CollabTypes.hpp
    CrdtDocument.cpp
    CrdtDocument.hpp
)

target_include_directories(forge_collab PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${YRS_INCLUDE_DIR}
)

target_link_libraries(forge_collab PUBLIC
    Qt6::Core
    Qt6::WebSockets
    nlohmann_json::nlohmann_json
    forge_debugger
    forge_execution
    forge_yrs
    pthread
    dl
    m
)

target_compile_definitions(forge_collab PRIVATE
    FORGE_EXECD_PATH="$<TARGET_FILE:forge-execd>"
    FORGE_DEBUGD_PATH="$<TARGET_FILE:forge-debugd>"
)

target_compile_features(forge_collab PUBLIC cxx_std_20)
forge_enable_warnings(forge_collab)
add_dependencies(forge_collab forge-execd forge-debugd)
