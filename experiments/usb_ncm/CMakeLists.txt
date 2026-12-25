cmake_minimum_required(VERSION 3.16)
set(IDF_TARGET "esp32s3" CACHE STRING "Target chip")
set(EXTRA_COMPONENT_DIRS
    "../../firmware/components/http_server"
    "../../firmware/components/stream_manager"
    "../../firmware/components/awdl_research"
    "../../firmware/components/airdrop_protocol"
    "../../firmware/components/ble_manager"
    "../../firmware/components/wifi_manager")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(s3_bridge_usb_ncm)
