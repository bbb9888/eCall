# Bosch eCall App 开发文档

## 1. 项目定位

`bosch_ecall_app` 是正式项目代码目录，`sample` 目录只作为 QuecOpen SDK API 示例和参考，不建议直接在 `sample` 里面改项目代码。

本项目目标是做一个 eCall IVS 侧原型：

- 生成符合 EN 15722 思路的 MSD（Minimum Set of Data）。
- 从命令行或 GNSS 获取车辆位置、方向、VIN、乘员数等数据。
- 拨号前单独检查 SIM/USIM 是否 ready。
- 初始化网络、音频、语音和 eCall 相关 Quectel API。
- 发起测试 eCall 或紧急 eCall。
- 接收 eCall 事件、MSD 发送状态、语音通话状态、服务错误。
- 支持 NG-eCall PULL MSD：PSAP 请求 MSD 时，应用调用 `ql_voice_ecall_ims_send_msd()` 返回 MSD。
- 支持可选 MSD 更新：PSAP 请求更新时，应用调用 `ql_voice_ecall_update_msd()`。
- callback 内不直接调用任何 Quectel eCall API，而是交给独立 worker 线程处理。
- 输出测试日志，方便和 `logcat` 一起作为实验记录。

## 2. 与开发文档的对应关系

我对照的主要 Quectel 文档包括 eCall、Voice、Audio、Cellular Network Information、Data Call，以及 SDK `sample` 代码。核心对应关系如下。

| 文档要求 / 图示流程 | 本项目实现 |
| --- | --- |
| eCall service framework：APP 通过 eCall API 与 eCall service/QMI 交互 | `src/main.c` 直接调用 `ql_voice_*` / `ql_voice_ecall_*` API |
| eCall process flow：事故/人工触发后，IVS 获取位置、生成 MSD、发起呼叫、发送 MSD、进入语音通话 | 命令行或 GNSS 作为触发输入；`build_msd()` 生成 MSD；`dial_ecall()` 发起呼叫；回调接收状态 |
| `ql_voice_init()` 初始化 voice service | `init_voice_service()` 带重试调用 |
| `ql_voice_ecall_set_config()` 设置 eCall | `configure_ecall_runtime()` 设置 enable、voice_mute、normal mode、event report、EU standard、使用 dial 输入号码 |
| `ql_voice_ecall_dial()` 拨打 eCall | `dial_ecall()` 填写 `ql_voice_ecall_info_t` 后调用 |
| `ql_voice_ecall_hangup()` 挂断 | `--hangup-on-exit` 下退出时调用 |
| `ql_voice_ecall_update_msd()` 更新 MSD | `--auto-update-msd` 且 PSAP 请求更新时，由 worker 线程调用 |
| `ql_voice_ecall_set_event_cb()` 接收事件 | `register_voice_callbacks()` 注册 `ecall_event_cb()` |
| `ql_voice_ecall_set_status_cb()` 接收 MSD 发送状态 | `register_voice_callbacks()` 注册 `ecall_status_cb()` |
| `ql_voice_ecall_set_ims_send_msd_cb()` + `ql_voice_ecall_ims_send_msd()` 处理 NG-eCall PULL MSD | `ecall_ims_send_msd_cb()` 收到 `trans_id` 后只入队，worker 调用 `send_pull_msd_response()` |
| Voice 文档要求 voice callback / service error callback | 注册 `ql_voice_set_call_cb()` 和 `ql_voice_set_service_error_cb()` |
| SIM sample 提供 SIM card info 查询 | `wait_for_sim_ready()` 调用 `ql_sim_init()`、`ql_sim_get_card_info()`、`ql_sim_deinit()`，明确区分 SIM not ready 和 network not ready |
| Cellular 文档提供 voice/data/IMS 注册状态查询 | `wait_for_network_ready()` 查询 `ql_nw_get_voice_reg_status()`、`ql_nw_get_data_reg_status()`、`ql_nw_get_ims_reg_status()`，CS eCall 模式下额外检查 GSM/UMTS-family RAT |
| Audio 文档提供 `ql_audio_init()` | 拨号前默认调用 `init_audio_service()` |
| Data Call 文档用于 APN/data session | 当前 CS-eCall/voice eCall MVP 不主动建立 data call；若后续做外部云上传或更完整 NG-eCall 数据承载，再集成 data call |

