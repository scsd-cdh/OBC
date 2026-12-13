# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.28.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(freyr_server)

target_sources(app PRIVATE
        src/client.c
        src/server.c
        src/main.c
)