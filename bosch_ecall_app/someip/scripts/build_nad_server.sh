#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../../.." && pwd)"
VSOMEIP_STAGE_DIR="${VSOMEIP_STAGE_DIR:-${ROOT_DIR}/out/vsomeip-3.1.20.3-aarch64/stage}"
OUT_DIR="${SOMEIP_NAD_OUT_DIR:-${ROOT_DIR}/out/ecall-someip-nad-aarch64}"
BUILD_DIR="${OUT_DIR}/build"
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

if [[ ! -f "${VSOMEIP_STAGE_DIR}/usr/lib/pkgconfig/vsomeip3.pc" ]]; then
    echo "ERROR: staged vsomeip was not found. Run build_vsomeip.sh first." >&2
    exit 2
fi

cmake -S "${ROOT_DIR}/bosch_ecall_app/someip" -B "${BUILD_DIR}" \
    -DCMAKE_TOOLCHAIN_FILE="${TOOLCHAIN_FILE}" \
    -DQL_SDK_ROOT="${QL_SDK_ROOT}" \
    -DQL_TOOLCHAIN_BIN="${QL_TOOLCHAIN_BIN}" \
    -DQL_TARGET_OVERLAY="${VSOMEIP_STAGE_DIR}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DECALL_BUILD_NAD_SERVER=ON

cmake --build "${BUILD_DIR}" --parallel \
    --target bosch_ecall_someip_server ecall_someip_manual_test_client

echo "NAD server and manual TEST-call client binaries:"
find "${BUILD_DIR}" -maxdepth 2 -type f \
    \( -name bosch_ecall_someip_server -o -name ecall_someip_manual_test_client \) -print