## 2.1 与 FYP Proposal 的对应关系

Proposal 的目标页写的是“Realization of EU eCall”，核心目标包括：

- 支持 Classic eCall 和 Next-generation eCall。
- 处理 automatic / manual emergency call。
- 处理 MSD、PULL mode、PUSH mode。
- 通过 network-capable interface 暴露 eCall 功能，例如 SOME/IP 或 gRPC。
- 覆盖 EN 16062、EN 16072、EN 17184、EN 17240 及相关标准。

当前代码的完成度如下：

| Proposal 项 | 当前状态 |
| --- | --- |
| Classic eCall | 已按 Quectel eCall/Voice API 做出 test/emergency dial、MSD、状态回调、事件回调 |
| NG-eCall | 已补 NG-eCall PULL MSD callback + worker 线程调用 `ql_voice_ecall_ims_send_msd()`；仍需真实 IMS/NG-eCall 测试平台验证 |
| Automatic / manual | MSD 和拨号参数支持 automatic/manual；真实自动触发源例如 CAN/IMU 还未接入 |
| MSD push / pull | 初始 dial 携带 MSD；PULL callback 已自动响应；PSAP request update 可选调用 `ql_voice_ecall_update_msd()` |
| Network-capable interface | 尚未实现 SOME/IP/gRPC，这是距离完整 proposal 的主要缺口 |
| EN 标准符合性 | API 使用路径按 Quectel 文档走，但标准符合性必须靠 eCall tester、PSAP 模拟器、timer/redial/audio/MSD 测试报告确认 |

所以这版代码可以作为“eCall core prototype / NAD-side MVP”，但还不能宣称已经完整满足 proposal 的所有 primary objective。下一步最应该补的是 network-capable control interface，以及真实硬件上的 Classic/NG eCall 联调。

## 3. 代码结构

```text
bosch_ecall_app/
  Makefile
  README.md
  DEVELOPMENT_GUIDE.md
  config/
    ecall_app.example.conf
  include/
    msd_defines.h
  src/
    main.c
    msd_defines.c
```

- `src/main.c`：项目主程序，负责参数解析、GNSS、网络检查、音频初始化、voice/eCall 初始化、回调注册、拨号、日志。
- `src/msd_defines.c` 和 `include/msd_defines.h`：从 SDK `sample/ecall_msd` 复用的 MSD 编码器。这样可以保持和官方 sample 的 MSD bit-level 编码方式一致。
- `Makefile`：按 QuecOpen SDK 的 `sdk.mk` 风格组织编译。它会优先使用 `../sdk.mk`，也能识别当前工作区中作为兄弟目录导入的完整 SDK；如果 SDK 放在其它位置，可用 `make SDK_MK=/path/to/sdk.mk` 指定。
- `config/ecall_app.example.conf`：记录推荐运行参数。当前程序使用命令行参数，没有解析这个配置文件。

## 4. 主流程设计

### 4.1 参数解析

程序默认只做 dry run，不会拨号。这是故意设计的安全保护，因为 eCall/112 类功能不能因为误运行就发起真实呼叫。

关键参数：

- `--dial`：允许真正调用 `ql_voice_ecall_dial()`。
- `--test-number <number>`：测试 eCall 使用的号码；解析阶段会检查长度和字符，避免传入 `ql_voice_ecall_info_t` 前被静默截断。
- `--emergency --confirm-emergency`：真实紧急 eCall 必须两个参数同时出现。
- `--use-gnss`：用模块 GNSS 获取位置。
- `--sim-timeout <sec>`：拨号前等待 SIM/USIM ready 的时间。
- `--require-ims`：要求 IMS 注册后再拨号，并把本次测试视为 NG-eCall/IMS 测试路径。
- `--skip-sim-check`：仅用于已确认 SIM/eSIM 状态的实验场景。
- `--lab-override`：只用于实验室强制覆盖；真实 emergency eCall 下不应跳过 SIM/network/audio 检查。
- `--auto-update-msd`：PSAP 请求更新 MSD 时自动调用 `ql_voice_ecall_update_msd()`。
- `--disable-pull-msd-response`：调试 NG-eCall PULL 时禁止自动发送 MSD。
- `--log-file <path>`：把应用层关键事件写入文件。
- `--propulsion <type>`: accepts only the documented propulsion values and rejects unknown strings instead of silently mapping them.

