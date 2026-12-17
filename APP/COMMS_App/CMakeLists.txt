cmake_minimum_required(VERSION 3.20.0)

include("../../settings.cmake")

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(COMMS)

target_sources(app
        PRIVATE FILE_SET HEADERS BASE_DIRS include FILES
        include/main.h
        include/client.h
        include/server.h

        PRIVATE
        src/client.c
        src/server.c
        src/main.c
)

