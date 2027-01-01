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

include("../../MIDDLEWARE/ASN1SCC/asn1scc.cmake")

asn1scc_generate_c(app
        ../_asn1/_systems.asn1
        ../_asn1/adcs.asn1
        EXTRA_OPTS --slim -sm
)
