cmake_minimum_required(VERSION 3.22)

# The firmware version is FIRMWARE_VERSION at the top of main/main.c. A change there reruns CMake.
set(version_file ${CMAKE_CURRENT_LIST_DIR}/main/main.c)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${version_file})
file(STRINGS ${version_file} version_line REGEX "^#define FIRMWARE_VERSION +\"[^\"]+\"")
if(NOT version_line MATCHES "\"([^\"]+)\"")
    message(FATAL_ERROR "main/main.c needs a line like: #define FIRMWARE_VERSION \"1.0.0\"")
endif()
set(PROJECT_VER "${CMAKE_MATCH_1}")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(smart_ro)

# anedya-esp 0.0.16 does not compile on ESP-IDF 6 as shipped (CLAUDE.md section 7).
idf_component_get_property(anedya_lib anedya__anedya-esp COMPONENT_LIB)
target_compile_options(${anedya_lib} PRIVATE
    "SHELL:-include time.h" -Wno-error=discarded-qualifiers)
