# SomeipCodegen.cmake
#
# Provides the someip_generate() CMake function.
#
# For every someip_generate() call, server/client libraries are created.
#
# Build mode is global and selected once per project:
#   build_shared_someipgenlib()  # default
#   build_static_someipgenlib()
#
# Target names are always the same:
#   <Stem>Stub / <Stem>Proxy
#
# ── Usage ────────────────────────────────────────────────────────────────────
#
#   get_filename_component(CODEGEN_ROOT "${CMAKE_CURRENT_LIST_DIR}/../someip-codegen" ABSOLUTE)
#   list(APPEND CMAKE_MODULE_PATH "${CODEGEN_ROOT}/cmake")
#   include(SomeipCodegen)
#
#   someip_generate(
#       FIDL       ${CMAKE_SOURCE_DIR}/fidl/can/can.fidl
#       PROTO      ${CMAKE_SOURCE_DIR}/fidl/can/can.proto
#       OUTPUT_DIR ${CMAKE_BINARY_DIR}/generated_can
#       TARGET     both          # server | client | both  (default: both)
#   )
#
#   someip_generate(
#       FIDL       ${CMAKE_SOURCE_DIR}/fidl/diag/diag.fidl
#       PROTO      ${CMAKE_SOURCE_DIR}/fidl/diag/diag.proto
#       OUTPUT_DIR ${CMAKE_BINARY_DIR}/generated_diag
#       TARGET     both
#   )
#
#   # Link executables against the per-service shared libs.
#   # Include directories are propagated automatically via PUBLIC target properties.
#   add_executable(my_server src/server_main.cpp)
#   target_link_libraries(my_server PRIVATE CanStub DiagStub)
#   add_dependencies(my_server someip_gen_can someip_gen_diag)
#
#   add_executable(my_client src/client_main.cpp)
#   target_link_libraries(my_client PRIVATE CanProxy DiagProxy)
#   add_dependencies(my_client someip_gen_can someip_gen_diag)
#
# ── Target naming convention ─────────────────────────────────────────────────
#
#   FIDL stem    CMake target    Output file
#   ─────────    ────────────    ───────────────────────────
#   can          CanStub         libCanServiceStub.so
#                CanProxy        libCanServiceProxy.so
#   diag         DiagStub        libDiagServiceStub.so
#                DiagProxy       libDiagServiceProxy.so
#   helloworld   HelloworldStub  libHelloworldServiceStub.so
#                HelloworldProxy libHelloworldServiceProxy.so
#
# ── Incremental regeneration ──────────────────────────────────────────────────
#
#   Code is generated at CMake configure time (cmake -B build) if not already
#   present. A build-time custom command also re-runs the generator whenever
#   the .fidl or .proto file changes, so `make` is sufficient for day-to-day
#   development — no manual cmake re-run needed.
# ─────────────────────────────────────────────────────────────────────────────

# ---------------------------------------------------------------------------
# Locate someip-gen executable
# ---------------------------------------------------------------------------
get_filename_component(SOMEIP_CODEGEN_MODULE_DIR "${CMAKE_CURRENT_LIST_FILE}" DIRECTORY)

find_program(SOMEIP_GEN_EXECUTABLE someip-gen
    HINTS ENV PATH
    DOC "Path to the someip-gen Python CLI tool"
)

if(NOT SOMEIP_GEN_EXECUTABLE)
    message(WARNING
        "someip-gen not found in PATH. "
        "Activate the venv first:  source .venv/bin/activate\n"
        "Or install globally:      pip install -e <repo>")
endif()

# ---------------------------------------------------------------------------
# Select global library mode (default: SHARED)
# ---------------------------------------------------------------------------
set_property(GLOBAL PROPERTY SOMEIP_GEN_LIB_KIND "SHARED")

function(build_shared_someipgenlib)
    set_property(GLOBAL PROPERTY SOMEIP_GEN_LIB_KIND "SHARED")
endfunction()

function(build_static_someipgenlib)
    set_property(GLOBAL PROPERTY SOMEIP_GEN_LIB_KIND "STATIC")