如果使用真实 emergency eCall，即 `--dial --emergency --confirm-emergency`，程序默认禁止同时使用 `--skip-sim-check`、`--skip-network-check` 或 `--skip-audio-init`。只有显式加 `--lab-override` 才能覆盖，这是为了避免把实验室调试参数误用于真实 emergency 流程。

### 4.2 GNSS 与 MSD

`collect_gnss_position()` 调用：

1. `ql_gnss_init()`
2. `ql_gnss_reg_cb()`
3. `ql_loc_set_start_mode(QL_GNSS_HOT_START)`
4. `ql_gnss_start(1000, QL_GNSS_SUPL_MODE_STANDALONE)`
5. 等待 location callback
6. `ql_gnss_stop()`
7. `ql_gnss_deinit()`

如果拿到 GNSS fix，程序把纬度/经度转换成 MSD 要求的 `degrees * 3600000` 整数格式；如果 GNSS 超时，则保留命令行位置，或者用 unknown position。

`build_msd()` 负责填充：

- MSD version 2
- message identifier
- manual/automatic trigger flag
- test/emergency flag
- position trust flag
- M1 passenger vehicle
- VIN
- propulsion type
- timestamp
- location
- direction
- optional passenger count

然后调用 `ql_msd_encode()` 生成最终 140 bytes 以内的 MSD 二进制。

### 4.3 SIM、网络与音频

拨号前默认先检查 SIM：

1. `ql_sim_init()`
2. `ql_sim_get_card_info(QL_SIM_SLOT_1, &info)`
3. 检查 card state 是否 `present`
4. 检查 3GPP app state 是否 `ready`
5. 检查 PIN1 是否 `disabled` 或 `enabled_verified`
6. `ql_sim_deinit()`

这样远程 EVK 没插 SIM、eSIM 未配置、PIN1 未解锁、PUK/PIN blocked 时，会明确停在 `SIM not ready`，而不是只显示 `Network not ready`。

拨号前默认先检查网络：

- 测试 eCall 要求 voice service full registration。
- 紧急 eCall 允许 full 或 limited service。
- 如果加了 `--require-ims`，还要求 IMS registered。
- 日志会记录 voice/data/IMS 查询 API 的返回值和注册状态，避免 IMS API 不可用、未注册、或 voice registration 失败时只看到模糊的 `Network not ready`。
- eCall 文档写明 AG590E/AG590H eCall 测试只支持 GSM 或 UMTS。默认 CS eCall 路径会拒绝 LTE/NR5G 等 RAT；如果是 NG-eCall/IMS 测试，应显式使用 `--require-ims`，不要把 CS eCall 和 NG-eCall 条件混在一起判断。

音频方面，程序默认调用 `ql_audio_init()`，保证 audio service 先起来。音频通道、增益、麦克风/扬声器路径还需要在真实板子上按硬件连接进一步验证。

当前代码沿用 audio sample 的 include 方式：`ql_audio_pcm.h` 和 `ql_audio_cfg.h`。remote EVK 编译时必须确认这两个 header 声明了 `ql_audio_init()` / `ql_audio_deinit()`；如果真实 SDK 只在 `ql-sdk/ql_audio.h` 里声明，则应按 EVK SDK 调整 include。

### 4.4 Voice/eCall 初始化

程序调用 `ql_voice_init()` 后注册：

- `ql_voice_set_call_cb()`
- `ql_voice_ecall_set_event_cb()`
- `ql_voice_ecall_set_status_cb()`
- `ql_voice_ecall_set_ims_send_msd_cb()`
- `ql_voice_set_service_error_cb()`

`ql_voice_init()`、callback 注册和 eCall config 都有短重试和成功日志。这样符合 Quectel API 可能返回 service not ready 的语义，也方便在测试报告里证明初始化链路已经完成。

随后 `configure_ecall_runtime()` 调用 `ql_voice_ecall_set_config()`：

- enable = 1
- voice_mute = 1，即 MSD 传输期间按 Quectel 默认/推荐行为静音
- mode = normal
- report_event = 1
- standard = 0，即 EU eCall
- ecall_use_sim_num = 0，即 test eCall 使用 `ql_voice_ecall_dial()` 传入的号码，而不是 SIM FDN/SDN 号码

