#
# AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# A plugin built as a third party would build it, against the installed SDK alone (tools/ci.sh sdk): the sample module,
# with nothing from the source tree but its one file.
cmake_minimum_required(VERSION 3.23...4.2)
project(athenasip_sdk_check LANGUAGES CXX)

find_package(AthenaSIP ${ATHENA_VERSION} EXACT REQUIRED)

add_library(sample_module MODULE ${CMAKE_CURRENT_SOURCE_DIR}/../modules/sample_module.cpp)
target_link_libraries(sample_module PRIVATE AthenaSIP::plugin)
set_target_properties(sample_module PROPERTIES PREFIX "")
