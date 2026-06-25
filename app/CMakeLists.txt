cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(codec_ra8p1_evk)

include(${ZEPHYR_BASE}/samples/subsys/usb/common/common.cmake)

# The codec/I2S clock is free-running, so USB OUT uses explicit feedback.
target_sources(app PRIVATE src/main.c src/feedback.c src/debug_trace.c)
