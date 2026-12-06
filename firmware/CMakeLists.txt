cmake_minimum_required(VERSION 3.16)

# OneS TV: a RooTV-style player for the AlphaPi One S (ESP32-S2R2, 8 MB flash,
# 2 MB PSRAM, 160x128 ST7789-class panel, N32 audio coprocessor on UART1).
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(ones_tv)
