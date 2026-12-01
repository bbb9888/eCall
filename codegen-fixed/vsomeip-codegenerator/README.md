# someip-gen

A Python CLI tool that generates C++17 SOME/IP server (stub) and client (proxy) code
from a Franca-inspired IDL file and a Protobuf payload definition.

Both sides use an **inheritance pattern**, subclass the generated base class and
override virtual callbacks, the same way on server and client.

### High Level Overview

![Diagram](https://github.boschdevcloud.com/user-attachments/assets/c73f51a3-a824-4a9e-b68d-04ca9c22068a)

---

## Table of contents

1. [Prerequisites](#1-prerequisites)
2. [Project structure](#2-project-structure)
3. [Setting up the Python environment](#3-setting-up-the-python-environment)
4. [Installing the package](#4-installing-the-package)
5. [Running the tests](#5-running-the-tests)
6. [Writing your first FIDL and proto files](#6-writing-your-first-fidl-and-proto-files)
    - [Generic interface support](#64-generic-interface-support)
    - [Multi-service ID support rules](#65-multi-service-id-support-rules)
7. [Generating your first source files](#7-generating-your-first-source-files)
8. [Generated folder structure](#8-generated-folder-structure)
9. [Understanding the generated API](#9-understanding-the-generated-api)
10. [Integrating into your project](#10-integrating-into-your-project)
    - [Option A — Static libraries ](#option-a--static-libraries)
    - [Option B — Shared libraries ](#option-b--shared-libraries)
11. [CLI reference](#11-cli-reference)
12. [FIDL syntax reference](#12-fidl-syntax-reference)
13. [Running Examples](#13-Running-Examples)
14. [Troubleshooting](#14-troubleshooting)

---

## 1. Prerequisites

### Python (required)

Python **3.9** or newer with `pip` and `venv`.

```bash
python3 --version    # must be 3.9+
```

### protoc (required for C++ payload generation)

```bash
# Ubuntu / Debian
sudo apt install -y protobuf-compiler

# macOS (Homebrew)
brew install protobuf

# Verify — must be 3.12 or newer
protoc --version
```

> If `protoc` is not yet available, use `--skip-protoc` when generating.
> The `.pb.h` / `.pb.cc` files will be absent until you install it and re-run.

### C++ runtime dependencies (to compile the generated code)

| Library | Minimum | Purpose |
|---------|---------|---------|
| [vsomeip3](https://github.com/COVESA/vsomeip) | 3.x | SOME/IP transport |
| libprotobuf | 3.12 | Protobuf serialisation |
| CMake | 3.17 | Build system |
| C++17 compiler | GCC 8 / Clang 7 | Standard requirement |

---

## 2. Project structure

```
someip-codegen/
├── cmake/
│   └── SomeipCodegen.cmake        # CMake helper for auto-regeneration
├── examples/
│   ├── data-type                  # Example FIDL interface definition
│   ├── hello-world                # Example Protobuf payload definition
│   ├── multi-client               # Example of multi-client definition
├── setup.py
├── someip_gen/
│   ├── cli.py                     # someip-gen entry point
│   ├── fidl_parser.py             # FIDL → ServiceModel IR
│   ├── proto_parser.py            # .proto validation + namespace extraction
│   ├── proto_runner.py            # protoc subprocess wrapper
│   ├── ir.py                      # Internal Representation dataclasses
│   ├── generator.py               # Jinja2 rendering engine
│   └── templates/
│       ├── server/
│       │   ├── ServiceStub.hpp.j2
│       │   └── ServiceStub.cpp.j2
│       ├── client/
│       │   ├── ServiceProxy.hpp.j2
│       │   └── ServiceProxy.cpp.j2
│       └── cmake/
│           └── CMakeLists.txt.j2
└── tests/
    ├── test-files
    │   ├── Calculator.fidl
    │   └── calculator.proto
    ├── test_generator.py
    ├── test_proto_parser.py
    └── test_proto_runner.py
```

---

## 3. Setting up the Python environment

```bash
cd someip-codegen

# Create the virtual environment (once)
python3 -m venv .venv

# Activate — required every time you open a new terminal
source .venv/bin/activate

# Windows: .venv\Scripts\activate

# Verify
which python   # → .../someip-codegen/.venv/bin/python
```

Deactivate when done:

```bash
deactivate
```

---

## 4. Installing the package

Install in **editable mode** so changes to `.py` and `.j2` files take effect immediately:

```bash
source .venv/bin/activate
cd <workdir>/vsomeip-codegenerator
pip install -e .
```

Verify the CLI is available:

```bash
someip-gen --help
```

---

## 5. Running the tests

```bash
pip install pytest

# Unit tests -  no protoc required
pytest tests/ -v -m "not integration"

# Full suite including protoc integration tests
pytest tests/ -v
```

---

## 6. Writing your first FIDL and proto files

You need two input files per service. Place them in the same directory.

### 6.1 The proto file

Defines all message types. The `package` declaration becomes the C++ namespace.

**`myservice.proto`**

```protobuf
syntax = "proto3";

package com.example.myservice;

message GetTempRequest   { string sensor_id = 1; }
message GetTempResponse  { double celsius = 1; bool valid = 2; }

message GetStatusResponse { string state = 1; uint32 uptime_s = 2; }

message SetAlertRequest  { double threshold = 1; }

message TempChangedEvent { string sensor_id = 1; double celsius = 2; }
```

### 6.2 The FIDL file

Declares the SOME/IP interface: IDs and method kinds. The `import` points to the
proto file in the same directory.

**`myservice.fidl`**

```
import myservice.proto

interface MyService {
    {
        service_id  = 0x1001

        method getTemperature {
            someip { method_id 0x0001  asynchronous }
            in  { proto GetTempRequest  }
            out { proto GetTempResponse }
        }

        method getStatus {
            someip { method_id 0x0002  asynchronous }
            out { proto GetStatusResponse }
        }

        method getCalibration {
            someip { method_id 0x0003  synchronous }
            in  { proto GetCalibRequest  }
            out { proto GetCalibResponse }
        }

        method getVersion {
            someip { method_id 0x0004  synchronous }
            out { proto VersionResponse }
        }

        method setAlert {
            someip { method_id 0x0005  fire_and_forget }
            in  { proto SetAlertRequest }
        }

        method ping {
            someip { method_id 0x0006  fire_and_forget }
        }

        broadcast onTemperatureChanged {
            someip { event_id 0x8001  event_group_id 0x0001 }
            out { proto TempChangedEvent }
        }
    }
}
```

### 6.3 Multiple Service per FIDL file

```
import myservice.proto

interface MyService {
    {
        service_id  = 0x0105

        method getTemperature {
            someip { method_id 0x0001  asynchronous }
            in  { proto GetTempRequest  }
            out { proto GetTempResponse }
        }

        method getStatus {
            someip { method_id 0x0002  asynchronous }
            out { proto GetStatusResponse }
        }
    }
    {
        service_id  = 0x0106

        method setAlert {
            someip { method_id 0x0005  fire_and_forget }
            in  { proto SetAlertRequest }
        }

        method ping {
            someip { method_id 0x0006  fire_and_forget }
        }
    }
}
```

### 6.4 Generic interface support

The generator automatically merges a bundled `GenericApi` interface into every
generated service model as an additional sub-service.

- The generic sub-service ID is derived from your component group:
    `generic_service_id = first_user_service_id & 0xFFF0`.
- Example: user sub-services `0x0105` and `0x0106` produce generic sub-service `0x0100`.
- Generic source files are copied into `generic/` under the output directory.
- `generic.proto` is generated with your proto package injected, so generic symbols
    stay in the same namespace as your service.
- `protoc` is run for both your proto and `generic/generic.proto`, producing
    `proto/generic.pb.h` and `proto/generic.pb.cc`.

Bundled generic API methods/events currently include:

See `someip_gen/generic/generic.fidl` for the complete list.

### 6.5 Multi-service ID support rules

Multi-service mode is enabled when one FIDL interface contains multiple anonymous
sub-service blocks (`{ ... }`).

Rules enforced by generation:

- All sub-services in one FIDL must share the same component group
    (`service_id & 0xFFF0` must be identical).
- Last nibble range `0x0` to `0x4` is reserved for generic/system slots.
- User-defined sub-services must use last nibble `0x5` to `0xF`.
- If `instance_id` is omitted in a sub-service block, it defaults to `0x0001`.

Runtime behavior in generated C++:

- `start()` starts all available sub-services.
- `start(SERVICE_ID_0x...., ...)` starts only the selected sub-services.


**FIDL rules summary:**

| Rule | Detail |
|------|--------|
| `import` | Required, exactly one. Auto-locates the proto in the same directory. |
| `service_id` / `instance_id` | SOME/IP deployment values in hex. |
| Method kind | Required in `someip {}`: `asynchronous`, `synchronous`, or `fire_and_forget`. |
| `in {}` | Optional for all kinds. Absent → no request payload, call takes no arguments. |
| `out {}` | Required for `asynchronous` and `synchronous`. Forbidden for `fire_and_forget`. |
| Namespace | Derived from the proto `package`, single source of truth, no duplication. |

---

## 7. Generating your first source files

```bash
# Generate both server and client (proto resolved from import statement)
someip-gen --fidl myservice.fidl --output gen/ --target both
```

Add `--verbose` to see the resolved paths and method kinds:

```bash
someip-gen --fidl myservice.fidl --output gen/ --verbose
```

Example verbose output:

```
  Parsing myservice.fidl …
    service    : MyService
    service_id : 0x1001
    proto file : myservice.proto  →  myservice.pb.h
    methods    : ['getTemperature', 'getStatus', 'getCalibration', 'getVersion',
                  'setAlert', 'ping']
    broadcasts : ['onTemperatureChanged']
  Validating proto messages …
    namespace  : com::example::myservice
    sync methods : ['getCalibration', 'getVersion']  (default timeout: 5000 ms)
  Running protoc on myservice.proto …
  Generating server stub …
  Generating client proxy …
  Generating CMakeLists.txt …

Generated files:
  gen/myservice.pb.h
  gen/myservice.pb.cc
  gen/MyServiceServiceStub.hpp
  gen/MyServiceServiceStub.cpp
  gen/MyServiceServiceProxy.hpp
  gen/MyServiceServiceProxy.cpp
  gen/CMakeLists.txt
```

### Common options

```bash
# Server only
someip-gen --fidl myservice.fidl --output gen/ --target server

# Client only
someip-gen --fidl myservice.fidl --output gen/ --target client

# Skip protoc (pb files already exist)
someip-gen --fidl myservice.fidl --output gen/ --skip-protoc

# Set the request/response timeout to 3 seconds
someip-gen --fidl myservice.fidl --output gen/ --default-timeout 3000

# Omit the optional generic diagnostics service
someip-gen --fidl myservice.fidl --output gen/ --no-generic

# Reject serialized payloads larger than 4096 bytes
someip-gen --fidl myservice.fidl --output gen/ --max-payload-size 4096

# Proto lives in a different directory
someip-gen --fidl myservice.fidl --output gen/ --proto-dir ../protos/
```

---

## 8. Generated folder Structure

After running `someip-gen --fidl myservice.fidl --output gen/ --target both`,
the output directory contains:

```
gen/
├── myservice.pb.h                   ← Protobuf C++ header    (from protoc)
├── myservice.pb.cc                  ← Protobuf C++ source    (from protoc)
│
├── proxy
│    ├── MyServiceServiceProxy.hpp   ← Client base class header  (from template)
│    └── MyServiceServiceProxy.cpp   ← Client base class source  (from template)
│
├── stub
│    ├── MyServiceServiceStub.hpp    ← Server base class header  (from template)
│    └── MyServiceServiceStub.cpp    ← Server base class source  (from template)
│
└── CMakeLists.txt                   ← Ready-to-use build file   (from template)
```

Generated output also contains generic artifacts used by the merged generic API:

```
gen/
├── generic/
│   ├── generic.fidl
│   └── generic.proto
└── proto/
    ├── myservice.pb.h
    ├── myservice.pb.cc
    ├── <FIDL>_generic.pb.h
    └── <FIDL>_generic.pb.cc
```

For a project with **multiple services**, each service gets its own output directory:

```
build/
├── generated_can/
│   ├── proto
│   │   ├── can.pb.h
│   │   └── can.pb.cc
│   ├── proxy
│   │    ├── CanServiceProxy.hpp
│   │    └── CanServiceProxy.cpp
│   ├── stub
│   │    ├── CanServiceStub.hpp
│   │    └── CanServiceStub.cpp
│   └── CMakeLists.txt
│
├── generated_diag/
│   ├── proto
│   │   ├── diag.pb.h
│   │   └── diag.pb.cc
│   ├── proxy
│   │    ├── DiagServiceProxy.hpp
│   │    └── DiagServiceProxy.cppp
│   ├── stub
│   │    ├── DiagServiceStub.hpp
│   │    └── DiagServiceStub.cpp
│   └── CMakeLists.txt
│
└── generated_ota/
    ├── ...
```

The `.stamp` files (`.someip_gen_stamp_<service>`) are hidden files used by CMake
to track whether regeneration is needed. Do not delete them manually, they are
recreated automatically if the FIDL or proto changes.

## 9. Understanding the generated API

### 8.1 Server (stub)

Inherit from the generated stub and override every `on<Method>Request()` pure virtual.

```cpp
class MyServer : public com::example::myservice::MyServiceServiceStub {
public:
    MyServer() : MyServiceServiceStub("MyServer") {}

    // ── With request payload ─────────────────────────────────────────────
    void onGetTemperatureRequest(
        const GetTempRequest& request,
        std::shared_ptr<AsyncContext<GetTempResponse>> ctx) override
    {
        GetTempResponse resp;
        resp.set_celsius(22.5);
        ctx->reply(resp);                    // call from any thread, exactly once

        TempChangedEvent evt;
        evt.set_celsius(22.5);
        notifyTemperatureEvent(evt);    // notify event to subscribers
    }

    // ── Without request payload ──────────────────────────────────────────
    void onGetStatusRequest(
        std::shared_ptr<AsyncContext<GetStatusResponse>> ctx) override
    {
        GetStatusResponse resp;
        resp.set_state("running");
        ctx->reply(resp);
    }

    // ── Fire-and-forget with payload ─────────────────────────────────────
    void onSetAlertRequest(const SetAlertRequest& request) override {
        std::cout << "Threshold: " << request.threshold() << "\n";
    }

    // ── Fire-and-forget without payload ──────────────────────────────────
    void onPingRequest() override {
        std::cout << "Ping received\n";
    }
};

int main() {
    MyServer server;
    server.start();   // blocks until stop() is called
}
```

**Server rules:**

- Override every pure virtual `on<Method>Request()`, the compiler enforces this.
- Call `ctx->reply(response)` exactly once per request (thread-safe, guarded against double-call).
- `ctx->reply()` may be called from any thread including a thread pool.
- Call `notify<Broadcast>(event)` any time to push data to all subscribers.

### 8.2 Server for multiple service id (stub)

```cpp
class MyServer : public com::example::myservice::MyServiceServiceStub {
public:
    MyServer() : MyMultiServiceServiceStub("MyMultiServiceServer") {}

    ...
};

int main() {
    MyServer server;

    //will start all the available service ID
    server.start();   // blocks until stop() is called

    //will only start specific service ID
    server.start(SERVICE_ID_0xXXXX, SERVICE_ID_0xXXXX);
}
```

### 8.3 Client (proxy)

Inherit from the generated proxy and override virtual callbacks for async results and events.

The method interface name is similar to what is defined in FIDL, with the first letter in lowercase.

#### Asynchronous methods

Non-blocking. Returns immediately. Result delivered via virtual callback on the vsomeip thread.

Request function call are pre-generate with return status for IPC status

```cpp
class MyClient : public com::example::myservice::MyServiceServiceProxy {
public:
    void onServiceAvailable(vsomeip::service_t service, bool available) override {
        if (!available) return;

        if(service == SERVICE_ID_0x0012){

            // With payload
            GetTempRequest req;
            req.set_sensor_id("sensor-1");
            ReturnStatus ret = getTemperature(req);          // non-blocking, result via callback

            // check for IPC request status
            if(ret != ReturnStatus::Ok) {
                std::cerr << "[Client] getTemperature failed\n";
            }

            // Without payload
            ret = getStatus();                  // non-blocking, no arguments
            if(ret != ReturnStatus::Ok) {
                std::cerr << "[Client] getStatus failed\n";
            }
        }
    }

    void onGetTemperatureResponse(ReturnStatus status, const GetTempResponse& resp) override {
        if (ok == ReturnStatus::Ok) std::cout << resp.celsius() << " °C\n";
    }

    void onGetStatusResponse(ReturnStatus status, const GetStatusResponse& resp) override {
        if (ok == ReturnStatus::Ok) std::cout << "State: " << resp.state() << "\n";
    }

    void onTemperatureEvent(const TempChangedEvent& evt) override {
        std::cout << "Event: " << evt.celsius() << " °C\n";
    }
};
```

#### Synchronous methods

Blocking. Returns `true` on success, `false` on timeout or error. Uses `std::promise` +
`std::future` internally — the caller thread blocks while the vsomeip worker remains free.

The timeout parameter has a C++ default argument set at generation time. Two call styles
from one declaration:

```cpp
// With request payload, default timeout
GetCalibResponse resp;
ReturnStatus ret = client.getCalibrationSync(request, resp);

// With request payload, custom timeout
ReturnStatus ret = client.getCalibrationSync(request, resp,
              std::chrono::milliseconds{1000});

// Without request payload, default timeout
VersionResponse ver;
ReturnStatus ret = client.getVersionSync(ver);

// Without request payload, custom timeout
ReturnStatus ret = client.getVersionSync(ver, std::chrono::milliseconds{500});

if (ret == ReturnStatus::Ok) {
    std::cout << "Version: " << ver.major() << "." << ver.minor() << "\n";
} else if (ret == ReturnStatus::ResponseTimeout) {
    std::cerr << "Response Timeout\n";
} else {
    std::cerr << "Error\n";
}
```

#### Fire-and-forget methods

Non-blocking, no response.

```cpp
// With payload
SetAlertRequest req;
req.set_threshold(30.0);
ReturnStatus ret = client.setAlert(req);     // returns immediately

// Without payload
ReturnStatus ret = client.sendPing();            // no arguments, no response
```

### 8.3 Controlling the sync timeout

The default timeout is set at generation time — not in the FIDL:

```bash
someip-gen --fidl myservice.fidl --output gen/ --default-timeout 3000
```

This embeds `kMyServiceDefaultTimeout{3000}` in the generated header as the C++ default
argument. The generated declaration:

```cpp
// With payload
ReturnStatus getCalibrationSync(
    const GetCalibRequest&    request,
    GetCalibResponse&         out_response,
    std::chrono::milliseconds timeout = kMyServiceDefaultTimeout);

// Without payload
ReturnStatus getVersionSync(
    VersionResponse&          out_response,
    std::chrono::milliseconds timeout = kMyServiceDefaultTimeout);
```

### 8.4 Client for multiple service id (proxy)

```cpp
class MyClient : public com::example::myservice::MyServiceServiceProxy {
public:
    MyClient() : MyMultiServiceServiceStub("MyMultiServiceClient") {}

    ...
};

int main() {
    MyClient client;

    //will start all the available service ID
    client.start();   // blocks until stop() is called

    //will only start specific service ID
    client.start(SERVICE_ID_0xXXXX, SERVICE_ID_0xXXXX);
}
```

### 8.4 Generated file summary

| File | Role | Edit? |
|------|------|-------|
| `<Service>ServiceStub.hpp` | Server base class — pure virtual handlers, notify helpers | No |
| `<Service>ServiceStub.cpp` | vsomeip registration, deserialisation, async context | No |
| `<Service>ServiceProxy.hpp` | Client base class — all call methods, virtual callbacks | No |
| `<Service>ServiceProxy.cpp` | vsomeip wiring, promise/future for sync, session tracking | No |
| `<service>.pb.h` / `.pb.cc` | Protobuf message classes (from protoc) | No |
| `CMakeLists.txt` | Ready-to-use build file | Optional |

---

## 10. Integrating into your project

`SomeipCodegen.cmake` provides three functions:

- `someip_generate()` — runs `someip-gen` for one service and registers an
  incremental build rule. Called once per service.
- `build_shared_someipgenlib()` — compiled shared library for dynamic linking.
- `build_static_someipgenlib()` — Compiled as a static library for static linking.
  if not defined, shared linking will be used by default.

The module is located at `cmake/SomeipCodegen.cmake` inside the generator repository.
Point `CMAKE_MODULE_PATH` at that directory.

### Option A — Static libraries

`build_static_someipgenlib()` need to be call before calling `someip_generate()`
The simplest setup. Each `someip_generate()` call creates a per-service
static library target (`<stem>Stub`, `<stem>Client`). No extra call needed.


**Project layout:**

```
hello-world/
├── CMakeLists.txt
├── helloworld.fidl
├── helloworld.proto
└── app/
    ├── server_main.cpp
    └── client_main.cpp
```

**`CMakeLists.txt`:**

```cmake
cmake_minimum_required(VERSION 3.16.5)
project(HelloWorld CXX)
set(CMAKE_CXX_STANDARD 17)

# Point at the generator repository cmake/ directory
get_filename_component(CODEGEN_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../someip-codegen" ABSOLUTE)
list(APPEND CMAKE_MODULE_PATH "${CODEGEN_ROOT}/cmake")
include(SomeipCodegen)

build_static_someipgenlib()

someip_generate(
    FIDL       ${CMAKE_SOURCE_DIR}/helloworld.fidl
    PROTO      ${CMAKE_SOURCE_DIR}/helloworld.proto
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/generated
    TARGET     both
)

add_executable(my_server app/server_main.cpp)
target_link_libraries(my_server PRIVATE HelloworldStub)
add_dependencies(my_server someipGenHelloworld)

add_executable(my_client app/client_main.cpp)
target_link_libraries(my_client PRIVATE HelloworldClient)
add_dependencies(my_client someipGenHelloworld)
```

**Build:**

```bash
cmake -B build -S .
cmake --build build
```

Output at configure time:

```
-- someip_generate: helloworld → .../build/generated
-- Configuring done
```

Output at build time:

```
[ 20%] someip-gen: generating SOME/IP code for helloworld
  Parsing helloworld.fidl …
  Validating proto messages …
  Checking protoc …
  Running protoc on helloworld.proto …
  Generating server stub …
  Generating client proxy …
  Generating CMakeLists.txt …
  someip_generate: helloworld → HelloworldStub / HelloworldProxy [STATIC]
[ 20%] Built target someip_gen_helloworld
[ 40%] Building CXX object CMakeFiles/my_server.dir/app/server_main.cpp.o
[ 60%] Linking CXX executable my_server
[ 80%] Building CXX object CMakeFiles/my_client.dir/app/client_main.cpp.o
[100%] Linking CXX executable my_client
```

---

### Static libraries (multiple services)

Each service produces its own static library. Link each executable against only
the services it needs.

**Project layout:**

```
multi-service/
├── CMakeLists.txt
├── fidl/
│   ├── can/
│   │   ├── can.fidl
│   │   └── can.proto
│   ├── diag/
│   │   ├── diag.fidl
│   │   └── diag.proto
│   └── ota/
│       ├── ota.fidl
│       └── ota.proto
└── src/
    ├── server_main.cpp
    └── client_main.cpp
```

**`CMakeLists.txt`:**

```cmake
cmake_minimum_required(VERSION 3.16.5)
project(MultiServiceExample CXX)
set(CMAKE_CXX_STANDARD 17)

get_filename_component(CODEGEN_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../someip-codegen" ABSOLUTE)
list(APPEND CMAKE_MODULE_PATH "${CODEGEN_ROOT}/cmake")
include(SomeipCodegen)

build_static_someipgenlib()

someip_generate(
    FIDL       ${CMAKE_SOURCE_DIR}/fidl/can/can.fidl
    PROTO      ${CMAKE_SOURCE_DIR}/fidl/can/can.proto
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/generated_can
    TARGET     both
)

someip_generate(
    FIDL       ${CMAKE_SOURCE_DIR}/fidl/diag/diag.fidl
    PROTO      ${CMAKE_SOURCE_DIR}/fidl/diag/diag.proto
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/generated_diag
    TARGET     both
)

someip_generate(
    FIDL       ${CMAKE_SOURCE_DIR}/fidl/ota/ota.fidl
    PROTO      ${CMAKE_SOURCE_DIR}/fidl/ota/ota.proto
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/generated_ota
    TARGET     both
)

# Server needs all stub libs; include dirs propagate via PUBLIC target properties
add_executable(my_server src/server_main.cpp)
target_link_libraries(my_server PRIVATE CanStub DiagStub)
add_dependencies(my_server someipGenCan someipGenDiag )

# Client needs all proxy libs
add_executable(my_client src/client_main.cpp)
target_link_libraries(my_client PRIVATE CanProxy CanProxy)
add_dependencies(my_client someipGenCan someipGenDiag)
```

---

### Option B — Shared libraries

All components will be compiled into individual shared libraries, `lib<FIDL>Stub.so` and `lib<FIDL>Proxy.so`, where the first letter of FIDL is capitalized. Executables will link dynamically against these individual libraries.

**`CMakeLists.txt`:**

```cmake
cmake_minimum_required(VERSION 3.16.5)
project(MultiServiceShared CXX)
set(CMAKE_CXX_STANDARD 17)

get_filename_component(CODEGEN_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../someip-codegen" ABSOLUTE)
list(APPEND CMAKE_MODULE_PATH "${CODEGEN_ROOT}/cmake")
include(SomeipCodegen)

build_shared_someipgenlib()

# Step 1 — declare each service (same as before)
someip_generate(
    FIDL       ${CMAKE_SOURCE_DIR}/fidl/can/can.fidl
    PROTO      ${CMAKE_SOURCE_DIR}/fidl/can/can.proto
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/generated_can
    TARGET     both
)

someip_generate(
    FIDL       ${CMAKE_SOURCE_DIR}/fidl/diag/diag.fidl
    PROTO      ${CMAKE_SOURCE_DIR}/fidl/diag/diag.proto
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/generated_diag
    TARGET     both
)

someip_generate(
    FIDL       ${CMAKE_SOURCE_DIR}/fidl/ota/ota.fidl
    PROTO      ${CMAKE_SOURCE_DIR}/fidl/ota/ota.proto
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/generated_ota
    TARGET     both
)

# Step 3 — link executables
# Include directories are propagated automatically via PUBLIC target properties.
# No need to list generated_can, generated_diag, etc. manually.
# The target link naming is based on <FIDL Inteface>Stub or <FIDL Inteface>Proxy, with the first character capitalized.
# Dependencies naming is based on someipGen<FIDL Inteface>, with the first character capitalized.
add_executable(my_server src/server_main.cpp)
target_link_libraries(my_server PRIVATE CanStub DiagStub)
add_dependencies(my_server someipGenCan someipGenDiag)

add_executable(my_client src/client_main.cpp)
target_link_libraries(my_client PRIVATE CanProxy DiagProxy)
add_dependencies(my_client someipGenCan someipGenDiag)
```

**What gets built:**

```
build/
├── generated_can/
│   └── ...
├── generated_diag/
│   └── ...
├── generated_ota/
│   └── ...
├── libCanServiceProxy.so.1.0.0      ← Can proxy objects shared library
├── libCanServiceProxy.so.1          → libCanServiceProxy.so.1.0.0
├── libCanServiceProxy.so            → libCanServiceProxy.so.1
├── libCanServiceStub.so.1.0.0       ← Can stub objects shared library
├── libCanServiceStub.so.1           → libSomeipProxy.so.1.0.0
├── libCanServiceStub.so             → libSomeipProxy.so.1
├── ...
├── ...
├── my_server
└── my_client
```

**Runtime:** copy or install `lib<FIDL>Stub.so` and `lib<FIDL>Proxy.so` alongside
your executables, or set `LD_LIBRARY_PATH` at runtime:

```bash
export LD_LIBRARY_PATH=./build:$LD_LIBRARY_PATH
./build/my_server &
./build/my_client
```

---

### `someip_generate()` argument reference

```cmake
someip_generate(
    FIDL            path/to/service.fidl     # required
    PROTO           path/to/service.proto    # optional — auto-resolved from FIDL import
    OUTPUT_DIR      path/to/output/dir       # optional — defaults to build/generated_<stem>
    TARGET          both                     # server | client | both  (default: both)
    PROTOC          /path/to/protoc          # optional — defaults to protoc in PATH
    DEFAULT_TIMEOUT 5000                     # optional — ms, default timeout for sync calls
)
```
---

## 11. CLI reference

```
someip-gen [OPTIONS]

Options:
  --fidl PATH                     .fidl file  [required]
  --proto PATH                    .proto file. Auto-resolved from FIDL import if omitted.
  --proto-dir PATH                Extra directory to search for the imported proto file.
  --output PATH                   Output directory.  [default: generated]
  --target [server|client|both]   Which side(s) to generate.  [default: both]
  --cmake / --no-cmake            Generate CMakeLists.txt.  [default: --cmake]
  --protoc TEXT                   protoc binary.  [default: protoc]
  --skip-protoc                   Skip running protoc.
  --default-timeout INTEGER       Response timeout (ms) for sync/async calls.  [default: 3000]
  --generic / --no-generic        Include optional generic diagnostics.  [default: --generic]
  --max-payload-size INTEGER      Serialized payload limit in bytes.  [default: 4096]
  -v, --verbose
  --help
```

---

## 12. FIDL syntax reference

### Top-level structure

```
import <filename>.proto          ← required, exactly one

interface <ServiceName> {
    service_id  = 0xXXXX         ← SOME/IP service ID (hex)
    instance_id = 0xXXXX         ← SOME/IP instance ID (hex)

    method <n>    { … }
    broadcast <n> { … }
}
```

### Method

```
method <n> {
    someip { method_id 0xXXXX  <asynchronous|synchronous|fire_and_forget> }
    in  { proto <RequestMessage>  }   ← optional: omit for no request payload
    out { proto <ResponseMessage> }   ← required for async/sync, forbidden for f&f
}
```

#### Kind rules for method

The kind keyword is **required**. Omitting it is a parse error.

| Kind | `in {}` | `out {}` | Client call | Server override |
|---|---|---|---|---|
| `asynchronous` | optional | required | `<M>([req])` + `on<M>Response()` callback | `on<M>Request([req], ctx)` — call `ctx->reply()` |
| `synchronous` | optional | required | `<M>Sync([req], out[, timeout])` returns `bool` | `on<M>Request([req], ctx)` — call `ctx->reply()` |
| `fire_and_forget` | optional | forbidden | `<M>([req])` | `on<M>Request([req])` — no reply |

When `in {}` is omitted, the `[req]` parameter disappears from both the call site and
the server override:

```cpp
// FIDL: in{} present          → void callGetTemp(const GetTempRequest& req)
// FIDL: in{} absent           → void callGetStatus()

// FIDL: in{} + sync            → bool callGetCalibSync(req, out[, timeout])
// FIDL: no in{} + sync         → bool callGetVersionSync(out[, timeout])

// FIDL: in{} + f&f             → void sendLog(const LogRequest& req)
// FIDL: no in{} + f&f          → void sendPing()
```

#### Timeout for synchronous methods

Timeout is **not declared in the FIDL**. It is the C++ default argument value set at
generation time via `--default-timeout` (default: 5000 ms). Per call-site, callers
can always pass an explicit `std::chrono::milliseconds` value to override.

### Broadcast

```
broadcast <n> {
    someip { event_id 0xXXXX  event_group_id 0xXXXX }
    out { proto <EventMessage> }
}
```
#### Kind rules for event

| `in {}` | `out {}` | Client override | Server call |
|---|---|---|---|
| forbidden | required | `on<M>([req])` callback | `<M>([req])` call to notify |

### Complete example (Calculator.fidl)

```
import calculator.proto

interface Calculator {
    service_id  = 0x1234
    instance_id = 0x0001

    // Async with payload
    method add {
        someip { method_id 0x0001  asynchronous }
        in  { proto AddRequest  }
        out { proto AddResponse }
    }

    // Sync with payload — blocks, default timeout
    method divide {
        someip { method_id 0x0002  synchronous }
        in  { proto DivideRequest  }
        out { proto DivideResponse }
    }

    // Async without payload — callGetStatus(), no args
    method getStatus {
        someip { method_id 0x0003  asynchronous }
        out { proto StatusResponse }
    }

    // Sync without payload — callGetVersionSync(out[, timeout])
    method getVersion {
        someip { method_id 0x0004  synchronous }
        out { proto VersionResponse }
    }

    // F&F with payload — sendLog(request)
    method log {
        someip { method_id 0x0005  fire_and_forget }
        in  { proto LogRequest }
    }

    // F&F without payload — sendPing(), no args
    method ping {
        someip { method_id 0x0006  fire_and_forget }
    }

    broadcast onValueChanged {
        someip { event_id 0x8001  event_group_id 0x0001 }
        out { proto ValueChangedEvent }
    }
}
```

### Proto file requirements

- Must have a `package` declaration — this becomes the C++ namespace.
- Every message name referenced in any `in {}` or `out {}` block must exist in the proto file.
- `fire_and_forget` methods with no `out {}` do not need a response message in the proto.
- Methods with no `in {}` do not need a request message in the proto.

---

## 13. Running Examples

### Directly Compile via Cmake
```bash
cd examples/hello-world
mkdir -p build && cd build
cmake ..
make
```
The fidl and proto code will be auto-generated during the CMake configuration.

### Runtime Setup
Ensure routingmanagerd is running in the background according to the vsomeip setup procedure.

### Run Applications

Start the server:
```bash
 ./helloworld_server_app
 ```
Start the client (in a separate terminal):
```bash
./helloworld_client_app
```

Examples output
### Server
```bash
[Server] Received Hello
[Server] Send Alive broadcast
[Server] Received request without payload
[Server] Received FireandForget: This Fire and forget from client
[Server] Received synchronous request: Hello from sync request
[Server] Simulating successful synchronous response
[Server] Received synchronous request:
[Server] Simulating failed synchronous response (timeout)
```

### Client
```bash
[Client] Sending Hello
[Client] Status received: Im alive 1
[Client] Response result: Hello world
[Client] Sending request without payload …
[Client] Response for no-payload method: This is without payload
[Client] Sending fire and forget …
[Client] Sending synchronous request (default timeout)
[Client] Sync response (default): Hello from sync request from sync response
[Client] Sending synchronous request (1500 ms timeout) Expected fail
[Client] Sync request failed or timed out (custom)
[Client] Stopping
```
---

## 14. Troubleshooting

**`someip-gen: command not found`**
The venv is not active. Run `source .venv/bin/activate`.

**`protoc not found`**
Install with `apt install protobuf-compiler` / `brew install protobuf`,
or pass `--skip-protoc` if the `.pb` files already exist.

**`ProtoValidationError: message 'XyzRequest' not found`**
A message name in the FIDL `in {}` / `out {}` block does not exist in the proto file.
Check spelling — message names are case-sensitive.

**`SyntaxError: … is missing a kind declaration`**
A method `someip {}` block is missing `asynchronous`, `synchronous`, or `fire_and_forget`.
Every method must declare its kind explicitly.

**`SyntaxError: … is declared fire_and_forget but has an 'out' block`**
Remove the `out {}` block. Fire-and-forget methods have no response.

**`SyntaxError: … is declared asynchronous but has no 'out' block`**
Add an `out { proto <ResponseMessage> }` block, or change the kind to `fire_and_forget`.

**`proto_package is not set`**
`parse_and_enrich()` was not called before rendering templates. This is an internal
error — the CLI calls it automatically.

**`jinja2.exceptions.TemplateNotFound`**
The `someip_gen/templates/` directory is missing. Re-run `pip install -e .`
from the repository root.

**Generated code does not compile — unknown type or namespace**
The C++ namespace comes from the proto `package` declaration. Verify the proto file
has a `package` line and that your `#include` path is correct.

**error: no declaration matches for method and event**
Avoid declaring the proto variable name and the FIDL method name with the same name and casing.

**Sub-service 0x1234 uses reserved last-nibble range 0x0–0x4. User-defined services must have last nibble >= 0x5.**
The last nibble from 0x0000 -0x0004 are allocated for generic interface service id, refer to 5G someip concept. 
