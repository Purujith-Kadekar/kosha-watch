cmake_minimum_required(VERSION 3.16)
# PlatformIO cannot find the main target with EXTRA_COMPONENT_DIRS, so copy the firmware's vendored components here.
foreach(c esp-sr esp-dsp dl_fft)
  file(COPY "${CMAKE_CURRENT_LIST_DIR}/../../components/${c}" DESTINATION "${CMAKE_CURRENT_LIST_DIR}/components")
endforeach()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(replay)
