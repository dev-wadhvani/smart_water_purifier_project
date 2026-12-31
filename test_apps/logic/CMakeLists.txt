# Tests for the decision logic. Runs on QEMU or on any ESP32-S3, needs no wiring.
cmake_minimum_required(VERSION 3.22)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(logic_test)
