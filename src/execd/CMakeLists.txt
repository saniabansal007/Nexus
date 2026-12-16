find_package(nlohmann_json REQUIRED)

add_executable(forge-execd
    main.cpp
)

target_link_libraries(forge-execd PRIVATE
    forge_execution
    forge_process
    forge_workspace
    nlohmann_json::nlohmann_json
)

target_compile_features(forge-execd PRIVATE cxx_std_20)
forge_enable_warnings(forge-execd)
