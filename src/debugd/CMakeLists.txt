add_executable(forge-debugd
    main.cpp
)

target_link_libraries(forge-debugd PRIVATE
    forge_process
    forge_workspace
)

target_compile_features(forge-debugd PRIVATE cxx_std_20)
forge_enable_warnings(forge-debugd)
