# Bosch PC → EVK handoff

The SOME/IP server runs on the EVK/NAD. The Bosch PC connects to the EVK by
SSH for deployment and service control. The SOME/IP client can run either on
that Bosch PC over Ethernet or locally on the EVK.

## 1. Build on a Linux Bosch PC

Copy the project and Quectel SDK to paths without spaces, then export the SDK
and Linux-hosted AArch64 toolchain paths described in `someip/README.md`.

```sh
bash bosch_ecall_app/someip/scripts/build_vsomeip.sh
bash bosch_ecall_app/someip/scripts/build_nad_server.sh
```

For a client that will run natively on the Bosch Linux PC, install its native
`vsomeip3`, Boost and protobuf development packages and run:

```sh
bash bosch_ecall_app/someip/scripts/build_linux_client.sh
```

## 2. Generate separate network configurations

After the EVK and Bosch PC Ethernet addresses are known:

```sh
python3 bosch_ecall_app/someip/scripts/configure_network.py \
  --nad-ip EVK_ETHERNET_IP \
  --client-ip BOSCH_PC_ETHERNET_IP \
  --client-app ECallManualTestClient \
  --output out/network-config
```

Copy `out/network-config/vsomeip-nad.json` to the EVK and use
`vsomeip-client.json` on the Bosch PC. Permit UDP 30490 multicast and TCP 30555
between the two interfaces.

## 3. Deploy through SSH

Copy the AArch64 server, the target `libvsomeip3*.so*` libraries, and the NAD
JSON to the EVK. The exact SSH user, host and destination directory are site
specific. On the EVK, verify dependencies before starting:

```sh
ldd ./bosch_ecall_someip_server
test -e /tmp/mcm_service_ready.flag
export VSOMEIP_APPLICATION_NAME=ECallServer
export VSOMEIP_CONFIGURATION="$PWD/vsomeip-nad.json"
export LD_LIBRARY_PATH="$PWD/lib:${LD_LIBRARY_PATH:-}"
./bosch_ecall_someip_server --approved-test-number '+601139932559'
```

The server retries Voice initialization for 30 seconds while `mcm-core.service`
starts. SIM, network and Voice APIs still have to become ready on the EVK.

## 4. Run the remote client

On the Bosch Linux PC:

```sh
export VSOMEIP_APPLICATION_NAME=ECallManualTestClient
export VSOMEIP_CONFIGURATION="$PWD/vsomeip-client.json"
./ecall_someip_manual_test_client \
  --test-number '+601139932559' \
  --vin BSCHECALLTEST0001 \
  --propulsion gasoline \
  --confirm-test-call
```

Replace the example VIN and propulsion with the test vehicle data. The manual
client requires an explicit confirmation before it sends the TEST request.

For NG TEST eCall, the Quectel eCall guide requires the SIM test service URN
(`urn:service:test.sos.ecall`) to be provisioned. `--require-ims` checks IMS
registration but does not provision that SIM record.

## 5. Acceptance evidence

Record service discovery, request/response results, state and voice events,
MSD transfer events, and server logs. A normal telephone answering the test
number can check voice only. Complete PUSH/PULL MSD verification requires an
eCall-capable PSAP test endpoint that can request PULL MSD.

