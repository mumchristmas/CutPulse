cmake_minimum_required(VERSION 3.20)
project(wm_backend LANGUAGES C)

if(NOT ESP_GSP_COMPONENT_DIR AND DEFINED ENV{ESP_GSP_COMPONENT_DIR})
    set(ESP_GSP_COMPONENT_DIR "$ENV{ESP_GSP_COMPONENT_DIR}")
endif()
if(NOT ESP_GSP_COMPONENT_DIR)
    foreach(candidate IN ITEMS
            "${CMAKE_CURRENT_LIST_DIR}/../../../managed_components/espressif__esp-gsp")
        get_filename_component(candidate "${candidate}" ABSOLUTE)
        if(EXISTS "${candidate}/tools/sim_bridge/CMakeLists.txt")
            set(ESP_GSP_COMPONENT_DIR "${candidate}")
            break()
        endif()
    endforeach()
endif()
if(NOT EXISTS "${ESP_GSP_COMPONENT_DIR}/tools/sim_bridge/CMakeLists.txt")
    message(FATAL_ERROR
        "Install espressif/esp-gsp first, or set ESP_GSP_COMPONENT_DIR")
endif()

add_subdirectory("${ESP_GSP_COMPONENT_DIR}/tools/sim_bridge" sim_bridge)
gsp_add_backend(wm_backend
    SOURCES ../dashboard.c ../poll_editor.c ../cloud.c ../nayuki/qrcodegen.c ../../app_metrics/toolmap.c ../../app_metrics/history.c platform_pc.c ../../app_capture/spectrum.c
    INCLUDE_DIRECTORIES ../include ../../app_metrics/include ../../app_capture
    SCENES ../ui/main.json)
set(ver_file "${CMAKE_CURRENT_LIST_DIR}/../../../version.txt")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ver_file}")
file(STRINGS "${ver_file}" WM_VERSION LIMIT_COUNT 1)
foreach(backend wm_backend wm_backend_module)
    target_compile_definitions(${backend} PRIVATE WM_VERSION="${WM_VERSION}" WM_DEMO_FILE="${CMAKE_CURRENT_LIST_DIR}/../demo.bin")
endforeach()
