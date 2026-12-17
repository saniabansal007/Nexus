find_package(Qt6 REQUIRED COMPONENTS Core WebSockets)
find_package(nlohmann_json REQUIRED)

add_library(forge_collab STATIC
    CollabServer.cpp
    CollabServer.hpp
    CollabSessionManager.cpp
    CollabSessionManager.hpp
    CollabTypes.cpp
    CollabTypes.hpp
)

target_include_directories(forge_collab PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(forge_collab PUBLIC
    Qt6::Core
    Qt6::WebSockets
    nlohmann_json::nlohmann_json
)

target_compile_features(forge_collab PUBLIC cxx_std_20)
forge_enable_warnings(forge_collab)
