cmake_minimum_required(VERSION 3.16.5)
project(DatatypeExample CXX)

# Absolute path to the repository root: vsomeip-codegenerator
get_filename_component(VSOMEIP_CODEGENERATOR_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

list(APPEND CMAKE_MODULE_PATH "${VSOMEIP_CODEGENERATOR_ROOT}/cmake")
include(SomeipCodegen)

build_static_someipgenlib()

someip_generate(
    FIDL       ${CMAKE_SOURCE_DIR}/fidl/datatypeexample.fidl
    PROTO      ${CMAKE_SOURCE_DIR}/fidl/datatypeexample.proto
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/generated_datatypeexample
    TARGET     both
)

add_executable(mydatatypeexample_server ${CMAKE_SOURCE_DIR}/src/server_main.cpp)
target_link_libraries(mydatatypeexample_server PRIVATE DatatypeexampleStub)
add_dependencies(mydatatypeexample_server someipGenDatatypeexample)

add_executable(mydatatypeexample_client ${CMAKE_SOURCE_DIR}/src/client_main.cpp)
target_link_libraries(mydatatypeexample_client PRIVATE DatatypeexampleProxy)
add_dependencies(mydatatypeexample_client someipGenDatatypeexample)

