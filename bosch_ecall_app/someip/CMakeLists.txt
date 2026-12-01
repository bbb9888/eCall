cmake_minimum_required(VERSION 3.16.5)
project(BoschECallSomeIp LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)
set(SOMEIP_PROTO_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/interfaces")
add_subdirectory(generated)

option(ECALL_BUILD_NAD_SERVER "Build the real server with Quectel modem libraries" ON)
if(ECALL_BUILD_NAD_SERVER)
find_library(QL_SDK_LIBRARY NAMES ql_sdk)
find_library(QL_LOCATION_LIBRARY NAMES ql_location)
if(NOT QL_SDK_LIBRARY)
    message(FATAL_ERROR "Quectel ql_sdk library was not found in the target sysroot")
endif()
if(NOT QL_LOCATION_LIBRARY)
    message(FATAL_ERROR "Quectel ql_location library was not found in the target sysroot")
endif()

add_library(ECallCore STATIC
    ../src/main.c
    ../src/msd_defines.c
)
target_compile_definitions(ECallCore PRIVATE ECALL_CORE_LIBRARY_ONLY=1)
target_include_directories(ECallCore
    PUBLIC
        ../include
    PRIVATE
        ${CMAKE_SYSROOT}/usr/include/ql-sdk
        ${CMAKE_SYSROOT}/usr/include/ql-location
)
target_link_libraries(ECallCore PUBLIC
    ${QL_SDK_LIBRARY}
    ${QL_LOCATION_LIBRARY}
    Threads::Threads
)

add_executable(bosch_ecall_someip_server
    adapter/ECallSomeIpService.cpp
    adapter/ecall_server_main.cpp
)
target_include_directories(bosch_ecall_someip_server PRIVATE
    adapter
    ../include
)
target_link_libraries(bosch_ecall_someip_server PRIVATE
    ECallServer
    ECallCore
    Threads::Threads
)
endif()

add_executable(ecall_someip_smoke_server
    smoke/ecall_smoke_server.cpp
)
target_link_libraries(ecall_someip_smoke_server PRIVATE
    ECallServer
    Threads::Threads
)

add_executable(ecall_someip_smoke_client
    smoke/ecall_smoke_client.cpp
)
target_link_libraries(ecall_someip_smoke_client PRIVATE
    ECallClient
    Threads::Threads
)

add_executable(ecall_someip_manual_test_client
    manual/ecall_manual_test_client.cpp
)
target_link_libraries(ecall_someip_manual_test_client PRIVATE
    ECallClient
    Threads::Threads
)

include(CTest)
if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME someip_transport_smoke
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/run_smoke.py
            --server $<TARGET_FILE:ecall_someip_smoke_server>
            --client $<TARGET_FILE:ecall_someip_smoke_client>
            --config ${CMAKE_CURRENT_SOURCE_DIR}/config/vsomeip-local.json)
    set_tests_properties(someip_transport_smoke PROPERTIES TIMEOUT 45 RUN_SERIAL TRUE)
endif()

install(TARGETS ecall_someip_manual_test_client ecall_someip_smoke_client
        ecall_someip_smoke_server RUNTIME DESTINATION bin)
if(ECALL_BUILD_NAD_SERVER)
    install(TARGETS bosch_ecall_someip_server RUNTIME DESTINATION bin)
endif()
install(DIRECTORY config/ DESTINATION share/bosch-ecall/config)
