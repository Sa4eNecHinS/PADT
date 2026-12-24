cmake_minimum_required(VERSION 3.20)

project(padt LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_executable(padt
    src/main.cpp
    src/idle_config.cpp
    src/wm/wm_ipc.cpp
    src/wm/activity.cpp
    src/wm/hyprland/ipc.cpp
    src/wm/hyprland/desktop_state.cpp
    src/wm/hyprland/activity.cpp
    src/activity/activity_tracker.cpp
    src/activity/idle_tracker.cpp
    src/tmux/tmux_context.cpp
    src/tmux/tmux_event.cpp
)

target_include_directories(padt PRIVATE
    ${PROJECT_SOURCE_DIR}/include
)

find_package(nlohmann_json CONFIG REQUIRED)
target_link_libraries(padt PRIVATE nlohmann_json::nlohmann_json)

target_compile_options(padt PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)

include(CTest)
if(BUILD_TESTING)
    add_executable(activity_tracker_test
        tests/activity_tracker.cpp
        src/activity/activity_tracker.cpp
    )
    target_include_directories(activity_tracker_test PRIVATE ${PROJECT_SOURCE_DIR}/include)
    add_test(NAME activity_tracker COMMAND activity_tracker_test)

    add_executable(idle_tracker_test tests/idle_tracker.cpp src/activity/idle_tracker.cpp)
    target_include_directories(idle_tracker_test PRIVATE ${PROJECT_SOURCE_DIR}/include)
    add_test(NAME idle_tracker COMMAND idle_tracker_test)

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME idle_integration COMMAND ${Python3_EXECUTABLE}
            ${PROJECT_SOURCE_DIR}/tests/idle_integration.py $<TARGET_FILE:padt>)
        set_tests_properties(idle_integration PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)
    endif()
endif()
