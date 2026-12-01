cmake_minimum_required(VERSION 3.16.5)
project(HelloworldExample CXX)

find_package(vsomeip3 REQUIRED)

# Absolute path to the repository root: vsomeip-codegenerator
get_filename_component(VSOMEIP_CODEGENERATOR_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
list(APPEND CMAKE_MODULE_PATH "${VSOMEIP_CODEGENERATOR_ROOT}/cmake")
include(SomeipCodegen)

build_shared_someipgenlib()

someip_generate(
    FIDL       ${CMAKE_SOURCE_DIR}/fidl/diagnosticMultiService.fidl
    PROTO      ${CMAKE_SOURCE_DIR}/fidl/diagnosticMultiService.proto
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/src_gen
    TARGET     both
)

# ── User executables ─────────────────────────────────────────────────────────
# Include dirs are propagated automatically via target_link_libraries PUBLIC.
# No need to list generated_can, generated_diag etc. manually.

add_executable(serverapp ${CMAKE_SOURCE_DIR}/src/server_app.cpp)
target_link_libraries(serverapp PRIVATE DiagnosticMultiServiceStub)
add_dependencies(serverapp someipGenDiagnosticMultiService)

add_executable(clientapp ${CMAKE_SOURCE_DIR}/src/client_app.cpp)
target_link_libraries(clientapp PRIVATE DiagnosticMultiServiceProxy)
add_dependencies(clientapp someipGenDiagnosticMultiService)
