cmake_minimum_required(VERSION 3.20)

project(padt LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_executable(padt
    src/main.cpp
    src/idle_config.cpp
    src/notification.cpp
    src/storage/interval_store.cpp
    src/storage/sqlite_storage.cpp
    src/storage/event_journal.cpp
    src/wm/wm_ipc.cpp
    src/wm/niri/ipc.cpp
    src/wm/niri/desktop_state.cpp
    src/wm/hyprland/ipc.cpp
    src/wm/hyprland/desktop_state.cpp
    src/wm/hyprland/activity.cpp
    src/activity/activity_tracker.cpp
    src/activity/idle_tracker.cpp
    src/browser/browser_context.cpp
    src/tmux/tmux_context.cpp
    src/tmux/tmux_event.cpp
)

add_executable(padt-browser-host
    contrib/padt-browser-host.cpp
)
target_include_directories(padt-browser-host PRIVATE ${PROJECT_SOURCE_DIR}/include)

target_include_directories(padt PRIVATE
    ${PROJECT_SOURCE_DIR}/include
)

find_package(nlohmann_json CONFIG REQUIRED)

find_package(SQLite3 REQUIRED)
if(NOT TARGET SQLite3::SQLite3)
    add_library(SQLite3::SQLite3 ALIAS SQLite::SQLite3)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(UUID REQUIRED IMPORTED_TARGET uuid)
target_link_libraries(padt PRIVATE nlohmann_json::nlohmann_json SQLite3::SQLite3 PkgConfig::UUID)

target_compile_options(padt PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)
target_compile_options(padt-browser-host PRIVATE -Wall -Wextra -Wpedantic)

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

    add_executable(niri_state_test tests/niri_state.cpp src/wm/niri/desktop_state.cpp)
    target_include_directories(niri_state_test PRIVATE ${PROJECT_SOURCE_DIR}/include)
    target_link_libraries(niri_state_test PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME niri_state COMMAND niri_state_test)

    find_program(NODE_EXECUTABLE node)
    if(NODE_EXECUTABLE)
        add_test(NAME browser_extension COMMAND ${NODE_EXECUTABLE}
            ${PROJECT_SOURCE_DIR}/tests/browser_extension.js
            ${PROJECT_SOURCE_DIR}/contrib/browser-extension/background.js)
    endif()

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME idle_integration COMMAND ${Python3_EXECUTABLE}
            ${PROJECT_SOURCE_DIR}/tests/idle_integration.py $<TARGET_FILE:padt>)
        add_test(NAME storage_integration COMMAND ${Python3_EXECUTABLE} -B
            ${PROJECT_SOURCE_DIR}/tests/storage_integration.py $<TARGET_FILE:padt>)
        add_test(NAME niri_integration COMMAND ${Python3_EXECUTABLE} -B
            ${PROJECT_SOURCE_DIR}/tests/niri_integration.py $<TARGET_FILE:padt>)
        add_test(NAME browser_integration COMMAND ${Python3_EXECUTABLE} -B
            ${PROJECT_SOURCE_DIR}/tests/browser_integration.py $<TARGET_FILE:padt> $<TARGET_FILE:padt-browser-host>)
        set_tests_properties(idle_integration storage_integration niri_integration browser_integration PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 30 RESOURCE_LOCK padt_tmux_socket)
    endif()
endif()


include(GNUInstallDirs)

install(TARGETS padt
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(FILES contrib/systemd/padt.service
    DESTINATION ${CMAKE_INSTALL_DATADIR}/systemd/user
)
