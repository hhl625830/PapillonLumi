cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Firmware version (semantic). Single source of truth for the on-device
# version the mini program reads over BLE (FIRMWARE_INFO) and for OTA
# anti-rollback. Bump on every release. See docs/PLAN/OTA_*.md.
set(PROJECT_VER "1.0.0")

project(papillon_nest)
