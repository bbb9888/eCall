cmake_minimum_required(VERSION 3.16.5)
project(HelloworldExample CXX)

find_package(vsomeip3 REQUIRED)

# Absolute path to the repository root: vsomeip-codegenerator
get_filename_component(VSOMEIP_CODEGENERATOR_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

list(APPEND CMAKE_MODULE_PATH "${VSOMEIP_CODEGENERATOR_ROOT}/cmake")
include(SomeipCodegen)

build_shared_someipgenlib()

someip_generate(
    FIDL       ${CMAKE_SOURCE_DIR}/fidl/helloworld.fidl
    PROTO      ${CMAKE_SOURCE_DIR}/fidl/helloworld.proto
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/generated_helloworld
    TARGET     both
)

# ── User executables ─────────────────────────────────────────────────────────
# Include dirs are propagated automatically via target_link_libraries PUBLIC.
# No need to list generated_can, generated_diag etc. manually.

add_executable(myhelloworld_server ${CMAKE_SOURCE_DIR}/src/server_main.cpp)
target_link_libraries(myhelloworld_server PRIVATE HelloworldStub)
add_dependencies(myhelloworld_server someipGenHelloworld)

add_executable(myhelloworld_client ${CMAKE_SOURCE_DIR}/src/client_main.cpp)
target_link_libraries(myhelloworld_client PRIVATE HelloworldProxy)
add_dependencies(myhelloworld_client someipGenHelloworld)

