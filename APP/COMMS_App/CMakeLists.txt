cmake_minimum_required(VERSION 3.20.0)

include("../../settings.cmake")

find_package(Zephyr)
project(COMMS)

option(COMMS_MOCK_SERVER "Use mock server instead of libcsp server.c" OFF)

target_sources(app
        PRIVATE FILE_SET HEADERS BASE_DIRS include FILES
        include/main.h
        include/test_client.h
        include/server.h
        include/comms_control.h
        include/comms_sink.h
        include/comms_store.h
        include/csp_kiss_uart.h

        PRIVATE
        src/main.c
        src/comms_control.c
        src/comms_store_ram.c
        src/comms_sink.c
        src/csp_kiss_uart.c
        ../../MIDDLEWARE/UART/uart_transport.c
)

if(COMMS_MOCK_SERVER)
        target_sources(app PRIVATE src/server_mock.c)
else()
        target_sources(app PRIVATE
                src/test_client.c
                src/server.c
        )
endif()

include("../../MIDDLEWARE/ASN1SCC/asn1scc.cmake")

asn1scc_generate_c(app
        ../_asn1/_systems.asn1
        ../_asn1/bms.asn1
        ../_asn1/pds.asn1
        ../_asn1/comms.asn1
        EXTRA_OPTS --slim -sm
)

target_include_directories(app PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../../MIDDLEWARE/UART/include
)
