cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(codec_ra8p1_evk)

include(${ZEPHYR_BASE}/samples/subsys/usb/common/common.cmake)

# The verified 48 kHz clock chain is fixed-rate, so UAC2 feedback is unused.
target_sources(app PRIVATE src/main.c src/feedback_dummy.c)
