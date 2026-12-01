cmake_minimum_required(VERSION 3.17)
project(BoschECallHostTests LANGUAGES C)

enable_testing()

add_executable(
    msd_encoder_tests
    test_msd_encoder.c
    ../src/msd_defines.c)
target_include_directories(
    msd_encoder_tests
    PRIVATE
    ../include)
target_compile_features(msd_encoder_tests PRIVATE c_std_11)

if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(
        msd_encoder_tests
        PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wsign-conversion
        -Wshadow
        -Wformat=2
        -Werror)
endif()

add_test(NAME msd_encoder_tests COMMAND msd_encoder_tests)

# This target uses SDK type declarations with a fake modem; no Quectel binary
# is loaded and no phone call can be made. Copy only vendor headers so a Linux
# sysroot never replaces the host C runtime headers on Windows.
set(QL_SDK_ROOT "$ENV{QL_SDK_ROOT}" CACHE PATH "SDK containing ql-sysroots-pvm")
if(NOT QL_SDK_ROOT)
    file(GLOB _sdk_candidates "${CMAKE_CURRENT_LIST_DIR}/../../ql-ol-*/ql-ol-*")
    foreach(_candidate IN LISTS _sdk_candidates)
        if(EXISTS "${_candidate}/ql-sysroots-pvm/usr/include/ql-sdk/ql_voice.h")
            set(QL_SDK_ROOT "${_candidate}")
            break()
        endif()
    endforeach()
endif()
option(ECALL_TEST_CORE "Build eCall lifecycle tests with SDK headers and a fake modem" ON)
if(ECALL_TEST_CORE)
    if(NOT EXISTS "${QL_SDK_ROOT}/ql-sysroots-pvm/usr/include/ql-sdk/ql_voice.h")
        message(FATAL_ERROR "Set QL_SDK_ROOT, or use -DECALL_TEST_CORE=OFF for encoder-only tests")
    endif()
    file(COPY "${QL_SDK_ROOT}/ql-sysroots-pvm/usr/include/ql-sdk"
              "${QL_SDK_ROOT}/ql-sysroots-pvm/usr/include/ql-location"
         DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/vendor-headers")
    find_package(Threads REQUIRED)
    add_executable(ecall_core_tests test_ecall_core.c ../src/msd_defines.c)
    target_include_directories(ecall_core_tests PRIVATE ../include)
    target_include_directories(ecall_core_tests SYSTEM PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/vendor-headers"
        "${CMAKE_CURRENT_BINARY_DIR}/vendor-headers/ql-sdk")
    target_compile_features(ecall_core_tests PRIVATE c_std_11)
    target_link_libraries(ecall_core_tests PRIVATE Threads::Threads)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(ecall_core_tests PRIVATE -Wall -Wextra -Werror -UNDEBUG)
        target_compile_options(msd_encoder_tests PRIVATE -UNDEBUG)
    endif()
    add_test(NAME ecall_core_tests COMMAND ecall_core_tests)
    set_tests_properties(ecall_core_tests PROPERTIES TIMEOUT 30)
endif()
