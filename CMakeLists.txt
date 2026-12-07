cmake_minimum_required(VERSION 3.16)

set(PROJECT_VER "1.3.0")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(desk_radar)

# Stock esp-extconn 0.3.3 is the factory coprocessor driver (the ESP32 has no
# separate flashed slave image; this component pushes its firmware over SDIO).
# The factory tree patches trans_wifi.c so IDF v6 still tells the coprocessor
# the BSSID before authentication. Apply that file after the component manager
# has fetched 0.3.3.
set(_extconn_src "${CMAKE_SOURCE_DIR}/components/esp-extconn-idf6/trans_wifi.c")
set(_extconn_dst "${CMAKE_SOURCE_DIR}/managed_components/espressif__esp-extconn/src/trans_wifi.c")
if(EXISTS "${_extconn_dst}")
    execute_process(COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_extconn_src}" "${_extconn_dst}"
                    RESULT_VARIABLE _extconn_copy)
    if(NOT _extconn_copy EQUAL 0)
        message(FATAL_ERROR "failed to install the esp-extconn join fix")
    endif()
endif()
