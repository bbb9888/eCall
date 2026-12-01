#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../../.." && pwd)"
BUILD_DIR="${SOMEIP_CLIENT_BUILD_DIR:-${ROOT_DIR}/out/ecall-someip-linux-client}"
# Native Linux vsomeip and protobuf must match the client CPU architecture.
# Use CMAKE_PREFIX_PATH/PKG_CONFIG_PATH for dependencies installed in a custom prefix.
cmake -S "${ROOT_DIR}/bosch_ecall_app/someip" -B "${BUILD_DIR}" \
    -DECALL_BUILD_NAD_SERVER=OFF -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build "${BUILD_DIR}" --parallel
ctest --test-dir "${BUILD_DIR}" --output-on-failure
echo "Linux client: ${BUILD_DIR}/ecall_someip_manual_test_client"