### 4.5 Callback / Worker 线程

Quectel eCall Development Guide 明确写着：eCall API 支持多线程调用，但不能在任何 callback function 中调用。文档还提醒不要在 eCall state reporting callback 中处理 blocking task。

因此本项目采用 callback + worker 模型：

1. callback 只复制必要数据，并把任务放进 worker queue。
2. `eCall worker` 线程从队列取任务。
3. 日志写文件、PULL MSD 发送、MSD update 都在 worker 线程里执行。
4. 退出时先停止并 join worker，等队列里的任务处理完，再 `ql_voice_deinit()`。

所有 callback 任务都用非阻塞方式入队，避免 callback 等待 mutex 或日志 I/O。PULL MSD 和 MSD update 使用独立 high-priority queue，普通日志使用 log queue；worker 优先处理 high-priority queue。这样普通日志不会挤掉 PULL/UPDATE 任务，也不会违反“callback 内不能调用 eCall API”的限制。

剩余风险仍然存在：如果 callback 入队瞬间 mutex 正忙，或 high-priority queue 自身满了，关键任务仍可能失败。程序会单独记录 critical drop count。对 FYP MVP 可接受；真正救援系统应继续升级为可证明不丢的 RT/lock-free/持久化事件通道。

### 4.6 Dial / PULL / UPDATE

`dial_ecall()` 把 MSD、类型、trigger flag、test number 放进 `ql_voice_ecall_info_t`，然后调用 `ql_voice_ecall_dial()`。这一步不是在 callback 里执行。

为了支持文档里的 NG-eCall PULL MSD 图示流程，程序会把最新编码的 MSD 保存在 `g_last_msd`。当 `ecall_ims_send_msd_cb(trans_id)` 收到 PSAP PULL 请求时：

1. callback 把 `trans_id` 放进 worker queue。
2. worker 从 `g_last_msd` 复制 MSD。
3. worker 调用 `ql_voice_ecall_ims_send_msd(trans_id, msd, msd_len)`。
4. worker 把返回值写入日志。

如果事件回调里 `event->msdupdate == QL_VOICE_ECALL_EVENT_MSDUPDATE_PSAP_REQURE_UPDATE_MSD`，并且启动参数包含 `--auto-update-msd`，callback 只提交 update 任务，worker 调用 `ql_voice_ecall_update_msd()`。这里使用当前已编码的 MSD；后续若接入 CAN 或传感器，可以在更新前重新采集数据并重新编码。

## 5. 为什么这样写

- **不改 sample**：sample 是官方 API 演示，保留原样方便对照文档和排错；正式项目独立出来更清晰。
- **dry run 默认**：避免误触发真实 eCall。
- **复用官方 MSD encoder**：MSD 是 bit-level 编码，手写容易出错，复用 sample 可以最大限度保持一致。
- **先检查 SIM，再检查网络，再拨号**：SIM/eSIM 问题和网络注册问题分开记录，减少 `ql_voice_ecall_dial()` 因 service not ready 失败的概率，也能在日志里看到 SIM、voice/data/IMS 状态。
- **PULL MSD 自动响应**：eCall 文档里的 NG-eCall PULL 流程要求收到 callback 后发送 MSD，但 eCall API 又不能在 callback 中调用，所以项目用 worker 线程实现这个闭环。
- **MSD update 做成可选**：真实环境里 PSAP 请求更新时可能需要重新采集定位/车辆状态；当前 MVP 使用现有 MSD 自动更新，作为 API 链路验证。
- **日志文件独立于 logcat**：Quectel API 内部日志在 `logcat`，项目应用层状态也需要自己的测试证据。

## 6. 测试方法

### 6.1 编译

在真实 QuecOpen SDK 环境中：

```sh
cd bosch_ecall_app
make clean
make
```

如果 SDK 不在默认位置，可显式指定：

```sh
make SDK_MK=/path/to/sdk.mk
```

If the project path contains spaces, the Makefile fails early before including
the SDK makefile, because the Quectel SDK build flags cannot reliably quote
those paths.

