# Bosch eCall SOME/IP Integration

This directory exposes the Quectel eCall flow as a request/response SOME/IP
service running on the NAD. It uses COVESA vsomeip `3.1.20.3` plus COVESA's
immediate Boost 1.76 compatibility patch (`3e90d6b`), because the imported
Quectel target sysroot contains Boost 1.76.

## Contract

| Kind | Name | ID |
| --- | --- | --- |
| Service | ECall | `0x0055` |
| Instance | ECall | `0x5678` |
| Method | `startECall` | `0x0001` |
| Method | `cancelECall` | `0x0002` |
| Method | `getECallStatus` | `0x0003` |
| Method | `updateVehicleData` | `0x0004` |
| Event | `eCallStateChanged` | `0x8001` |
| Event | `msdTransferStatus` | `0x8002` |
| Event | `voiceCallChanged` | `0x8003` |
| Event | `faultOccurred` | `0x8004` |
| Event group | all eCall events | `0x0001` |

No external interface specification was provided. This table and the checked-in
FIDL/proto files are therefore the current project contract and must be frozen
and shared with every client before interoperability testing.

Every method has a response. There are no fire-and-forget methods.
`startECall` returns `ACCEPTED` with an `operation_id` after validation and
dispatch; it does not block until the call ends. Reusing the same non-zero
`client_request_id` returns the existing operation and prevents a client retry
from dialing twice.

`updateVehicleData` is different: the server serializes the new MSD, sends that
exact snapshot through the eCall worker, waits for
`ql_voice_ecall_update_msd()`, and then returns `OK` or the real Quectel error in
`platform_code`. That internal wait is bounded to 2500 ms so a stalled modem
worker cannot block a request worker indefinitely. A failed or busy update does
not replace the committed vehicle data/MSD. A timeout bounds only the wait: the
already queued modem operation may still complete and commit later, so the
client must treat that outcome as indeterminate. The `asynchronous` keyword in
the FIDL selects the generated callback API; it is still a reliable SOME/IP
request/response exchange.

`msdTransferStatus` carries a Quectel `call_id`. IMS PULL's `trans_id` is used
only internally when replying through `ql_voice_ecall_ims_send_msd()`; it is not
misreported as the MSD status callback identifier.

This integration disables the generator's optional generic diagnostics service.
The NAD server publishes only the owner-approved service `0x0055`, instance
`0x5678`; it does not publish service `0x0050`.

Generated client calls use a 3000 ms default response timeout, including
methods declared `asynchronous`. An asynchronous call that gets no response is
expired and receives `ResponseTimeout` through its callback instead of leaving
an entry in the pending-request map forever. Callers can override the timeout
per request. Availability, event, normal-response, and timeout callbacks are
serialized on one generated client callback thread.

Serialized requests, responses, and events are limited to 4096 bytes in the
generated code. Both provided vsomeip configurations set the reliable and
node-local vsomeip payload limits to the same value.

The source-of-truth interface files are:

- `interfaces/ecall.fidl`
- `interfaces/ecall.proto`

