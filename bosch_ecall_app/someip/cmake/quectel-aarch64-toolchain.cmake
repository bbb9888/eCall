set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

if(NOT QL_SDK_ROOT AND DEFINED ENV{QL_SDK_ROOT})
    set(QL_SDK_ROOT "$ENV{QL_SDK_ROOT}")
endif()
if(NOT QL_TOOLCHAIN_BIN AND DEFINED ENV{QL_TOOLCHAIN_BIN})
    set(QL_TOOLCHAIN_BIN "$ENV{QL_TOOLCHAIN_BIN}")
endif()
if(NOT QL_TARGET_OVERLAY AND DEFINED ENV{QL_TARGET_OVERLAY})
    set(QL_TARGET_OVERLAY "$ENV{QL_TARGET_OVERLAY}")
endif()

if(NOT QL_SDK_ROOT)
    message(FATAL_ERROR "Set QL_SDK_ROOT to the Quectel SDK root containing ql-sysroots-pvm")
endif()
if(NOT QL_TOOLCHAIN_BIN)
    message(FATAL_ERROR "Set QL_TOOLCHAIN_BIN to the directory containing aarch64-oe-linux-gcc/g++")
endif()

get_filename_component(QL_SDK_ROOT "${QL_SDK_ROOT}" ABSOLUTE)
get_filename_component(QL_TOOLCHAIN_BIN "${QL_TOOLCHAIN_BIN}" ABSOLUTE)
set(QL_SYSROOT "${QL_SDK_ROOT}/ql-sysroots-pvm")
set(_ql_cross_prefix "${QL_TOOLCHAIN_BIN}/aarch64-oe-linux")

if(NOT EXISTS "${QL_SYSROOT}/usr/include")
    message(FATAL_ERROR "Invalid Quectel sysroot: ${QL_SYSROOT}")
endif()
if(NOT EXISTS "${_ql_cross_prefix}-gcc" OR NOT EXISTS "${_ql_cross_prefix}-g++")
    message(FATAL_ERROR "Quectel cross compiler not found under ${QL_TOOLCHAIN_BIN}")
endif()

execute_process(
    COMMAND "${_ql_cross_prefix}-g++" -dumpfullversion -dumpversion
    RESULT_VARIABLE _ql_version_result
    OUTPUT_VARIABLE _ql_gcc_version
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(NOT _ql_version_result STREQUAL "0" OR
   NOT _ql_gcc_version MATCHES "^11\\.4(\\.[0-9]+)?$")
    message(FATAL_ERROR
        "Expected Quectel GCC 11.4.x, got '${_ql_gcc_version}' from ${_ql_cross_prefix}-g++")
endif()

set(CMAKE_SYSROOT "${QL_SYSROOT}")
set(CMAKE_C_COMPILER "${_ql_cross_prefix}-gcc")
set(CMAKE_CXX_COMPILER "${_ql_cross_prefix}-g++")
set(CMAKE_AR "${_ql_cross_prefix}-ar")
set(CMAKE_RANLIB "${_ql_cross_prefix}-ranlib")
set(CMAKE_STRIP "${_ql_cross_prefix}-strip")

# Do not execute target binaries during configure checks.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES
    QL_SDK_ROOT
    QL_TOOLCHAIN_BIN
    QL_TARGET_OVERLAY
)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(_ql_find_roots "${QL_SYSROOT}")
if(QL_TARGET_OVERLAY)
    get_filename_component(QL_TARGET_OVERLAY "${QL_TARGET_OVERLAY}" ABSOLUTE)
    list(PREPEND _ql_find_roots "${QL_TARGET_OVERLAY}")
    list(PREPEND CMAKE_PREFIX_PATH "${QL_TARGET_OVERLAY}/usr")
endif()
set(CMAKE_FIND_ROOT_PATH "${_ql_find_roots}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# Keep pkg-config from resolving host libraries during cross compilation.
set(_ql_pkgconfig_dirs "${QL_SYSROOT}/usr/lib/pkgconfig:${QL_SYSROOT}/usr/share/pkgconfig:${QL_SYSROOT}/lib/pkgconfig")
set(_ql_pkgconfig_sysroot "${QL_SYSROOT}")
if(QL_TARGET_OVERLAY)
    set(_ql_pkgconfig_dirs "${QL_TARGET_OVERLAY}/usr/lib/pkgconfig:${_ql_pkgconfig_dirs}")
    # The generated application uses vsomeip3.pc from this overlay. Its
    # prefix is /usr, so pkg-config must relocate it against the overlay,
    # rather than silently returning the SDK's /usr/lib.
    set(_ql_pkgconfig_sysroot "${QL_TARGET_OVERLAY}")
endif()
set(ENV{PKG_CONFIG_SYSROOT_DIR} "${_ql_pkgconfig_sysroot}")
set(ENV{PKG_CONFIG_LIBDIR} "${_ql_pkgconfig_dirs}")
set(ENV{PKG_CONFIG_PATH} "")

# Prefer the Boost 1.76 package already supplied by the target sysroot.
set(Boost_NO_SYSTEM_PATHS ON CACHE BOOL "" FORCE)
set(Boost_USE_STATIC_LIBS OFF CACHE BOOL "" FORCE)
set(BOOST_ROOT "${QL_SYSROOT}/usr" CACHE PATH "" FORCE)
set(BOOST_INCLUDEDIR "${QL_SYSROOT}/usr/include" CACHE PATH "" FORCE)
set(BOOST_LIBRARYDIR "${QL_SYSROOT}/usr/lib" CACHE PATH "" FORCE)
set(Boost_DIR "${QL_SYSROOT}/usr/lib/cmake/Boost-1.76.0" CACHE PATH "" FORCE)

# Match the hardening policy in the imported Quectel sdk.mk.
set(_ql_compile_flags "-mbranch-protection=standard -fstack-protector-strong -D_FORTIFY_SOURCE=2 -Wa,--noexecstack -Wformat -Wformat-security -Werror=format-security")
set(_ql_link_flags "-Wl,-O1 -Wl,--hash-style=gnu -Wl,--as-needed -Wl,-z,relro,-z,now,-z,noexecstack")
set(CMAKE_C_FLAGS_INIT "${_ql_compile_flags}")
set(CMAKE_CXX_FLAGS_INIT "${_ql_compile_flags}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_ql_link_flags}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_ql_link_flags}")

unset(_ql_compile_flags)
unset(_ql_cross_prefix)
unset(_ql_find_roots)
unset(_ql_link_flags)
unset(_ql_pkgconfig_dirs)
unset(_ql_pkgconfig_sysroot)
unset(_ql_gcc_version)
unset(_ql_version_result)
