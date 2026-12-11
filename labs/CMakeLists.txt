set(FORGE_LAB_TARGETS
    lab01_fork_wait
    lab02_pipe_redirect
    lab03_exit_status
    lab04_signals
    lab05_no_zombies
    lab06_thread_mutex
)

add_executable(lab01_fork_wait 01_fork_wait.cpp)
add_executable(lab02_pipe_redirect 02_pipe_redirect.cpp)
add_executable(lab03_exit_status 03_exit_status.cpp)
add_executable(lab04_signals 04_signals.cpp)
add_executable(lab05_no_zombies 05_no_zombies.cpp)
add_executable(lab06_thread_mutex 06_thread_mutex.cpp)

foreach(target_name IN LISTS FORGE_LAB_TARGETS)
    target_compile_features(${target_name} PRIVATE cxx_std_20)
    forge_enable_warnings(${target_name})

    if(FORGE_BUILD_TESTS)
        add_test(NAME ${target_name} COMMAND ${target_name})
    endif()
endforeach()
