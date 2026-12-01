cmake_minimum_required(VERSION 3.16.5)
project(MultiServiceExample CXX)
set(CMAKE_CXX_STANDARD 17)

# ── Locate the code generator module ────────────────────────────────────────
get_filename_component(VSOMEIP_CODEGENERATOR_ROOT
    "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

list(APPEND CMAKE_MODULE_PATH "${VSOMEIP_CODEGENERATOR_ROOT}/cmake")
include(SomeipCodegen)

# Generate for shared library
build_shared_someipgenlib()

## Generate for static library
##build_static_someipgenlib()


someip_generate(
    FIDL       ${CMAKE_SOURCE_DIR}/fidl/can/can.fidl
    PROTO      ${CMAKE_SOURCE_DIR}/fidl/can/can.proto
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/generated_can
    TARGET     both
)

someip_generate(
    FIDL       ${CMAKE_SOURCE_DIR}/fidl/diag/diag.fidl
    PROTO      ${CMAKE_SOURCE_DIR}/fidl/diag/diag.proto
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/generated_diag
    TARGET     both
)

#build_shared_someipgenlib()
# Produces:  DiagStub  (libDiagServiceStub.so)
#            DiagProxy (libDiagServiceProxy.so)

# Compile with shared library
add_executable(my_server src/server_main.cpp)
target_link_libraries(my_server PRIVATE
    CanStub
    DiagStub
)
add_dependencies(my_server
    someipGenCan
    someipGenDiag
)

add_executable(my_client src/client_main.cpp)
target_link_libraries(my_client PRIVATE
    CanProxy
    DiagProxy
)
add_dependencies(my_client
    someipGenCan
    someipGenDiag
)


## Compile with static library
#add_executable(my_server ${CMAKE_SOURCE_DIR}/src/server_main.cpp)
#target_link_libraries(my_server PRIVATE CanStub DiagStub)
#add_dependencies(my_server someipGenCan someipGenDiag)
#
#add_executable(my_client ${CMAKE_SOURCE_DIR}/src/client_main.cpp)
#target_link_libraries(my_client PRIVATE CanProxy DiagProxy)
#add_dependencies(my_client someipGenCan someipGenDiag)