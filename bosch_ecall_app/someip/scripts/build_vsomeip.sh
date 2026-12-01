#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../../.." && pwd)"
SOURCE_DIR="${VSOMEIP_SOURCE_DIR:-${ROOT_DIR}/third_party/vsomeip}"
OUT_DIR="${VSOMEIP_OUT_DIR:-${ROOT_DIR}/out/vsomeip-3.1.20.3-aarch64}"
BUILD_DIR="${OUT_DIR}/build"
STAGE_DIR="${VSOMEIP_STAGE_DIR:-${OUT_DIR}/stage}"
TOOLCHAIN_FILE="${ROOT_DIR}/bosch_ecall_app/someip/cmake/quectel-aarch64-toolchain.cmake"

: "${QL_SDK_ROOT:?Set QL_SDK_ROOT to the Quectel SDK root}"
: "${QL_TOOLCHAIN_BIN:?Set QL_TOOLCHAIN_BIN to the directory containing aarch64-oe-linux-g++}"

case "${ROOT_DIR}:${QL_SDK_ROOT}:${QL_TOOLCHAIN_BIN}:${OUT_DIR}" in
    *" "*)
        echo "ERROR: Quectel builds require paths without spaces." >&2
        echo "Copy the workspace and SDK into a Linux path such as ~/bosch_ecall first." >&2
        exit 2
        ;;
esac

if [[ ! -x "${QL_TOOLCHAIN_BIN}/aarch64-oe-linux-g++" ]]; then
    echo "ERROR: Quectel GCC 11.4 toolchain not found at ${QL_TOOLCHAIN_BIN}." >&2
    exit 2
fi
if [[ ! -f "${SOURCE_DIR}/implementation/helper/1.76/boost/asio/basic_socket_ext.hpp" ]]; then
    echo "ERROR: vsomeip source is missing the official Boost 1.76 compatibility patch." >&2
    echo "Expected the 3.1.20.3 baseline plus COVESA commit 3e90d6b." >&2
    exit 2
fi

cmake -S "${SOURCE_DIR}" -B "${BUILD_DIR}" \
    -DCMAKE_TOOLCHAIN_FILE="${TOOLCHAIN_FILE}" \
    -DQL_SDK_ROOT="${QL_SDK_ROOT}" \
    -DQL_TOOLCHAIN_BIN="${QL_TOOLCHAIN_BIN}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/usr \
    -DDISABLE_DLT=ON \
    -DENABLE_SIGNAL_HANDLING=OFF \
    -DENABLE_COMPAT=OFF \
    -DENABLE_MULTIPLE_ROUTING_MANAGERS=OFF \
    -DVSOMEIP_INSTALL_ROUTINGMANAGERD=OFF \
    -DGTEST_ROOT=n/a

cmake --build "${BUILD_DIR}" --parallel \
    --target vsomeip3 vsomeip3-cfg vsomeip3-sd vsomeip3-e2e

DESTDIR="${STAGE_DIR}" cmake --install "${BUILD_DIR}"

echo "vsomeip target files staged under: ${STAGE_DIR}/usr"
find "${STAGE_DIR}/usr/lib" -maxdepth 1 -type f -name 'libvsomeip3*.so*' -print
