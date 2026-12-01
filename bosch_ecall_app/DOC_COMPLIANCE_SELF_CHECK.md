# Quectel 文档符合性自检

本文按 Quectel eCall、Voice、Audio、Cellular Network Information、Data Call 开发文档，以及 SDK `sample` 代码，对 `bosch_ecall_app` 当前实现做自检。

## 1. eCall Callback 限制

文档要求：eCall API supports multi-threaded calls, but cannot be called in any callback function；同时 eCall state reporting callback 不应处理 blocking task。

当前实现：

- `ecall_event_cb()` 只判断 `msdupdate` 并提交 worker 任务。
- `ecall_ims_send_msd_cb()` 只提交 PULL MSD worker 任务。
- `ecall_status_cb()`、`voice_call_cb()`、`voice_service_error_cb()` 只提交日志任务或设置退出 flag。
- 真正调用 `ql_voice_ecall_ims_send_msd()` 和 `ql_voice_ecall_update_msd()` 的位置在 `ecall_worker_main()` 所在线程。
- callback 入队使用 `pthread_mutex_trylock()`，不在 callback 内等待 mutex 或写日志文件。
- PULL MSD / MSD update 使用独立 high-priority queue，普通日志使用 log queue，worker 优先处理 high-priority queue。

结论：符合文档 callback 限制。

剩余风险：极端情况下 high-priority queue mutex 忙或 high-priority queue 满时，PULL/UPDATE 仍可能入队失败；程序会单独统计 critical drop count。对 FYP MVP 可接受，但真正救援系统需要进一步改成可证明不丢的实时/lock-free/持久化事件通道。

## 2. SIM / USIM 检查

文档和 sample 显示 SIM API 可通过 `ql_sim_get_card_info()` 读取 card/app/PIN 状态；sample header 注明当前只支持一个 active slot，应使用 `QL_SIM_SLOT_1`。

当前实现：

- 拨号前默认调用 `wait_for_sim_ready()`。
- 调用 `ql_sim_init()`。
- 循环调用 `ql_sim_get_card_info(QL_SIM_SLOT_1, &info)`。
- 检查 card state 是否 `present`。
- 检查 3GPP app state 是否 `ready`。
- 检查 PIN1 是否 `disabled` 或 `enabled_verified`。
- 结束时调用 `ql_sim_deinit()`。

结论：符合 SIM sample 的基本检查路径。没有 SIM、eSIM 未配置、PIN/PUK blocked 时，日志会明确显示 `SIM not ready`。

## 3. Network / IMS 检查

Cellular 文档提供 voice/data/IMS registration status API。

当前实现：

- `ql_nw_init()` 后查询：
  - `ql_nw_get_voice_reg_status()`
  - `ql_nw_get_data_reg_status()`
  - `ql_nw_get_ims_reg_status()`
- test eCall 要求 voice full service。
- emergency eCall 允许 voice full 或 limited service。
- `--require-ims` 打开时要求 IMS registered。
- 默认 CS eCall 路径会要求 voice RAT 属于 GSM/UMTS-family，因为 eCall 文档写明 AG590E/AG590H eCall 测试只支持 GSM 或 UMTS。
- `--require-ims` 明确表示本次是 NG-eCall/IMS 测试路径，不套用 CS eCall 的 GSM/UMTS RAT 判断。
- 日志记录 voice/data/IMS API 返回值和注册状态。

结论：符合当前 eCall 拨号前的 readiness 检查需求。

限制：程序不主动执行 AT+QNWPREFCFG 强制 GSM，也不主动建立 data call；这些属于测试环境配置或后续 NG-eCall 数据承载扩展。

## 3.1 Emergency Skip 保护

`--skip-sim-check`、`--skip-network-check`、`--skip-audio-init` 对实验室调试有用，但不适合真实 emergency eCall。

当前实现：

- `--dial --emergency --confirm-emergency` 下，如果同时使用任何 `--skip-*`，程序会拒绝运行。
- 只有显式加入 `--lab-override` 才允许 emergency 模式跳过检查。

结论：避免把实验室调试参数误用于真实 emergency eCall。

## 4. Audio / Voice 初始化

Audio 文档和 sample 提供 `ql_audio_init()` / `ql_audio_deinit()`；Voice/eCall sample 提供 `ql_voice_init()`、callback 注册、eCall config、dial 流程。

当前实现：

- 默认拨号前调用 `ql_audio_init()`，退出时调用 `ql_audio_deinit()`。
- 调用 `ql_voice_init()`，退出时调用 `ql_voice_deinit()`。
- `ql_audio_init()` 和 `ql_voice_init()` 均有重试和成功日志。
- callback 注册有短重试，避免 service not ready 导致一次失败后直接退出。

结论：初始化链路与 sample/API 用法一致。

