# Bosch eCall App

This is the project application folder. The `sample` directory remains a reference
and API test suite; project code should live here.

## What It Does

- Builds an EN 15722-style MSD by reusing the SDK sample MSD encoder.
- Can fill MSD latitude/longitude/direction from `ql_gnss`.
- Waits for voice network service before dialing; CS eCall mode requires a GSM/UMTS-family RAT, while `--require-ims` is used for NG-eCall/IMS test setups.
- Checks SIM/USIM readiness before network registration checks.
- Initializes `ql_audio` before dialing unless explicitly skipped.
- Registers Quectel voice/eCall callbacks.
- Configures eCall as enabled, MSD-transmission mute on, normal mode, event reporting on, EU standard, using the dial input number.
- Replies to NG-eCall PULL MSD requests by calling `ql_voice_ecall_ims_send_msd()`.
- Can call `ql_voice_ecall_update_msd()` when PSAP requests an MSD update.
- Uses a dedicated eCall worker thread so Quectel eCall APIs are never called inside callbacks.
- Can append an app-level test log for readiness checks, init/config success, callbacks, MSD hex, and eCall API results.
- Starts `ql_voice_ecall_dial()` only when `--dial` is explicitly provided.
- Treats SIGINT/SIGTERM as a hard pre-dial cancellation across GNSS, SIM,
  network, audio, voice, callback-registration, and configuration retries.
- Defaults to a dry run that only prints the encoded MSD.
- Exposes the same eCall flow as a request/response SOME/IP service on the NAD;
  see [`someip/README.md`](someip/README.md).

## Build

The Makefile first looks for `../sdk.mk`, which is the usual layout when this
app is copied into a QuecOpen SDK tree. In this workspace it can also find the
complete SDK that was imported as a sibling directory:

```sh
cd bosch_ecall_app
make
```

If you keep the SDK somewhere else, point the build at it explicitly:

```sh
make SDK_MK=/path/to/sdk.mk
```

GNSS support uses the SDK location library, so the app links `-lql_location`
in addition to the normal `ql_sdk` libraries. Build from a path without spaces;
the Makefile now fails early because the Quectel SDK makefiles and toolchain
flags do not handle spaces reliably.

## Host-Side MSD Tests

The Quectel-dependent application is cross-compiled in the SDK, but the MSD
encoder is pure C and has a host-side regression suite:

```sh
cmake -S tests -B build-host-tests
cmake --build build-host-tests
ctest --test-dir build-host-tests --output-on-failure
```

The suite checks the Quectel reference byte vector, recent-location boundaries,
valid optional data, NULL optional buffers, the 140-byte capacity limit, and
guard bytes beyond the output buffer.

## Dry Run

```sh
./bosch_ecall_app --vin BSCHECALLTEST0001 --lat 52.5200 --lon 13.4050 --dir 45 --log-file ecall_test.log
```

With GNSS:

```sh
./bosch_ecall_app --use-gnss --vin BSCHECALLTEST0001
```

## Test eCall

```sh
./bosch_ecall_app --dial --test-number 112233 --vin BSCHECALLTEST0001 --lat 52.5200 --lon 13.4050 --dir 45 --log-file ecall_test.log
```

With GNSS and IMS required:

```sh
./bosch_ecall_app --dial --test-number 112233 --use-gnss --require-ims --vin BSCHECALLTEST0001
```

## Emergency eCall Guard

Emergency mode requires two explicit flags:

```sh
./bosch_ecall_app --dial --emergency --confirm-emergency --vin BSCHECALLTEST0001 --lat 52.5200 --lon 13.4050 --dir 45
```

Emergency mode refuses `--skip-sim-check`, `--skip-network-check`, and
`--skip-audio-init` unless `--lab-override` is also supplied.

## Useful Options

- `--use-gnss`: starts GNSS, waits up to `--gnss-timeout` seconds, and uses the fix in the MSD.
- `--test-number <number>`: test eCall destination; checked to avoid silent truncation.
- `--sim-timeout <sec>`: controls how long to wait for SIM/USIM readiness before dialing.
- `--network-timeout <sec>`: controls how long to wait for voice service before dialing.
- `--require-ims`: additionally requires IMS registration and treats the run as an NG-eCall/IMS test setup.
- `--skip-sim-check`: useful only for lab debugging when SIM/eSIM state is known.
- `--skip-network-check`: useful only for lab debugging when network state is known.
- `--skip-audio-init`: skips `ql_audio_init()` if the target image handles audio elsewhere.
- `--lab-override`: allows emergency mode to use `--skip-*` lab options; keep it out of normal tests.
- `--auto-update-msd`: calls `ql_voice_ecall_update_msd()` when the eCall event says PSAP requests an update.
- `--disable-pull-msd-response`: keeps the NG-eCall PULL callback registered but does not auto-send MSD.
- `--log-file <path>`: appends readiness checks, MSD hex, callback data, and eCall API return codes.
- `--propulsion <type>`: accepts `gasoline`, `diesel`, `naturalgas`, `propane`, `electric`, `hydrogen`, `other`, or `hybrid`.
- `--hangup-on-exit`: calls `ql_voice_ecall_hangup()` when Ctrl+C exits the wait loop.

Callback note: the Quectel eCall guide says eCall APIs support multi-threaded calls
but must not be called inside callback functions. This app therefore queues callback
work and performs PULL MSD / MSD update calls from the eCall worker thread. Normal
callback logs use a non-blocking try-lock; critical control work uses only a short
queue mutex. The 64-entry high-priority queue reserves eight slots for mandatory
PULL responses so voice/status traffic cannot crowd them out. Drops are counted,
and failure to queue a mandatory PULL is treated as a fatal operation fault.

Cancellation note: Ctrl+C or SIGTERM before the dial API is reached aborts the
current readiness/init step, releases any initialized SDK service, and exits
without intentionally proceeding to a call.

## Next Integration Points

- Replace manual trigger inputs with CAN/crash trigger logic.
- Cross-link and run the completed SOME/IP integration with the Quectel GCC
  11.4 toolchain, then validate it on the NAD.
- Validate audio path/gain on the real board and with the intended microphone/speaker chain.