Generated C++ is checked in under `generated/`. Regenerate it on Windows with:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File bosch_ecall_app/someip/scripts/generate_someip.ps1
```

## Prerequisites

The imported Quectel GCC 11.4 bundle is a Linux-hosted AArch64 cross compiler;
its compiler binaries do not run natively in Windows PowerShell. Build from a
Linux environment with the toolchain available at, or equivalent to:

```text
/opt/ql_crosstools/ql-sa525m-le1.0-gcc1140-v2-toolchain/gcc/usr/bin/aarch64-oe-linux
```

The Quectel build files do not support spaces in paths. Copy this workspace and
the SDK to a Linux path without spaces, for example `~/bosch_ecall`.

Set these variables from the workspace root. `QL_SDK_ROOT` is the directory
that directly contains `ql-sysroots-pvm`.

```sh
export QL_SDK_ROOT=/path/to/ql-ol-extsdk-ag590eeuebr01a022m1_ocpu_beta20260312_01.001.01
export QL_TOOLCHAIN_BIN=/opt/ql_crosstools/ql-sa525m-le1.0-gcc1140-v2-toolchain/gcc/usr/bin/aarch64-oe-linux
```

## Cross-build

Build and stage vsomeip first:

```sh
bash bosch_ecall_app/someip/scripts/build_vsomeip.sh
```

Build the non-modem smoke pair:

```sh
bash bosch_ecall_app/someip/scripts/build_smoke.sh
```

Build the real NAD server linked to `ql_sdk`/`ql_location` and the manual
TEST-call client:

```sh
bash bosch_ecall_app/someip/scripts/build_nad_server.sh
```

The default output locations are:

```text
out/vsomeip-3.1.20.3-aarch64/stage/usr
out/ecall-someip-smoke-aarch64/build
out/ecall-someip-nad-aarch64/build/bosch_ecall_someip_server
out/ecall-someip-nad-aarch64/build/ecall_someip_manual_test_client
```

## NAD configuration and deployment

Replace `@NAD_UNICAST_IP@` in `config/vsomeip-nad.json.in` with the NAD's real
interface address and deploy the result, for example as
`/etc/vsomeip-ecall.json`. The current project mapping is reliable TCP port
`30555` for service `0x0055`, plus UDP port `30490` with multicast
`224.224.224.245` for Service Discovery. The service/instance IDs came from the
owner; the TCP/UDP ports, application IDs, multicast address, routing-manager
role, and remote-client policy are integration choices that still need to be
confirmed against the NAD/network deployment.

The supplied vsomeip build disables vsomeip's own signal handling so the eCall
server remains responsible for orderly modem/core shutdown on SIGINT/SIGTERM.

Deploy these items to the NAD:

- `bosch_ecall_someip_server`
- `ecall_someip_manual_test_client` when manual live testing is required
- all `libvsomeip3*.so*` files from the staged `usr/lib`
- the completed vsomeip JSON configuration

The SDK links generated protobuf code against target `libprotobuf.so.30`
(`3.19.6`). Confirm that this library, Boost 1.76, and the normal Quectel
`ql_sdk`/`ql_location` runtime libraries exist in the NAD image; if protobuf is
absent, deploy the matching **target** library from the SDK sysroot, never the
Windows host binary. Check the final binary with `readelf -d` or `ldd` on the
NAD before starting the service.

Ensure the runtime loader can find the staged libraries, then start the server:

```sh
export VSOMEIP_APPLICATION_NAME=ECallServer
export VSOMEIP_CONFIGURATION=/etc/vsomeip-ecall.json
export LD_LIBRARY_PATH=/usr/lib:${LD_LIBRARY_PATH:-}
export ECALL_APPROVED_TEST_NUMBER='REPLACE_WITH_APPROVED_TEST_NUMBER'
./bosch_ecall_someip_server --approved-test-number "${ECALL_APPROVED_TEST_NUMBER}"
```

Emergency requests are rejected by default. Only the trusted NAD process owner
may opt in explicitly:

```sh
./bosch_ecall_someip_server --allow-emergency
```

Do not use that flag during ordinary integration testing. Test calls still
require a valid `test_number` in `StartECallRequest`.

## Manual live TEST call

The checked-in manual client is the explicit lab-only trigger for a real test
call. It always sends `ECALL_CALL_TYPE_TEST`; it has no option for emergency
mode. It also rejects common public emergency numbers, requires an approved
test destination, a valid VIN and propulsion type, and asks the operator to
type the destination a second time before sending the request.

Run the real server first without `--allow-emergency`. In a second NAD shell,
using the same configuration and runtime libraries, run:

```sh
export VSOMEIP_APPLICATION_NAME=ECallManualTestClient
export VSOMEIP_CONFIGURATION=/etc/vsomeip-ecall.json
export LD_LIBRARY_PATH=/usr/lib:${LD_LIBRARY_PATH:-}
export ECALL_APPROVED_TEST_NUMBER='REPLACE_WITH_APPROVED_TEST_NUMBER'

./ecall_someip_manual_test_client \
    --test-number "${ECALL_APPROVED_TEST_NUMBER}" \
    --vin BSCHECALLTEST0001 \
    --propulsion gasoline \
    --confirm-test-call
```

Replace the example VIN and propulsion with the intended test data. GNSS
acquisition is enabled by default; use `--no-gnss` only for an approved lab
case. Add `--require-ims` when the test plan requires IMS. The client polls and
prints the operation state, voice/MSD events and platform errors. `Ctrl+C`
requests `cancelECall`; an unfinished call is also cancelled after 180 seconds
by default. Override that bound with `--max-duration 10..3600`.

Do not point the smoke client at the real server: its hard-coded dummy value is
dummy data intended only for the non-modem smoke server.

## Smoke test

`config/vsomeip-local.json` is a loopback configuration with Service Discovery
disabled. On a Linux target containing both smoke binaries and vsomeip runtime
libraries, start the smoke server in one shell and the client in another:

```sh
export VSOMEIP_CONFIGURATION=/path/to/vsomeip-local.json
export LD_LIBRARY_PATH=/path/to/vsomeip/lib:${LD_LIBRARY_PATH:-}
./ecall_someip_smoke_server
```

```sh
export VSOMEIP_CONFIGURATION=/path/to/vsomeip-local.json
export LD_LIBRARY_PATH=/path/to/vsomeip/lib:${LD_LIBRARY_PATH:-}
./ecall_someip_smoke_client
```

The smoke server never invokes Quectel modem APIs. The real server must be
validated on the NAD with its SIM, network, audio path, GNSS, and intended test
number.

The manual client can also be rehearsed safely against the smoke server before
any modem test. With the smoke server still running, use the same local JSON
and run the manual client with a non-emergency dummy number and
`--max-duration 10`. The smoke server never passes that number to a modem; the
manual client will exercise start, status and automatic cancellation.

```sh
./ecall_someip_manual_test_client \
    --test-number 1234567890 \
    --vin BSCHECALLTEST0001 \
    --propulsion gasoline \
    --no-gnss \
    --max-duration 10 \
    --confirm-test-call
```

## Current verification status

- Protobuf generation uses host `protoc 3.19.6`, matching the target library.
- Code-generator tests pass: 152 tests, including real-protoc integration tests
  using host protoc 3.19.6.
- Generated code, smoke programs, the manual TEST-call client, eCall Core, and
  the real adapter pass an AArch64/Linux target-header `-Wall -Wextra -Werror`
  syntax check.
- The host MSD encoder test passes.
- A final Linux-hosted Quectel GCC link and live SOME/IP/modem test remain
  pending; no toolchain installation was performed in this Windows workspace.

One Quectel lifecycle point still needs owner confirmation: whether
`ql_voice_deinit()` guarantees that all registered voice/eCall callbacks have
finished and that none can arrive after it returns. The adapter rejects callback
records for a different active call id, but callbacks that carry no call id need
that SDK teardown guarantee to separate consecutive operations completely.
