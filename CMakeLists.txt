cmake_minimum_required(VERSION 3.22)

# Firmware version. Raise it for every OTA build.
set(PROJECT_VER "1.0.0")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(smart_ro)

# anedya-esp 0.0.16 does not compile on ESP-IDF 6 as shipped (CLAUDE.md section 7).
idf_component_get_property(anedya_lib anedya__anedya-esp COMPONENT_LIB)
target_compile_options(${anedya_lib} PRIVATE
    "SHELL:-include time.h" -Wno-error=discarded-qualifiers)