endfunction()

# ---------------------------------------------------------------------------
# Internal helper — capitalise the first letter of a string
# ---------------------------------------------------------------------------
function(_someip_capitalise INPUT OUTPUT_VAR)
    string(SUBSTRING "${INPUT}" 0 1 _FIRST)
    string(TOUPPER "${_FIRST}" _FIRST_UP)
    string(LENGTH "${INPUT}" _LEN)
    math(EXPR _REST_LEN "${_LEN} - 1")
    string(SUBSTRING "${INPUT}" 1 ${_REST_LEN} _REST)
    set(${OUTPUT_VAR} "${_FIRST_UP}${_REST}" PARENT_SCOPE)
endfunction()

# ---------------------------------------------------------------------------
# someip_generate
#
# Arguments
# ---------
#   FIDL            path     required — path to the .fidl file
#   PROTO           path     optional — path to .proto; auto-resolved from FIDL import
#   OUTPUT_DIR      path     optional — output directory; default: build/generated_<stem>
#   TARGET          string   optional — server | client | both (default: both)
#   LIB_TYPE        string   optional — deprecated; use build_static_someipgenlib()
#                                     or build_shared_someipgenlib()
#   PROTOC          path     optional — protoc binary (default: protoc in PATH)
#   DEFAULT_TIMEOUT integer  optional — default sync timeout in ms (default: 5000)
#
# Created targets (per call)
# --------------------------
#   someipGen<Stem>      — custom target; rebuild when .fidl/.proto changes
#   <Stem>Stub / Proxy   — generated library targets
# ---------------------------------------------------------------------------
function(someip_generate)
    cmake_parse_arguments(ARG
        ""
        "FIDL;PROTO;OUTPUT_DIR;TARGET;LIB_TYPE;PROTOC;DEFAULT_TIMEOUT"
        ""
        ${ARGN}
    )

    # ── Validate ────────────────────────────────────────────────────────────
    if(NOT ARG_FIDL)
        message(FATAL_ERROR "someip_generate: FIDL argument is required")
    endif()

    # ── Derive names ────────────────────────────────────────────────────────
    get_filename_component(FIDL_STEM "${ARG_FIDL}" NAME_WE)
    _someip_capitalise("${FIDL_STEM}" SERVICE_NAME)   # e.g. can → Can

    if(NOT ARG_OUTPUT_DIR)
        set(ARG_OUTPUT_DIR "${CMAKE_BINARY_DIR}/generated_${FIDL_STEM}")
    endif()

    if(NOT ARG_TARGET)
        set(ARG_TARGET "both")
    endif()

    get_property(_SOMEIP_LIB_KIND GLOBAL PROPERTY SOMEIP_GEN_LIB_KIND)
    if(NOT _SOMEIP_LIB_KIND)
        set(_SOMEIP_LIB_KIND "SHARED")
    endif()

    set(GEN_TARGET_NAME "someipGen${SERVICE_NAME}")
    if(NOT ARG_TARGET STREQUAL "both")
        set(GEN_TARGET_NAME "${GEN_TARGET_NAME}${ARG_TARGET}")
    endif()
    #set(LEGACY_GEN_TARGET_NAME "someip_gen_${FIDL_STEM}")

    #added unique generic proto/stub names to avoid conflicts when multiple services are generated in the same project
    set(_GENERIC_PROTO_STEM "${FIDL_STEM}_generic")
    set(_GENERIC_PROTO_IN_OUTPUT "${ARG_OUTPUT_DIR}/generic/${_GENERIC_PROTO_STEM}.proto")
    set(_GENERIC_PBCC_FILE "${ARG_OUTPUT_DIR}/proto/${_GENERIC_PROTO_STEM}.pb.cc")

    get_filename_component(_SOMEIP_GEN_ROOT "${SOMEIP_CODEGEN_MODULE_DIR}/.." ABSOLUTE)
    set(_BUNDLED_GENERIC_FIDL "${_SOMEIP_GEN_ROOT}/someip_gen/generic/generic.fidl")
    set(_BUNDLED_GENERIC_PROTO "${_SOMEIP_GEN_ROOT}/someip_gen/generic/generic.proto")

    # ── Build someip-gen CLI command ─────────────────────────────────────────
    set(GEN_CMD
        "${SOMEIP_GEN_EXECUTABLE}"
        "--fidl"       "${ARG_FIDL}"
        "--output"     "${ARG_OUTPUT_DIR}"
        "--target"     "${ARG_TARGET}"
        "--skip-protoc"            # protoc is run separately below
    )
    if(ARG_PROTO)
        list(APPEND GEN_CMD "--proto" "${ARG_PROTO}")
    endif()
    if(ARG_DEFAULT_TIMEOUT)
        list(APPEND GEN_CMD "--default-timeout" "${ARG_DEFAULT_TIMEOUT}")
    endif()

    # ── Locate protoc ────────────────────────────────────────────────────────
    if(ARG_PROTO)
        if(ARG_PROTOC)
            set(_PROTOC_BIN "${ARG_PROTOC}")
        else()
            find_program(_PROTOC_BIN protoc DOC "protoc compiler")
        endif()

        if(_PROTOC_BIN)
            get_filename_component(_PROTO_DIR "${ARG_PROTO}" DIRECTORY)
            set(PROTOC_CMD_USER
                "${_PROTOC_BIN}"
                "--proto_path=${_PROTO_DIR}"
                "--cpp_out=${ARG_OUTPUT_DIR}/proto"
                "${ARG_PROTO}"
            )
            set(PROTOC_CMD_GENERIC
                "${_PROTOC_BIN}"
                "--proto_path=${ARG_OUTPUT_DIR}/generic"
                "--cpp_out=${ARG_OUTPUT_DIR}/proto"
                "${_GENERIC_PROTO_IN_OUTPUT}"
            )
        else()
            message(WARNING
                "someip_generate: protoc not found for ${FIDL_STEM}. "
                "Install protobuf-compiler or pass PROTOC=/path/to/protoc. "
                "Skipping protoc step.")
        endif()
    endif()

    # ── Stamp file — tracks whether sources are up to date ──────────────────
    set(STAMP_FILE "${ARG_OUTPUT_DIR}/.someip_gen_stamp_${FIDL_STEM}")

    # ── Configure-time generation (first cmake -B build) ────────────────────
    if(NOT EXISTS "${STAMP_FILE}")
        message(STATUS
            "someip_generate: generating code for ${FIDL_STEM} → ${ARG_OUTPUT_DIR}")

        execute_process(
            COMMAND ${CMAKE_COMMAND} -E make_directory "${ARG_OUTPUT_DIR}"
        )

        execute_process(
            COMMAND ${GEN_CMD}
            RESULT_VARIABLE _GEN_RC
            OUTPUT_VARIABLE _GEN_OUT
            ERROR_VARIABLE  _GEN_ERR
        )
        if(NOT _GEN_RC EQUAL 0)
            message(FATAL_ERROR
                "someip-gen failed for '${FIDL_STEM}' (exit ${_GEN_RC}):\n"
                "${_GEN_ERR}\n${_GEN_OUT}")
        endif()

        execute_process(
            COMMAND ${CMAKE_COMMAND} -E touch "${STAMP_FILE}"
        )
    endif()

    # ── Run protoc if .pb.cc is missing (independent of stamp) ──────────────
    if(ARG_PROTO AND _PROTOC_BIN)
        get_filename_component(_PROTO_STEM_CHECK "${ARG_PROTO}" NAME_WE)
        set(_USER_PBCC_FILE "${ARG_OUTPUT_DIR}/proto/${_PROTO_STEM_CHECK}.pb.cc")
        if(NOT EXISTS "${_USER_PBCC_FILE}" OR NOT EXISTS "${_GENERIC_PBCC_FILE}")
            message(STATUS
                "someip_generate: running protoc for ${FIDL_STEM} (user + generic) …")
            execute_process(
                COMMAND ${CMAKE_COMMAND} -E make_directory "${ARG_OUTPUT_DIR}/proto"
            )
            execute_process(
                COMMAND ${CMAKE_COMMAND} -E make_directory "${ARG_OUTPUT_DIR}/generic"
            )
            execute_process(
                COMMAND ${PROTOC_CMD_USER}
                RESULT_VARIABLE _PROTOC_USER_RC
                ERROR_VARIABLE  _PROTOC_USER_ERR
            )
            if(NOT _PROTOC_USER_RC EQUAL 0)
                message(FATAL_ERROR
                    "protoc failed for '${FIDL_STEM}' user proto (exit ${_PROTOC_USER_RC}):\n"
                    "${_PROTOC_USER_ERR}")
            endif()

            execute_process(
                COMMAND ${PROTOC_CMD_GENERIC}
                RESULT_VARIABLE _PROTOC_GENERIC_RC
                ERROR_VARIABLE  _PROTOC_GENERIC_ERR
            )
            if(NOT _PROTOC_GENERIC_RC EQUAL 0)
                message(FATAL_ERROR
                    "protoc failed for '${FIDL_STEM}' bundled generic proto (exit ${_PROTOC_GENERIC_RC}):\n"
                    "${_PROTOC_GENERIC_ERR}")
            endif()
        endif()
    endif()

    # ── Build-time rule — re-run when .fidl or .proto changes ───────────────
    set(_DEPENDS "${ARG_FIDL}")
    if(ARG_PROTO)
        list(APPEND _DEPENDS "${ARG_PROTO}")
    endif()
    if(EXISTS "${_BUNDLED_GENERIC_FIDL}")
        list(APPEND _DEPENDS "${_BUNDLED_GENERIC_FIDL}")
    endif()
    if(EXISTS "${_BUNDLED_GENERIC_PROTO}")
        list(APPEND _DEPENDS "${_BUNDLED_GENERIC_PROTO}")
    endif()

    if(ARG_PROTO AND _PROTOC_BIN)
        set(_PROTOC_CUSTOM_CMD
            COMMAND ${PROTOC_CMD_USER}
            COMMAND ${PROTOC_CMD_GENERIC}
        )
    else()
        set(_PROTOC_CUSTOM_CMD "")
    endif()

    add_custom_command(
        OUTPUT  "${STAMP_FILE}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${ARG_OUTPUT_DIR}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${ARG_OUTPUT_DIR}/proto"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${ARG_OUTPUT_DIR}/generic"
        COMMAND ${GEN_CMD}
        ${_PROTOC_CUSTOM_CMD}
        COMMAND ${CMAKE_COMMAND} -E touch "${STAMP_FILE}"
        DEPENDS ${_DEPENDS}
        COMMENT "someip-gen: regenerating SOME/IP code for ${FIDL_STEM}"
        VERBATIM
    )

    add_custom_target(${GEN_TARGET_NAME} ALL
        DEPENDS "${STAMP_FILE}"
    )

    #if(NOT TARGET ${LEGACY_GEN_TARGET_NAME})
    #    add_custom_target(${LEGACY_GEN_TARGET_NAME}
    #        DEPENDS ${GEN_TARGET_NAME}
    #    )
    #endif()

    # ── Resolve runtime dependencies (vsomeip3, protobuf) ───────────────────
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(VSOMEIP3 QUIET vsomeip3)
    endif()
    find_package(Protobuf QUIET)

    # ── Discover generated source file paths ────────────────────────────────
    file(GLOB _STUB_SRCS "${ARG_OUTPUT_DIR}/stub/*ServiceStub.cpp")
    file(GLOB _PROXY_SRCS "${ARG_OUTPUT_DIR}/proxy/*ServiceProxy.cpp")

    if((ARG_TARGET STREQUAL "server" OR ARG_TARGET STREQUAL "both") AND NOT _STUB_SRCS)
        message(FATAL_ERROR
            "someip_generate: no generated stub source found in ${ARG_OUTPUT_DIR}/stub")
    endif()

    if((ARG_TARGET STREQUAL "client" OR ARG_TARGET STREQUAL "both") AND NOT _PROXY_SRCS)
        message(FATAL_ERROR
            "someip_generate: no generated proxy source found in ${ARG_OUTPUT_DIR}/proxy")
    endif()

    if(ARG_PROTO)
        get_filename_component(_PROTO_STEM "${ARG_PROTO}" NAME_WE)
        list(APPEND _STUB_SRCS  "${ARG_OUTPUT_DIR}/proto/${_PROTO_STEM}.pb.cc")
        list(APPEND _PROXY_SRCS "${ARG_OUTPUT_DIR}/proto/${_PROTO_STEM}.pb.cc")
        list(APPEND _STUB_SRCS  "${_GENERIC_PBCC_FILE}")
        list(APPEND _PROXY_SRCS "${_GENERIC_PBCC_FILE}")
    endif()

    # ── Helper macro: build one library ──────────────────────────────────────
    macro(_someip_add_library TARGET_NAME LIB_KIND SRCS OUTPUT_NAME)
        if(NOT TARGET "${TARGET_NAME}")
            add_library("${TARGET_NAME}" ${LIB_KIND} ${SRCS})

            target_compile_features("${TARGET_NAME}" PUBLIC cxx_std_17)

            set_target_properties("${TARGET_NAME}" PROPERTIES
                OUTPUT_NAME "${OUTPUT_NAME}"
            )

            if("${LIB_KIND}" STREQUAL "SHARED")
                set_target_properties("${TARGET_NAME}" PROPERTIES
                    VERSION   1.0.0
                    SOVERSION 1
                )
            endif()

            target_include_directories("${TARGET_NAME}" PUBLIC
                "${ARG_OUTPUT_DIR}"
                "${ARG_OUTPUT_DIR}/proto"
                "${ARG_OUTPUT_DIR}/stub"
                "${ARG_OUTPUT_DIR}/proxy"
                ${VSOMEIP3_INCLUDE_DIRS}
                ${Protobuf_INCLUDE_DIRS}
            )

            if(VSOMEIP3_FOUND)
                target_link_libraries("${TARGET_NAME}" PUBLIC
                    ${VSOMEIP3_LIBRARIES}
                    ${Protobuf_LIBRARIES}
                )
                target_compile_options("${TARGET_NAME}" PRIVATE
                    ${VSOMEIP3_CFLAGS_OTHER}
                )
            endif()

            if("${LIB_KIND}" STREQUAL "SHARED")
                target_compile_options("${TARGET_NAME}" PRIVATE
                    -fvisibility=default
                )
            endif()

            add_dependencies("${TARGET_NAME}" ${GEN_TARGET_NAME})
        endif()
    endmacro()

    # ── Create per-service libraries ─────────────────────────────────────────
    #
    #   FIDL stem: can
    #   Service name: Can
    #
    #   CanStub  → libCanServiceStub.so
    #   CanProxy → libCanServiceProxy.so
    #
    if(ARG_TARGET STREQUAL "server" OR ARG_TARGET STREQUAL "both")
        _someip_add_library(
            "${SERVICE_NAME}Stub"               # CMake target name
            "${_SOMEIP_LIB_KIND}"               # STATIC or SHARED
            "${_STUB_SRCS}"                     # sources
            "${SERVICE_NAME}ServiceStub"        # output filename (without lib prefix / .so)
        )
    endif()

    if(ARG_TARGET STREQUAL "client" OR ARG_TARGET STREQUAL "both")
        _someip_add_library(
            "${SERVICE_NAME}Proxy"              # CMake target name
            "${_SOMEIP_LIB_KIND}"               # STATIC or SHARED
            "${_PROXY_SRCS}"                    # sources
            "${SERVICE_NAME}ServiceProxy"       # output filename
        )
    endif()

    message(STATUS
        "someip_generate: ${FIDL_STEM} → "
        "${SERVICE_NAME}Stub / ${SERVICE_NAME}Proxy [${_SOMEIP_LIB_KIND}]")
endfunction()