限制：未设置具体麦克风、扬声器、增益、回声等音频路径参数，需要在真实 EVK/车载音频链路上验证。当前 include 沿用 audio sample 的 `ql_audio_pcm.h` / `ql_audio_cfg.h`；remote EVK 编译时必须确认这两个 header 声明 `ql_audio_init()` / `ql_audio_deinit()`，否则按真实 SDK 改为 `ql-sdk/ql_audio.h`。

## 5. eCall Config

文档中的 `ql_voice_ecall_config_t` 包括 enable、voice_mute、mode、report_event、standard、timer/redial、use SIM number 等配置项。文档说明配置重启后不会保存。

当前实现每次启动拨号前调用 `ql_voice_ecall_set_config()`，设置：

- `enable = 1`
- `voice_mute = 1`，MSD 传输期间静音，符合文档默认值
- `mode = QL_VOICE_ECALL_MODE_NORMAL`
- `report_event = 1`
- `standard = 0`，EU eCall
- `ecall_use_sim_num = 0`，使用 `ql_voice_ecall_dial()` 输入号码，不从 SIM FDN/SDN 取号码

结论：当前 config 满足 EU eCall MVP 的核心需求，并避免 test number 被 SIM FDN/SDN 设置覆盖。

限制：T1/T2/T3/T5/T6/T7/T9/T10、fail/drop redial、redial duration 仍使用模块默认值。若 eCall tester 或标准测试要求固定 timer/redial 策略，应增加命令行配置或测试专用配置。

## 6. MSD 编码

当前实现复用 `sample/ecall_msd` 的 `ql_msd_encode()`，避免手写 bit-level 编码。

当前 MSD 字段：

- version 2
- message identifier 1
- automatic/manual activation
- test/emergency flag
- position trust flag
- M1 passenger vehicle
- VIN
- propulsion type
- timestamp
- WGS-84 latitude/longitude，单位为 degrees * 3600000
- direction，2 degree resolution
- optional passenger count

结论：MSD 编码路径与官方 sample 一致。

本项目在 sample 编码路径外增加了输入防护：optional OID/data 的空指针和编码后
长度会在写入前校验，禁止超过 140-byte MSD 上限；主机回归测试同时固定 Quectel
reference byte vector，确保这些边界修复没有改变正常编码结果。

限制：未填 recent vehicle location N1/N2，MSD update 当前复用已编码 MSD，没有重新读取 GNSS/CAN。

## 7. Dial / PULL / UPDATE

当前实现：

- `dial_ecall()` 填写 `ql_voice_ecall_info_t` 并调用 `ql_voice_ecall_dial()`。
- NG-eCall PULL callback 收到 `trans_id` 后由 worker 调用 `ql_voice_ecall_ims_send_msd()`。
- PSAP request update 时，若启用 `--auto-update-msd`，由 worker 调用 `ql_voice_ecall_update_msd()`。

结论：Classic eCall 初始 MSD、NG-eCall PULL MSD、MSD update 的 API 链路已覆盖。

限制：PULL/UPDATE 需要真实 IMS/NG-eCall 测试平台验证；当前不能只靠本地 dry run 证明 PSAP 侧行为。

## 8. Proposal 对照

已覆盖：

- Classic eCall API 主流程
- NG-eCall PULL MSD API
- automatic/manual 标志
- MSD push/pull/update API 链路
- GNSS/SIM/network/audio/voice/eCall 初始化和日志

未完成或需硬件验证：

- SOME/IP 或 gRPC network-capable interface
- CAN/IMU/airbag/SOS 真实触发输入
- 真实 PSAP/eCall tester 联调
- 音频路径和通话质量
- 标准 timer/redial 测试
- MSD update 前重新采集车辆状态
- Data Call/APN 数据链路扩展

结论：当前代码适合作为 eCall core prototype / NAD-side MVP，但还不能宣称完整满足 FYP proposal 的所有目标。

## 9. 建议测试顺序

1. 在真实 QuecOpen SDK 环境执行 `make clean && make`。
2. 执行 MSD dry run，确认 `MSD length` 和 `MSD hex`。
3. 执行 GNSS dry run，确认 GNSS fix 或 unknown position fallback。
4. 不插 SIM 测一次，确认停在 `SIM not ready`。
5. 插 SIM/eSIM 后测 SIM ready 和 network ready；CS eCall 测试时确认 voice RAT 为 GSM/UMTS-family。
6. 使用 test number 执行 test eCall，确认 `ql_voice_ecall_dial ret=0`。
7. 在支持 NG-eCall 的测试平台上验证 PULL MSD callback 和 `ql_voice_ecall_ims_send_msd ret=0`。
8. 开启 `--auto-update-msd` 验证 PSAP request update。
9. 同时抓应用 log 和 `logcat -v time | grep -i ecall`。
