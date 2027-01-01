cmake_minimum_required(VERSION 3.20.0)

include("../../settings.cmake")

find_package(Zephyr)
project(ADCS)

target_sources(app
        PRIVATE FILE_SET HEADERS BASE_DIRS include FILES
        include/adcs.h

        PRIVATE
        src/main.c
        src/reaction_wheel.c
        src/sun_sensor.c
)