GNSS 依赖 SDK 的 location library，当前 Makefile 已额外链接 `-lql_location`。注意 Quectel SDK 自身的 makefile/toolchain flags 对带空格的路径不友好，建议在 Linux/EVK 编译环境中放到不含空格的目录。

纯 C 的 MSD encoder 可以先在开发机运行回归测试，不需要 Quectel runtime：

```sh
cmake -S tests -B build-host-tests
cmake --build build-host-tests
ctest --test-dir build-host-tests --output-on-failure
```

测试覆盖 Quectel reference vector、recent-location 边界、optional data
空指针/超长输入，以及 140-byte 输出边界后的 guard bytes。应用主程序仍必须使用
QuecOpen SDK 做 AArch64 交叉编译和 EVK 验证。

### 6.2 MSD dry run

```sh
./bosch_ecall_app --vin BSCHECALLTEST0001 --lat 52.5200 --lon 13.4050 --dir 45 --log-file ecall_test.log
```

期望结果：

- 打印 `MSD length=... bytes`。
- 打印 MSD hex。
- 不拨号。
- `ecall_test.log` 中有启动、MSD 长度、MSD hex、dry run 完成记录。

### 6.3 GNSS dry run

```sh
./bosch_ecall_app --use-gnss --gnss-timeout 60 --vin BSCHECALLTEST0001 --log-file ecall_test.log
```

期望结果：

- 有 GNSS fix 时，日志出现 accepted location。
- 没有 GNSS fix 时，程序不会崩溃，会使用命令行位置或 unknown position。

### 6.4 测试 eCall

```sh
./bosch_ecall_app --dial --test-number 112233 --use-gnss --vin BSCHECALLTEST0001 --log-file ecall_test.log
```

期望结果：

- SIM 检查显示 `SIM ready`。
- 网络检查显示 voice service ready；默认 CS eCall 路径下 voice RAT 应为 GSM/UMTS-family。
- `ql_audio_init()` 成功。
- `ql_voice_init()` 成功。
- callback 注册成功。
- `ql_voice_ecall_set_config ret=0`。
- `ql_voice_ecall_dial ret=0`。
- 后续日志出现 call records、eCall event、MSD status。

### 6.5 NG-eCall PULL MSD

如果测试平台/PSAP 模拟器支持 PULL MSD：

```sh
./bosch_ecall_app --dial --test-number 112233 --use-gnss --require-ims --vin BSCHECALLTEST0001 --log-file ecall_test.log
```

期望结果：

- 收到 `[ecall] PULL MSD requested, trans_id=...`。
- 紧接着出现 `ql_voice_ecall_ims_send_msd trans_id=... len=... ret=0`。

### 6.6 PSAP 请求 MSD update

```sh
./bosch_ecall_app --dial --test-number 112233 --use-gnss --auto-update-msd --vin BSCHECALLTEST0001 --log-file ecall_test.log
```

期望结果：

- 收到 `msd_update` 事件且值为 PSAP request。
- 日志出现 `ql_voice_ecall_update_msd reason=psap-request ... ret=0`。

### 6.7 logcat 对照

Quectel eCall 文档说明 eCall API 侧日志在 `logcat`。测试时建议同时抓：

```sh
logcat -v time | grep -i ecall
```

最终测试证据应包括：

- 应用日志 `ecall_test.log`
- `logcat` eCall/voice 相关日志
- 实际 PSAP/测试平台结果
- MSD hex 记录
- GNSS/网络注册状态记录

## 7. 当前限制与后续工作

当前代码可以覆盖 proposal 的软件核心：位置/MSD、蜂窝 eCall、voice/eCall callback、PULL MSD、MSD update、测试日志、安全触发保护。但要完成最终项目，还需要在真实硬件和系统集成上补齐或验证：

- 物理自动触发源，例如 CAN、IMU、碰撞检测输入。
- 手动 SOS 按键输入。
- Proposal 要求的 network-capable interface，例如 SOME/IP 或 gRPC。
- 麦克风、扬声器、音频路径、增益、回声等实车音频效果。
- 真实 SIM、网络、测试 PSAP 或 eCall tester 联调。
- eCall standard timer/redial 参数是否需要按测试规范进一步配置。
- MSD 更新时是否要重新读取 GNSS/CAN，而不是复用当前 MSD。
- 如果 proposal 要求云端、网页或额外数据链路，再集成 Data Call。
