cmake_minimum_required(VERSION 3.16)
project(waydrover VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)

# --- shim -----------------------------------------------------------------
add_library(waydrover_shim SHARED src/shim/waydrover.c)
target_link_libraries(waydrover_shim PRIVATE dl pthread)
set_target_properties(waydrover_shim PROPERTIES
    OUTPUT_NAME drover
    PREFIX ""
    SUFFIX ".so")

# --- shared core (GUI + CLI) ----------------------------------------------
add_library(app_core STATIC src/app_core.cpp)
target_include_directories(app_core PUBLIC src)
target_link_libraries(app_core PUBLIC Qt6::Core)

# --- application ------------------------------------------------------------
add_executable(waydrover src/main.cpp src/mainwindow.cpp src/mainwindow.h)
target_link_libraries(waydrover PRIVATE app_core Qt6::Gui Qt6::Widgets)
add_dependencies(waydrover waydrover_shim)

# config template next to the binary in the build tree (dev convenience)
add_custom_command(TARGET waydrover POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_CURRENT_SOURCE_DIR}/waydrover.ini
            ${CMAKE_CURRENT_BINARY_DIR}/waydrover.ini)

install(TARGETS waydrover
        RUNTIME DESTINATION bin)
install(TARGETS waydrover_shim
        LIBRARY DESTINATION lib/waydrover)
install(FILES waydrover.ini
        DESTINATION share/waydrover)
install(FILES packaging/appimage/waydrover.desktop
        DESTINATION share/applications)
install(FILES packaging/appimage/waydrover.svg
        DESTINATION share/icons/hicolor/scalable/apps)

# --- tests ------------------------------------------------------------------
enable_testing()

add_executable(test_core tests/test_core.cpp)
target_link_libraries(test_core PRIVATE app_core)
add_test(NAME core COMMAND test_core)

add_executable(udp_sender tests/udp_sender.c)
add_executable(shim_receiver tests/shim_receiver.c)
add_test(NAME shim_integration
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_shim_integration.sh
            $<TARGET_FILE:udp_sender>
            $<TARGET_FILE:shim_receiver>
            $<TARGET_FILE:waydrover_shim>)
