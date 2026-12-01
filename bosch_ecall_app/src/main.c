#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

/*
 * Bosch eCall FYP MVP / Bosch eCall 毕设最小可行版本
 *
 * CN:
 * 这个文件是项目的主程序，负责把 proposal 中的 eCall 流程落到 Quectel
 * AG590E/AG590H QuecOpen SDK 上。它完成 MSD 构建、SIM/网络/音频/语音初始化、
 * eCall 配置、测试/紧急 eCall 拨号，以及 PSAP 请求 PULL MSD 或更新 MSD 时的
 * 响应逻辑。
 *
 * EN:
 * This file is the main application for the FYP eCall prototype. It maps the
 * proposal-level eCall workflow onto the Quectel AG590E/AG590H QuecOpen SDK:
 * MSD construction, SIM/network/audio/voice readiness checks, eCall runtime
 * configuration, test/emergency dialing, and PSAP-triggered PULL/update MSD
 * handling.
 *
 * CN:
 * 一个非常重要的 Quectel 文档约束是：eCall API 支持多线程调用，但不能在任何
 * callback function 里调用。因此所有 voice/eCall callback 只做“轻量入队”，
 * 真正的 ql_voice_ecall_ims_send_msd()、ql_voice_ecall_update_msd() 等 API
 * 调用都放到 worker 线程中执行。
 *
 * EN:
 * A key Quectel requirement is that eCall APIs may be called from multiple
 * threads but must not be called inside callback functions. Therefore all
 * voice/eCall callbacks only enqueue small work items; actual eCall API calls
 * such as ql_voice_ecall_ims_send_msd() and ql_voice_ecall_update_msd() are
 * executed by the worker thread.
 */

#include <errno.h>
#include <ctype.h>
#include <getopt.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "ecall_core.h"
#include "msd_defines.h"
#include "ql-sdk/ql_type.h"
#include "ql-location/ql_gnss.h"
#include "ql_audio_pcm.h"
#include "ql_audio_cfg.h"
#include "ql-sdk/ql_nw.h"
#include "ql-sdk/ql_sim.h"
#include "ql-sdk/ql_voice.h"

#define APP_DEFAULT_VIN "BSCHECALLTEST0001"
#define APP_UNKNOWN_LATLON 0x7fffffff
#define APP_UNKNOWN_DIRECTION 0xff
#define APP_LOG_QUEUE_LEN 64
#define APP_CRITICAL_QUEUE_LEN 64
#define APP_PULL_QUEUE_RESERVE 8
#define APP_WORK_TEXT_LEN 256
#define APP_DEFAULT_MSD_UPDATE_TIMEOUT_MS 2500U
#define APP_DEFAULT_TEST_CALL_MAX_DURATION_SECONDS 180U
#define APP_DEFAULT_HANGUP_CONFIRMATION_TIMEOUT_SECONDS 15U
#define APP_MIN_TEST_CALL_MAX_DURATION_SECONDS 10U
#define APP_MAX_TEST_CALL_MAX_DURATION_SECONDS 3600U
#define APP_MIN_HANGUP_CONFIRMATION_TIMEOUT_SECONDS 1U
#define APP_MAX_HANGUP_CONFIRMATION_TIMEOUT_SECONDS 60U
#define APP_TERMINATION_POLL_INTERVAL_NS 100000000L

#if defined(__GNUC__)
#define APP_PRINTF_FORMAT(fmt_index, first_arg) __attribute__((format(printf, fmt_index, first_arg)))
#else
#define APP_PRINTF_FORMAT(fmt_index, first_arg)
#endif

#if defined(ECALL_CORE_LIBRARY_ONLY) && defined(__GNUC__)
#define APP_CLI_ONLY_UNUSED __attribute__((unused))
#else
#define APP_CLI_ONLY_UNUSED
#endif

static void app_log(const char *fmt, ...) APP_PRINTF_FORMAT(1, 2);
static void enqueue_ecall_log(const char *fmt, ...) APP_PRINTF_FORMAT(1, 2);

/*
 * CN:
 * callback 线程只能提交这些 work item。PULL MSD 和 UPDATE MSD 属于关键任务，
 * 会进入 high-priority queue；普通日志进入 log queue。
 *
 * EN:
 * Callback threads submit only these work items. PULL MSD and UPDATE MSD are
 * critical work and use the high-priority queue; normal callback logs use the
 * log queue.
 */
typedef enum
{
    APP_WORK_LOG = 1,
    APP_WORK_SEND_PULL_MSD,
    APP_WORK_UPDATE_MSD,
    APP_WORK_VOICE_STATE,
    APP_WORK_MSD_STATUS,
    APP_WORK_FAULT,
} app_work_type_t;

typedef struct
{
    pthread_mutex_t lock;
    pthread_cond_t cond;
    bool done;
    int platform_result;
    unsigned int references;
} app_work_completion_t;

typedef struct
{
    app_work_type_t type;
    uint32_t trans_id;
    int32_t value1;
    int32_t value2;
    int32_t value3;
    char source[ECALL_CORE_SOURCE_BUFFER_SIZE];
    char text[APP_WORK_TEXT_LEN];
    uint8_t msd[QL_VOICE_MAX_ECALL_MSD];
    uint32_t msd_len;
    app_work_completion_t *completion;
} app_work_item_t;

/*
 * CN:
 * app_config_t 是一次运行的完整配置，主要来自命令行参数。它故意把“是否拨号”、
 * “是否 emergency”、“是否要求 IMS”、“是否跳过检查”等安全相关开关显式保存，
 * 方便 validate 和日志记录。
 *
 * EN:
 * app_config_t stores the full runtime configuration, mainly parsed from CLI
 * arguments. Safety-sensitive choices such as dialing, emergency mode, IMS
 * requirement, and skipped checks are kept explicit for validation and logging.
 */
typedef struct
{
    bool dial;
    bool emergency;
    bool emergency_confirmed;
    bool automatic_activation;
    bool position_trusted;
    bool force_untrusted_position;
    bool has_latitude;
    bool has_longitude;
    bool has_direction;
    bool has_passengers;
    bool hangup_on_exit;
    bool use_gnss;
    bool skip_sim_check;
    bool skip_network_check;
    bool skip_audio_init;
    bool require_ims;
    bool auto_update_msd;
    bool disable_pull_msd_response;
    bool lab_override;
    int auto_trigger;
    int sim_timeout_sec;
    int gnss_timeout_sec;
    int network_timeout_sec;
    int32_t latitude;
    int32_t longitude;
    uint8_t direction;
    uint8_t passengers;
    char vin[18];
    char test_number[QL_VOICE_MAX_PHONE_NUMBER];
    char log_file[256];
    char propulsion[16];
} app_config_t;

/*
 * CN:
 * 全局状态分为四类：
 * 1. g_running/g_*_enabled 这类 C11 原子状态，用于 signal/callback/worker 间通信。
 * 2. GNSS 最新定位缓存，由 g_gnss_lock 保护。
 * 3. 最新已编码 MSD 缓存，由 g_msd_lock 保护，供 PULL/UPDATE MSD 使用。
 * 4. callback work queues，由 g_work_lock + g_work_cond 保护。
 *
 * EN:
 * Global state is grouped into four areas:
 * 1. C11 atomic flags for signal/callback/worker communication.
 * 2. Latest GNSS fix cache, protected by g_gnss_lock.
 * 3. Latest encoded MSD cache, protected by g_msd_lock, used for PULL/UPDATE MSD.
 * 4. Callback work queues, protected by g_work_lock + g_work_cond.
 */
_Static_assert(ATOMIC_BOOL_LOCK_FREE == 2,
               "signal-safe stop handling requires lock-free atomic bool");
static _Atomic bool g_running = true;
static _Atomic bool g_core_async_fault_pending = false;
static _Atomic int32_t g_core_async_fault_code = 0;
static bool g_gnss_fix_received = false;
static bool g_gnss_bearing_valid = false;
static double g_gnss_latitude = 0.0;
static double g_gnss_longitude = 0.0;
static float g_gnss_bearing = 0.0f;
static pthread_mutex_t g_gnss_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_msd_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t g_last_msd[QL_VOICE_MAX_ECALL_MSD] = {0};
static uint32_t g_last_msd_len = 0;
static _Atomic bool g_pull_msd_response_enabled = true;
static _Atomic bool g_auto_update_msd_enabled = false;
static FILE *g_log_fp = NULL;
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_work_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_work_cond = PTHREAD_COND_INITIALIZER;
static app_work_item_t g_log_queue[APP_LOG_QUEUE_LEN];
static app_work_item_t g_critical_queue[APP_CRITICAL_QUEUE_LEN];
static size_t g_log_head = 0;
static size_t g_log_tail = 0;
static size_t g_log_count = 0;
static size_t g_critical_head = 0;
static size_t g_critical_tail = 0;
static size_t g_critical_count = 0;
static bool g_work_stop = false;
static int g_log_drop_count = 0;
static int g_critical_drop_count = 0;

/*
 * Runtime state used by the reusable ecall_core_* API. The standalone CLI
 * leaves this state uninitialised and therefore keeps its original behaviour.
 */
static pthread_mutex_t g_core_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_core_update_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_core_cond = PTHREAD_COND_INITIALIZER;
static bool g_core_initialized = false;
static bool g_core_thread_running = false;
static bool g_core_cancel_requested = false;
static bool g_core_shutdown_requested = false;
static uint64_t g_core_next_operation_id = 1;
static uint64_t g_core_last_client_request_id = 0;
/* Immutable start request: retries must not be compared with later vehicle updates. */
static ecall_core_start_request_t g_core_request;
static ecall_core_status_t g_core_status;
static ecall_core_event_cb_t g_core_event_callback = NULL;
static void *g_core_event_user_data = NULL;
static bool g_core_allow_emergency = false;
static char g_core_approved_test_number[ECALL_CORE_PHONE_BUFFER_SIZE] = {0};
static _Atomic uint32_t g_core_msd_update_timeout_ms = APP_DEFAULT_MSD_UPDATE_TIMEOUT_MS;
static _Atomic uint32_t g_core_test_call_max_duration_seconds =
    APP_DEFAULT_TEST_CALL_MAX_DURATION_SECONDS;
static _Atomic uint32_t g_core_hangup_confirmation_timeout_seconds =
    APP_DEFAULT_HANGUP_CONFIRMATION_TIMEOUT_SECONDS;
static _Atomic bool g_core_callback_window = false;
static _Atomic uint32_t g_core_active_call_id = 0;
static _Atomic bool g_core_voice_end_observed = false;

static void core_handle_voice_state(uint32_t call_id,
                                    int32_t voice_state,
                                    int32_t end_reason,
                                    int32_t sip_code);
static void core_handle_msd_status(uint32_t call_id, int32_t platform_status);
static void core_handle_fault(int32_t platform_code,
                              const char *source,
                              const char *message);

/*
 * CN:
 * 统一日志出口。日志会同时写 stdout 和可选文件。因为 worker、主线程、callback
 * 都可能写日志，这里用 g_log_lock 序列化，避免多线程输出互相插入。
 *
 * EN:
 * Central logging function. It writes to stdout and optionally to a log file.
 * Because worker, main, and callback paths may all log, g_log_lock serializes
 * output and prevents interleaved log lines.
 */
static void app_log(const char *fmt, ...)
{
    char buffer[1024];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, ap);
    va_end(ap);

    pthread_mutex_lock(&g_log_lock);
    printf("%s\n", buffer);
    if (g_log_fp != NULL)
    {
        time_t now = time(NULL);
        fprintf(g_log_fp, "%ld %s\n", (long)now, buffer);
        fflush(g_log_fp);
    }
    pthread_mutex_unlock(&g_log_lock);
}

/*
 * CN:
 * 打开可选测试日志文件。文件采用 append 模式，方便多次 EVK 测试保留连续记录。
 *
 * EN:
 * Opens the optional test log file in append mode so repeated EVK runs can keep
 * a continuous diagnostic record.
 */
static int APP_CLI_ONLY_UNUSED open_log_file(const char *path)
{
    if (path == NULL || path[0] == '\0')
    {
        return QL_ERR_OK;
    }

    g_log_fp = fopen(path, "a");
    if (g_log_fp == NULL)
    {
        printf("Cannot open log file %s: %s\n", path, strerror(errno));
        return QL_ERR_FAILED;
    }

    app_log("log started: %s", path);
    return QL_ERR_OK;
}

/*
 * CN:
 * 关闭测试日志文件。这里也持有 g_log_lock，避免另一个线程正在 app_log() 时关闭文件。
 *
 * EN:
 * Closes the test log file while holding g_log_lock, preventing another thread
 * from closing the file during app_log().
 */
static void APP_CLI_ONLY_UNUSED close_log_file(void)
{
    pthread_mutex_lock(&g_log_lock);
    if (g_log_fp != NULL)
    {
        fclose(g_log_fp);
        g_log_fp = NULL;
    }
    pthread_mutex_unlock(&g_log_lock);
}

/*
 * CN:
 * 保存最近一次编码好的 MSD。NG-eCall PULL 或 PSAP 要求 update 时，callback
 * 不重新构造 MSD，而是通知 worker 使用这份最新缓存。
 *
 * EN:
 * Stores the latest encoded MSD. When NG-eCall PULL or a PSAP update request
 * arrives, callbacks do not rebuild the MSD; they ask the worker to reuse this
 * latest cached copy.
 */
static void store_last_msd(const uint8_t *msd, uint32_t msd_len)
{
    pthread_mutex_lock(&g_msd_lock);
    if (msd != NULL && msd_len <= sizeof(g_last_msd))
    {
        memcpy(g_last_msd, msd, msd_len);
        g_last_msd_len = msd_len;
    }
    else
    {
        memset(g_last_msd, 0, sizeof(g_last_msd));
        g_last_msd_len = 0;
    }
    pthread_mutex_unlock(&g_msd_lock);
}

/*
 * CN:
 * 从缓存复制 MSD 到调用者提供的 buffer。复制期间持锁，复制完成后释放锁，避免
 * 后续 ql_voice_ecall_* API 调用长期占用 g_msd_lock。
 *
 * EN:
 * Copies the cached MSD into the caller buffer. The lock is held only during
 * the copy, so later ql_voice_ecall_* API calls do not keep g_msd_lock held.
 */
static bool copy_last_msd(uint8_t *msd, uint32_t *msd_len)
{
    bool ok = false;

    if (msd == NULL || msd_len == NULL)
    {
        return false;
    }

    pthread_mutex_lock(&g_msd_lock);
    if (g_last_msd_len > 0 && g_last_msd_len <= QL_VOICE_MAX_ECALL_MSD)
    {
        memcpy(msd, g_last_msd, g_last_msd_len);
        *msd_len = g_last_msd_len;
        ok = true;
    }
    pthread_mutex_unlock(&g_msd_lock);

    return ok;
}

/*
 * CN:
 * 把二进制 MSD 打成 hex，便于报告截图、PSAP simulator 对比和后续问题复盘。
 *
 * EN:
 * Logs the binary MSD as hex, which is useful for report screenshots, PSAP
 * simulator comparison, and later debugging.
 */
static void log_msd_hex(const uint8_t *msd, uint32_t msd_len)
{
    char hex[(QL_VOICE_MAX_ECALL_MSD * 3) + 1];
    size_t offset = 0;
    uint32_t i;

    if (msd == NULL || msd_len == 0 || msd_len > QL_VOICE_MAX_ECALL_MSD)
    {
        return;
    }

    for (i = 0; i < msd_len && offset + 4 < sizeof(hex); i++)
    {
        int written = snprintf(hex + offset,
                               sizeof(hex) - offset,
                               "%02x%s",
                               (unsigned int)msd[i],
                               (i + 1 < msd_len) ? " " : "");
        if (written < 0 || (size_t)written >= sizeof(hex) - offset)
        {
            break;
        }
        offset += (size_t)written;
    }
    hex[sizeof(hex) - 1] = '\0';
    app_log("MSD hex=%s", hex);
}

static void copy_cstr(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0)
    {
        return;
    }

    if (src == NULL)
    {
        dst[0] = '\0';
        return;
    }

    (void)snprintf(dst, dst_size, "%s", src);
}

static void core_set_state(ecall_core_state_t state,
                           int32_t platform_code,
                           const char *detail)
{
    ecall_core_event_t event;
    ecall_core_event_cb_t callback;
    void *user_data;

    memset(&event, 0, sizeof(event));
    pthread_mutex_lock(&g_core_lock);
    if (!g_core_initialized)
    {
        pthread_mutex_unlock(&g_core_lock);
        return;
    }

    g_core_status.state = state;
    g_core_status.last_platform_code = platform_code;
    copy_cstr(g_core_status.detail, sizeof(g_core_status.detail), detail);
    event.type = ECALL_CORE_EVENT_STATE_CHANGED;
    event.status = g_core_status;
    callback = g_core_event_callback;
    user_data = g_core_event_user_data;
    pthread_mutex_unlock(&g_core_lock);

    if (callback != NULL)
    {
        callback(&event, user_data);
    }
}

static bool core_cancel_or_shutdown_requested(void)
{
    bool requested;

    pthread_mutex_lock(&g_core_lock);
    requested = g_core_cancel_requested || g_core_shutdown_requested;
    pthread_mutex_unlock(&g_core_lock);
    return requested;
}

static void core_handle_voice_state(uint32_t call_id,
                                    int32_t voice_state,
                                    int32_t end_reason,
                                    int32_t sip_code)
{
    ecall_core_event_t voice_event;
    ecall_core_event_t state_event;
    ecall_core_event_cb_t callback;
    void *user_data;
    bool state_changed = false;
    bool call_ended = false;

    memset(&voice_event, 0, sizeof(voice_event));
    memset(&state_event, 0, sizeof(state_event));

    pthread_mutex_lock(&g_core_lock);
    if (!g_core_initialized || !g_core_thread_running)
    {
        pthread_mutex_unlock(&g_core_lock);
        return;
    }

    if (g_core_status.call_id != 0 && g_core_status.call_id != call_id)
    {
        pthread_mutex_unlock(&g_core_lock);
        return;
    }
    g_core_status.call_id = call_id;
    switch ((QL_VOICE_STATE_E)voice_state)
    {
    case QL_VOICE_STATE_DIALING:
        g_core_status.voice_state = ECALL_CORE_VOICE_DIALING;
        if (g_core_status.state != ECALL_CORE_STATE_DIALING)
        {
            g_core_status.state = ECALL_CORE_STATE_DIALING;
            state_changed = true;
        }
        break;
    case QL_VOICE_STATE_ALERTING:
    case QL_VOICE_STATE_INCOMING:
    case QL_VOICE_STATE_WAITING:
    case QL_VOICE_STATE_SETUP:
        g_core_status.voice_state = ECALL_CORE_VOICE_RINGING;
        break;
    case QL_VOICE_STATE_ACTIVE:
    case QL_VOICE_STATE_HOLDING:
        g_core_status.voice_state = ECALL_CORE_VOICE_ACTIVE;
        if (g_core_status.state != ECALL_CORE_STATE_ACTIVE)
        {
            g_core_status.state = ECALL_CORE_STATE_ACTIVE;
            state_changed = true;
        }
        break;
    case QL_VOICE_STATE_END:
    {
        bool was_active = g_core_status.state == ECALL_CORE_STATE_ACTIVE;

        g_core_status.voice_state = ECALL_CORE_VOICE_ENDED;
        if (g_core_cancel_requested)
        {
            g_core_status.state = ECALL_CORE_STATE_CANCELLED;
            copy_cstr(g_core_status.detail,
                      sizeof(g_core_status.detail),
                      "voice call cancelled");
        }
        else if (was_active)
        {
            g_core_status.state = ECALL_CORE_STATE_COMPLETED;
            copy_cstr(g_core_status.detail,
                      sizeof(g_core_status.detail),
                      "voice call completed");
        }
        else
        {
            g_core_status.state = ECALL_CORE_STATE_FAILED;
            g_core_status.last_platform_code = end_reason;
            copy_cstr(g_core_status.detail,
                      sizeof(g_core_status.detail),
                      "voice call ended before becoming active");
        }
        state_changed = true;
        call_ended = true;
        break;
    }
    default:
        break;
    }

    voice_event.type = ECALL_CORE_EVENT_VOICE_CALL;
    voice_event.status = g_core_status;
    voice_event.end_reason = end_reason;
    voice_event.sip_code = sip_code;
    voice_event.platform_status = voice_state;
    if (state_changed)
    {
        state_event.type = ECALL_CORE_EVENT_STATE_CHANGED;
        state_event.status = g_core_status;
    }
    callback = g_core_event_callback;
    user_data = g_core_event_user_data;
    pthread_mutex_unlock(&g_core_lock);

    if (call_ended)
    {
        g_running = 0;
    }
    if (callback != NULL)
    {
        callback(&voice_event, user_data);
        if (state_changed)
        {
            callback(&state_event, user_data);
        }
    }
}

static void core_handle_msd_status(uint32_t call_id, int32_t platform_status)
{
    ecall_core_event_t event;
    ecall_core_event_cb_t callback;
    void *user_data;

    memset(&event, 0, sizeof(event));
    pthread_mutex_lock(&g_core_lock);
    if (!g_core_initialized || !g_core_thread_running)
    {
        pthread_mutex_unlock(&g_core_lock);
        return;
    }

    if (g_core_status.call_id != 0 && g_core_status.call_id != call_id)
    {
        pthread_mutex_unlock(&g_core_lock);
        return;
    }
    g_core_status.call_id = call_id;
    switch ((QL_VOICE_ECALL_MSD_TRANS_STATUS_E)platform_status)
    {
    case QL_VOICE_ECALL_MSD_TRANSMISSION_STATUS_SUCCESS:
    case QL_VOICE_ECALL_MSD_TRANSMISSION_OUTBAND_SUCCESS:
        g_core_status.msd_state = ECALL_CORE_MSD_SUCCEEDED;
        break;
    case QL_VOICE_ECALL_MSD_TRANSMISSION_STATUS_FAILURE:
    case QL_VOICE_ECALL_MSD_TRANSMISSION_OUTBAND_FAILURE:
        g_core_status.msd_state = ECALL_CORE_MSD_FAILED;
        break;
    case QL_VOICE_ECALL_MSD_TRANSMISSION_STARTED:
    case QL_VOICE_ECALL_MSD_TRANSMISSION_OUTBAND_STARTED:
        g_core_status.msd_state = ECALL_CORE_MSD_IN_PROGRESS;
        break;
    default:
        break;
    }

    event.type = ECALL_CORE_EVENT_MSD_TRANSFER;
    event.status = g_core_status;
    event.call_id = call_id;
    event.platform_status = platform_status;
    callback = g_core_event_callback;
    user_data = g_core_event_user_data;
    pthread_mutex_unlock(&g_core_lock);

    if (callback != NULL)
    {
        callback(&event, user_data);
    }
}

static void core_handle_fault(int32_t platform_code,
                              const char *source,
                              const char *message)
{
    ecall_core_event_t event;
    ecall_core_event_cb_t callback;
    void *user_data;

    memset(&event, 0, sizeof(event));
    pthread_mutex_lock(&g_core_lock);
    if (!g_core_initialized)
    {
        pthread_mutex_unlock(&g_core_lock);
        return;
    }

    g_core_status.state = ECALL_CORE_STATE_FAILED;
    g_core_status.last_platform_code = platform_code;
    copy_cstr(g_core_status.detail, sizeof(g_core_status.detail), message);
    event.type = ECALL_CORE_EVENT_FAULT;
    event.status = g_core_status;
    event.platform_status = platform_code;
    event.fatal = 1;
    copy_cstr(event.source, sizeof(event.source), source);
    copy_cstr(event.message, sizeof(event.message), message);
    callback = g_core_event_callback;
    user_data = g_core_event_user_data;
    pthread_mutex_unlock(&g_core_lock);

    g_running = 0;
    g_core_async_fault_pending = 0;
    if (callback != NULL)
    {
        callback(&event, user_data);
    }
}

/* CN: 原子增加普通日志 drop 计数。EN: Atomically increments normal log drop count. */
static void increment_log_drop_count(void)
{
    (void)__sync_fetch_and_add(&g_log_drop_count, 1);
}

/* CN: 原子增加关键任务 drop 计数。EN: Atomically increments critical work drop count. */
static void increment_critical_drop_count(void)
{
    (void)__sync_fetch_and_add(&g_critical_drop_count, 1);
}

/*
 * CN:
 * callback 使用这个函数入队。所有 callback 路径都使用 trylock，锁忙时立即返回，
 * 不等待 worker。队列为 PULL MSD 预留槽位，避免 voice/status
 * 通知挤掉必须回复的 IMS 请求。这里不调用任何 Quectel API，也不做 I/O。
 *
 * EN:
 * Callback paths enqueue work through this function. Every callback path uses
 * trylock and returns immediately if the worker owns the lock. Reserved slots keep voice/status notifications from
 * crowding out IMS PULL requests. No Quectel API or I/O runs here.
 */
static bool enqueue_ecall_work(app_work_type_t type,
                               uint32_t trans_id,
                               int32_t value1,
                               int32_t value2,
                               int32_t value3,
                               const char *source,
                               const char *text,
                               const uint8_t *msd,
                               uint32_t msd_len,
                               app_work_completion_t *completion)
{
    app_work_item_t item;
    bool queued = false;
    bool critical = (type != APP_WORK_LOG);
    size_t critical_limit = APP_CRITICAL_QUEUE_LEN - APP_PULL_QUEUE_RESERVE;

    if (msd_len > sizeof(item.msd) || (msd_len > 0U && msd == NULL))
    {
        return false;
    }

    memset(&item, 0, sizeof(item));
    item.type = type;
    item.trans_id = trans_id;
    item.value1 = value1;
    item.value2 = value2;
    item.value3 = value3;
    copy_cstr(item.source, sizeof(item.source), source);
    copy_cstr(item.text, sizeof(item.text), text);
    if (msd_len > 0U)
    {
        memcpy(item.msd, msd, msd_len);
        item.msd_len = msd_len;
    }
    item.completion = completion;

    if (pthread_mutex_trylock(&g_work_lock) != 0)
    {
        if (critical)
            increment_critical_drop_count();
        else
            increment_log_drop_count();
        return false;
    }

    if (type == APP_WORK_SEND_PULL_MSD)
    {
        critical_limit = APP_CRITICAL_QUEUE_LEN;
    }

    if (!g_work_stop && critical && g_critical_count < critical_limit)
    {
        g_critical_queue[g_critical_tail] = item;
        g_critical_tail = (g_critical_tail + 1) % APP_CRITICAL_QUEUE_LEN;
        g_critical_count++;
        pthread_cond_signal(&g_work_cond);
        queued = true;
    }
    else if (!g_work_stop && !critical && g_log_count < APP_LOG_QUEUE_LEN)
    {
        g_log_queue[g_log_tail] = item;
        g_log_tail = (g_log_tail + 1) % APP_LOG_QUEUE_LEN;
        g_log_count++;
        pthread_cond_signal(&g_work_cond);
        queued = true;
    }
    else
    {
        if (critical)
            increment_critical_drop_count();
        else
            increment_log_drop_count();
    }
    pthread_mutex_unlock(&g_work_lock);

    return queued;
}

/*
 * CN: worker 从队列取任务；没有任务时可以阻塞，因为它不在 callback 线程中。
 * EN: Worker-side dequeue; it may block because it is not running in a callback.
 */
static bool dequeue_ecall_work(app_work_item_t *item)
{
    pthread_mutex_lock(&g_work_lock);
    while (g_critical_count == 0 && g_log_count == 0 && !g_work_stop)
    {
        pthread_cond_wait(&g_work_cond, &g_work_lock);
    }

    if (g_critical_count == 0 && g_log_count == 0 && g_work_stop)
    {
        pthread_mutex_unlock(&g_work_lock);
        return false;
    }

    /*
     * CN: 永远优先处理 PULL MSD / UPDATE MSD，避免普通日志挤占关键任务。
     * EN: Always serve PULL MSD / UPDATE MSD first so normal logs cannot crowd
     *     out critical eCall work.
     */
    if (g_critical_count > 0)
    {
        *item = g_critical_queue[g_critical_head];
        g_critical_head = (g_critical_head + 1) % APP_CRITICAL_QUEUE_LEN;
        g_critical_count--;
    }
    else
    {
        *item = g_log_queue[g_log_head];
        g_log_head = (g_log_head + 1) % APP_LOG_QUEUE_LEN;
        g_log_count--;
    }
    pthread_mutex_unlock(&g_work_lock);
    return true;
}

/*
 * CN:
 * 以下 enqueue_* 包装函数是 callback 的唯一出口。它们不调用 Quectel eCall API，
 * 只把工作描述放入 worker 队列。
 *
 * EN:
 * The enqueue_* wrappers below are the only callback exit path. They do not
 * call Quectel eCall APIs; they only describe work for the worker thread.
 */
static void enqueue_ecall_log(const char *fmt, ...)
{
    char buffer[APP_WORK_TEXT_LEN];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, ap);
    va_end(ap);

    (void)enqueue_ecall_work(APP_WORK_LOG,
                             0, 0, 0, 0,
                             NULL, buffer,
                             NULL, 0, NULL);
}

/* CN: 入队 NG-eCall PULL MSD 响应任务。EN: Enqueues an NG-eCall PULL MSD response task. */
static bool enqueue_pull_msd_response(uint32_t trans_id)
{
    return enqueue_ecall_work(APP_WORK_SEND_PULL_MSD,
                              trans_id, 0, 0, 0,
                              NULL, NULL,
                              NULL, 0, NULL);
}

/* CN: 入队 MSD update 任务。EN: Enqueues an MSD update task. */
static bool enqueue_msd_update(const char *reason)
{
    /* Resolve the latest committed MSD in the worker, after earlier updates. */
    return enqueue_ecall_work(APP_WORK_UPDATE_MSD,
                              0, 0, 0, 0,
                              NULL, reason,
                              NULL, 0, NULL);
}

/*
 * Enqueue a caller-owned MSD snapshot and wait until the worker has received
 * the real ql_voice_ecall_update_msd() result. A two-reference heap completion
 * keeps the object alive if the caller times out before the worker finishes.
 */
static void release_work_completion(app_work_completion_t *completion)
{
    bool destroy = false;

    if (completion == NULL)
    {
        return;
    }
    pthread_mutex_lock(&completion->lock);
    if (completion->references > 0U)
    {
        completion->references--;
        destroy = completion->references == 0U;
    }
    pthread_mutex_unlock(&completion->lock);
    if (destroy)
    {
        pthread_cond_destroy(&completion->cond);
        pthread_mutex_destroy(&completion->lock);
        free(completion);
    }
}

static bool enqueue_msd_update_and_wait(const uint8_t *msd,
                                        uint32_t msd_len,
                                        const char *reason,
                                        int *platform_result)
{
    app_work_completion_t *completion;
    pthread_condattr_t cond_attr;
    bool queued;
    bool completed = false;
    struct timespec deadline;
    uint32_t timeout_ms;
    int init_result;
    int wait_result = 0;

    if (platform_result == NULL)
    {
        return false;
    }
    *platform_result = QL_ERR_FAILED;
    completion = calloc(1, sizeof(*completion));
    if (completion == NULL)
    {
        *platform_result = -ENOMEM;
        return false;
    }
    init_result = pthread_mutex_init(&completion->lock, NULL);
    if (init_result != 0)
    {
        *platform_result = -init_result;
        free(completion);
        return false;
    }
    init_result = pthread_condattr_init(&cond_attr);
    if (init_result != 0)
    {
        *platform_result = -init_result;
        pthread_mutex_destroy(&completion->lock);
        free(completion);
        return false;
    }
    init_result = pthread_condattr_setclock(&cond_attr, CLOCK_MONOTONIC);
    if (init_result == 0)
    {
        init_result = pthread_cond_init(&completion->cond, &cond_attr);
    }
    pthread_condattr_destroy(&cond_attr);
    if (init_result != 0)
    {
        *platform_result = -init_result;
        pthread_mutex_destroy(&completion->lock);
        free(completion);
        return false;
    }
    completion->done = false;
    completion->platform_result = QL_ERR_FAILED;
    /* One reference belongs to this caller and one to the queued worker. */
    completion->references = 2U;

    if (clock_gettime(CLOCK_MONOTONIC, &deadline) != 0)
    {
        *platform_result = -errno;
        pthread_cond_destroy(&completion->cond);
        pthread_mutex_destroy(&completion->lock);
        free(completion);
        return false;
    }
    timeout_ms = atomic_load_explicit(&g_core_msd_update_timeout_ms,
                                      memory_order_relaxed);
    deadline.tv_sec += (time_t)(timeout_ms / 1000U);
    deadline.tv_nsec += (long)(timeout_ms % 1000U) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L)
    {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    queued = enqueue_ecall_work(APP_WORK_UPDATE_MSD,
                                0, 0, 0, 0,
                                NULL, reason,
                                msd, msd_len, completion);
    if (queued)
    {
        pthread_mutex_lock(&completion->lock);
        while (!completion->done && wait_result == 0)
        {
            wait_result = pthread_cond_timedwait(&completion->cond,
                                                 &completion->lock,
                                                 &deadline);
        }
        if (completion->done)
        {
            *platform_result = completion->platform_result;
            completed = true;
        }
        else
        {
            *platform_result = wait_result == ETIMEDOUT ? -ETIMEDOUT : QL_ERR_FAILED;
        }
        pthread_mutex_unlock(&completion->lock);
    }
    else
    {
        *platform_result = -EAGAIN;
        /* The queue never took ownership of its reference. */
        release_work_completion(completion);
    }

    release_work_completion(completion);
    return queued && completed;
}

static bool enqueue_voice_state(uint32_t call_id,
                                int32_t voice_state,
                                int32_t end_reason,
                                int32_t sip_code)
{
    return enqueue_ecall_work(APP_WORK_VOICE_STATE,
                              call_id,
                              voice_state,
                              end_reason,
                              sip_code,
                              NULL,
                              NULL,
                              NULL,
                              0,
                              NULL);
}

static void enqueue_msd_status(uint32_t call_id, int32_t platform_status)
{
    (void)enqueue_ecall_work(APP_WORK_MSD_STATUS,
                             call_id,
                             platform_status,
                             0,
                             0,
                             NULL,
                             NULL,
                             NULL,
                             0,
                             NULL);
}

static void enqueue_core_fault(int32_t platform_code,
                               const char *source,
                               const char *message)
{
    bool queued;

    g_core_async_fault_code = platform_code;
    g_core_async_fault_pending = true;
    queued = enqueue_ecall_work(APP_WORK_FAULT,
                                0,
                                platform_code,
                                0,
                                0,
                                source,
                                message,
                                NULL,
                                0,
                                NULL);
    /* A fatal callback must still terminate the operation if its queue is busy. */
    if (!queued)
    {
        g_running = 0;
    }
}

/* CN: 请求 worker 退出并唤醒等待中的线程。EN: Requests worker shutdown and wakes a waiting worker. */
static void request_ecall_worker_stop(void)
{
    pthread_mutex_lock(&g_work_lock);
    g_work_stop = true;
    pthread_cond_signal(&g_work_cond);
    pthread_mutex_unlock(&g_work_lock);
}

#ifndef ECALL_CORE_LIBRARY_ONLY
/* CN: Ctrl+C/SIGTERM 只设置退出标志，实际清理在 main 流程完成。EN: Ctrl+C/SIGTERM only sets the exit flag; main performs cleanup. */
static void handle_signal(int sig)
{
    (void)sig;
    g_running = 0;
}

static int APP_CLI_ONLY_UNUSED install_signal_handlers(void)
{
    struct sigaction action;

    memset(&action, 0, sizeof(action));
    action.sa_handler = handle_signal;
    if (sigemptyset(&action.sa_mask) != 0 ||
        sigaction(SIGTERM, &action, NULL) != 0 ||
        sigaction(SIGINT, &action, NULL) != 0)
    {
        return QL_ERR_FAILED;
    }
    return QL_ERR_OK;
}
#endif

/*
 * CN:
 * CLI 设计原则：默认不拨号，只构建并打印 MSD。只有显式加入 --dial 才会真正调用
 * ql_voice_ecall_dial()。真实 emergency eCall 还必须同时加 --confirm-emergency。
 *
 * EN:
 * CLI safety rule: by default the app does not dial; it only builds and prints
 * the MSD. ql_voice_ecall_dial() is called only when --dial is supplied. A real
 * emergency eCall also requires --confirm-emergency.
 */
static void print_usage(const char *prog)
{
    printf(
        "Usage:\n"
        "  %s [options]\n"
        "\n"
        "Safe default:\n"
        "  Without --dial, the app only builds and prints the MSD.\n"
        "\n"
        "Options:\n"
        "  --dial                         Call ql_voice_ecall_dial after building MSD\n"
        "  --test-number <number>          Use test eCall mode and dial this test number\n"
        "  --emergency                     Use emergency eCall mode\n"
        "  --confirm-emergency             Required together with --emergency and --dial\n"
        "  --vin <17-char VIN>             VIN, default %s\n"
        "  --lat <degrees>                 Latitude in WGS-84 degrees\n"
        "  --lon <degrees>                 Longitude in WGS-84 degrees\n"
        "  --dir <0..179>                  Vehicle direction, 2-degree resolution\n"
        "  --passengers <0..255>           Passenger count optional field\n"
        "  --automatic                     Mark MSD as automatically triggered\n"
        "  --auto-trigger <0|1>            Quectel eCall trigger flag, default follows --automatic\n"
        "  --use-gnss                      Get current location from ql_gnss before building MSD\n"
        "  --sim-timeout <sec>             SIM readiness wait time before dialing, default 30\n"
        "  --gnss-timeout <sec>            GNSS wait time, default 30\n"
        "  --network-timeout <sec>         Network readiness wait time before dialing, default 60\n"
        "  --require-ims                   Require IMS registration for NG-eCall/IMS testing\n"
        "  --skip-sim-check                Do not wait for SIM/USIM readiness\n"
        "  --skip-network-check            Do not wait for voice/IMS network readiness\n"
        "  --skip-audio-init               Do not initialize ql_audio before dialing\n"
        "  --lab-override                  Allow emergency mode to use skip-* lab options\n"
        "  --auto-update-msd               Call ql_voice_ecall_update_msd when PSAP requests update\n"
        "  --disable-pull-msd-response     Do not auto-send MSD in NG-eCall PULL callback\n"
        "  --log-file <path>               Append app-level test log to this file\n"
        "  --propulsion <type>             gasoline, diesel, naturalgas, propane, electric, hydrogen, other, hybrid\n"
        "  --untrusted-position            Mark MSD position_can_be_trusted as false\n"
        "  --hangup-on-exit                Call ql_voice_ecall_hangup when leaving wait loop\n"
        "  --help                          Show this help\n"
        "\n"
        "Examples:\n"
        "  %s --vin BSCHECALLTEST0001 --lat 52.5200 --lon 13.4050 --dir 45\n"
        "  %s --dial --test-number 112233 --vin BSCHECALLTEST0001 --lat 52.5200 --lon 13.4050 --dir 45\n",
        prog, APP_DEFAULT_VIN, prog, prog);
}

/*
 * CN:
 * 解析整数参数并检查范围。所有外部输入都先在 CLI 层过滤，避免把明显非法的
 * 参数传给 Quectel SDK 或 MSD encoder。
 *
 * EN:
 * Parses an integer parameter and checks its range. External inputs are
 * filtered at the CLI layer before being passed to the Quectel SDK or MSD
 * encoder.
 */
static bool parse_i32(const char *text, int32_t min_value, int32_t max_value, int32_t *out)
{
    char *end = NULL;
    long value;

    if (text == NULL || out == NULL || min_value > max_value)
    {
        return false;
    }

    errno = 0;
    value = strtol(text, &end, 0);
    if (errno != 0 || end == text || *end != '\0' || value < min_value || value > max_value)
    {
        return false;
    }

    *out = (int32_t)value;
    return true;
}

/* CN: VIN 不允许 I/O/Q，符合常见 VIN 字符集。EN: VIN excludes I/O/Q according to the standard VIN character set. */
static bool vin_char_allowed(char ch)
{
    return strchr("0123456789ABCDEFGHJKLMNPRSTUVWXYZ", ch) != NULL;
}

/*
 * CN:
 * test number 必须在 SDK buffer 范围内，并且只允许常见拨号字符。这样可以避免
 * strncpy 截断导致实际拨错号码。
 *
 * EN:
 * The test number must fit the SDK buffer and contain only common dialing
 * characters. This avoids silent truncation that could dial a different number.
 */
static bool public_emergency_number(const char *digits)
{
    static const char *const emergency_numbers[] = {
        "000", "08", "100", "101", "102", "110", "111", "112", "113",
        "115", "118", "119", "120", "122", "911", "995", "999"};
    size_t i;

    for (i = 0; i < sizeof(emergency_numbers) / sizeof(emergency_numbers[0]); i++)
    {
        if (strcmp(digits, emergency_numbers[i]) == 0)
        {
            return true;
        }
    }
    return false;
}

static bool phone_number_string_valid(const char *number)
{
    size_t i;
    size_t len;
    size_t first_digit = 0U;

    if (number == NULL)
    {
        return false;
    }

    len = strlen(number);
    if (len == 0 || len >= QL_VOICE_MAX_PHONE_NUMBER)
    {
        return false;
    }

    if (number[0] == '+')
    {
        first_digit = 1U;
    }
    if (first_digit == len)
    {
        return false;
    }

    for (i = first_digit; i < len; i++)
    {
        if (!isdigit((unsigned char)number[i]))
        {
            return false;
        }
    }

    return !public_emergency_number(number + first_digit);
}

static bool propulsion_string_valid(const char *propulsion)
{
    return strcmp(propulsion, "gasoline") == 0 ||
           strcmp(propulsion, "diesel") == 0 ||
           strcmp(propulsion, "naturalgas") == 0 ||
           strcmp(propulsion, "propane") == 0 ||
           strcmp(propulsion, "electric") == 0 ||
           strcmp(propulsion, "hydrogen") == 0 ||
           strcmp(propulsion, "other") == 0 ||
           strcmp(propulsion, "hybrid") == 0;
}

/*
 * CN:
 * MSD 中经纬度使用 1/1000 秒单位：degree * 3,600,000。这里把 WGS-84 degree
 * 转成 EN 15722 MSD 需要的整数格式，并检查范围。
 *
 * EN:
 * MSD latitude/longitude use 1/1000-second units: degree * 3,600,000. This
 * converts WGS-84 degrees to the integer format expected by EN 15722 MSD and
 * validates the range.
 */
static bool parse_double_scaled_location(const char *text, int32_t min_value, int32_t max_value, int32_t *out)
{
    char *end = NULL;
    double value;
    double scaled;

    if (text == NULL || out == NULL || min_value > max_value)
    {
        return false;
    }

    errno = 0;
    value = strtod(text, &end);
    if (errno != 0 || end == text || *end != '\0' || value != value)
    {
        return false;
    }

    scaled = value * 3600000.0;
    if (scaled < (double)min_value || scaled > (double)max_value)
    {
        return false;
    }

    *out = (int32_t)((scaled >= 0.0) ? (scaled + 0.5) : (scaled - 0.5));
    return true;
}

/* CN: 前置声明，便于 parse_args/GNSS 逻辑调用。EN: Forward declarations used by parse_args and GNSS logic. */
static void update_position_trust(app_config_t *cfg);
static void update_direction_from_bearing(app_config_t *cfg, float bearing);
static bool scaled_location_from_double(double value, int32_t min_value, int32_t max_value, int32_t *out);

/*
 * CN:
 * 默认配置保持“安全”和“可 dry run”：默认不拨号、默认 test eCall、默认使用未知位置，
 * 只有用户显式传参才采集 GNSS、拨号或进入 emergency 模式。
 *
 * EN:
 * Defaults are safe and dry-run friendly: no dialing, test eCall semantics, and
 * unknown location unless the user explicitly enables GNSS, dialing, or
 * emergency mode.
 */
static void init_default_config(app_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    copy_cstr(cfg->vin, sizeof(cfg->vin), APP_DEFAULT_VIN);
    copy_cstr(cfg->propulsion, sizeof(cfg->propulsion), "gasoline");
    cfg->auto_trigger = -1;
    cfg->sim_timeout_sec = 30;
    cfg->gnss_timeout_sec = 30;
    cfg->network_timeout_sec = 60;
    cfg->position_trusted = false;
}

/*
 * CN:
 * 解析命令行并执行安全校验。尤其注意 emergency 模式：
 * --dial --emergency 必须加 --confirm-emergency；同时默认禁止 skip SIM/network/audio
 * 检查，除非明确加 --lab-override。
 *
 * EN:
 * Parses CLI options and performs safety validation. In emergency mode,
 * --dial --emergency requires --confirm-emergency. It also refuses skipped
 * SIM/network/audio checks unless --lab-override is explicitly supplied.
 */
static bool APP_CLI_ONLY_UNUSED parse_args(int argc, char **argv, app_config_t *cfg)
{
    enum
    {
        OPT_DIAL = 1000,
        OPT_TEST_NUMBER,
        OPT_EMERGENCY,
        OPT_CONFIRM_EMERGENCY,
        OPT_VIN,
        OPT_LAT,
        OPT_LON,
        OPT_DIR,
        OPT_PASSENGERS,
        OPT_AUTOMATIC,
        OPT_AUTO_TRIGGER,
        OPT_USE_GNSS,
        OPT_SIM_TIMEOUT,
        OPT_GNSS_TIMEOUT,
        OPT_NETWORK_TIMEOUT,
        OPT_REQUIRE_IMS,
        OPT_SKIP_SIM_CHECK,
        OPT_SKIP_NETWORK_CHECK,
        OPT_SKIP_AUDIO_INIT,
        OPT_LAB_OVERRIDE,
        OPT_AUTO_UPDATE_MSD,
        OPT_DISABLE_PULL_MSD_RESPONSE,
        OPT_LOG_FILE,
        OPT_PROPULSION,
        OPT_UNTRUSTED_POSITION,
        OPT_HANGUP_ON_EXIT,
        OPT_HELP,
    };

    static const struct option options[] = {
        {"dial", no_argument, NULL, OPT_DIAL},
        {"test-number", required_argument, NULL, OPT_TEST_NUMBER},
        {"emergency", no_argument, NULL, OPT_EMERGENCY},
        {"confirm-emergency", no_argument, NULL, OPT_CONFIRM_EMERGENCY},
        {"vin", required_argument, NULL, OPT_VIN},
        {"lat", required_argument, NULL, OPT_LAT},
        {"lon", required_argument, NULL, OPT_LON},
        {"dir", required_argument, NULL, OPT_DIR},
        {"passengers", required_argument, NULL, OPT_PASSENGERS},
        {"automatic", no_argument, NULL, OPT_AUTOMATIC},
        {"auto-trigger", required_argument, NULL, OPT_AUTO_TRIGGER},
        {"use-gnss", no_argument, NULL, OPT_USE_GNSS},
        {"sim-timeout", required_argument, NULL, OPT_SIM_TIMEOUT},
        {"gnss-timeout", required_argument, NULL, OPT_GNSS_TIMEOUT},
        {"network-timeout", required_argument, NULL, OPT_NETWORK_TIMEOUT},
        {"require-ims", no_argument, NULL, OPT_REQUIRE_IMS},
        {"skip-sim-check", no_argument, NULL, OPT_SKIP_SIM_CHECK},
        {"skip-network-check", no_argument, NULL, OPT_SKIP_NETWORK_CHECK},
        {"skip-audio-init", no_argument, NULL, OPT_SKIP_AUDIO_INIT},
        {"lab-override", no_argument, NULL, OPT_LAB_OVERRIDE},
        {"auto-update-msd", no_argument, NULL, OPT_AUTO_UPDATE_MSD},
        {"disable-pull-msd-response", no_argument, NULL, OPT_DISABLE_PULL_MSD_RESPONSE},
        {"log-file", required_argument, NULL, OPT_LOG_FILE},
        {"propulsion", required_argument, NULL, OPT_PROPULSION},
        {"untrusted-position", no_argument, NULL, OPT_UNTRUSTED_POSITION},
        {"hangup-on-exit", no_argument, NULL, OPT_HANGUP_ON_EXIT},
        {"help", no_argument, NULL, OPT_HELP},
        {NULL, 0, NULL, 0},
    };

    int opt;
    int32_t value;

    while ((opt = getopt_long(argc, argv, "", options, NULL)) != -1)
    {
        switch (opt)
        {
        case OPT_DIAL:
            cfg->dial = true;
            break;
        case OPT_TEST_NUMBER:
            if (!phone_number_string_valid(optarg))
            {
                printf("Invalid test number: %s\n", optarg);
                return false;
            }
            copy_cstr(cfg->test_number, sizeof(cfg->test_number), optarg);
            break;
        case OPT_EMERGENCY:
            cfg->emergency = true;
            break;
        case OPT_CONFIRM_EMERGENCY:
            cfg->emergency_confirmed = true;
            break;
        case OPT_VIN:
            if (strlen(optarg) != 17)
            {
                printf("Invalid VIN length: %s\n", optarg);
                return false;
            }
            copy_cstr(cfg->vin, sizeof(cfg->vin), optarg);
            for (value = 0; value < 17; value++)
            {
                cfg->vin[value] = (char)toupper((unsigned char)cfg->vin[value]);
                if (!vin_char_allowed(cfg->vin[value]))
                {
                    printf("Invalid VIN character: %c\n", cfg->vin[value]);
                    return false;
                }
            }
            break;
        case OPT_LAT:
            if (!parse_double_scaled_location(optarg, -324000000, 324000000, &cfg->latitude))
            {
                printf("Invalid latitude: %s\n", optarg);
                return false;
            }
            cfg->has_latitude = true;
            break;
        case OPT_LON:
            if (!parse_double_scaled_location(optarg, -648000000, 648000000, &cfg->longitude))
            {
                printf("Invalid longitude: %s\n", optarg);
                return false;
            }
            cfg->has_longitude = true;
            break;
        case OPT_DIR:
            if (!parse_i32(optarg, 0, 179, &value))
            {
                printf("Invalid direction: %s\n", optarg);
                return false;
            }
            cfg->direction = (uint8_t)value;
            cfg->has_direction = true;
            break;
        case OPT_PASSENGERS:
            if (!parse_i32(optarg, 0, 255, &value))
            {
                printf("Invalid passengers: %s\n", optarg);
                return false;
            }
            cfg->passengers = (uint8_t)value;
            cfg->has_passengers = true;
            break;
        case OPT_AUTOMATIC:
            cfg->automatic_activation = true;
            break;
        case OPT_AUTO_TRIGGER:
            if (!parse_i32(optarg, 0, 1, &value))
            {
                printf("Invalid auto-trigger: %s\n", optarg);
                return false;
            }
            cfg->auto_trigger = (int)value;
            break;
        case OPT_USE_GNSS:
            cfg->use_gnss = true;
            break;
        case OPT_SIM_TIMEOUT:
            if (!parse_i32(optarg, 0, 600, &value))
            {
                printf("Invalid sim-timeout: %s\n", optarg);
                return false;
            }
            cfg->sim_timeout_sec = (int)value;
            break;
        case OPT_GNSS_TIMEOUT:
            if (!parse_i32(optarg, 1, 600, &value))
            {
                printf("Invalid gnss-timeout: %s\n", optarg);
                return false;
            }
            cfg->gnss_timeout_sec = (int)value;
            break;
        case OPT_NETWORK_TIMEOUT:
            if (!parse_i32(optarg, 0, 600, &value))
            {
                printf("Invalid network-timeout: %s\n", optarg);
                return false;
            }
            cfg->network_timeout_sec = (int)value;
            break;
        case OPT_REQUIRE_IMS:
            cfg->require_ims = true;
            break;
        case OPT_SKIP_SIM_CHECK:
            cfg->skip_sim_check = true;
            break;
        case OPT_SKIP_NETWORK_CHECK:
            cfg->skip_network_check = true;
            break;
        case OPT_SKIP_AUDIO_INIT:
            cfg->skip_audio_init = true;
            break;
        case OPT_LAB_OVERRIDE:
            cfg->lab_override = true;
            break;
        case OPT_AUTO_UPDATE_MSD:
            cfg->auto_update_msd = true;
            break;
        case OPT_DISABLE_PULL_MSD_RESPONSE:
            cfg->disable_pull_msd_response = true;
            break;
        case OPT_LOG_FILE:
            if (strlen(optarg) >= sizeof(cfg->log_file))
            {
                printf("Log file path is too long: %s\n", optarg);
                return false;
            }
            copy_cstr(cfg->log_file, sizeof(cfg->log_file), optarg);
            break;
        case OPT_PROPULSION:
            if (strlen(optarg) >= sizeof(cfg->propulsion))
            {
                printf("Propulsion value is too long: %s\n", optarg);
                return false;
            }
            copy_cstr(cfg->propulsion, sizeof(cfg->propulsion), optarg);
            for (value = 0; cfg->propulsion[value] != '\0'; value++)
            {
                cfg->propulsion[value] = (char)tolower((unsigned char)cfg->propulsion[value]);
            }
            if (!propulsion_string_valid(cfg->propulsion))
            {
                printf("Invalid propulsion value: %s\n", optarg);
                return false;
            }
            break;
        case OPT_UNTRUSTED_POSITION:
            cfg->force_untrusted_position = true;
            break;
        case OPT_HANGUP_ON_EXIT:
            cfg->hangup_on_exit = true;
            break;
        case OPT_HELP:
            print_usage(argv[0]);
            exit(EXIT_SUCCESS);
        default:
            return false;
        }
    }

    if (cfg->auto_trigger < 0)
    {
        /*
         * CN: 用户没显式指定 auto_trigger 时，让 Quectel trigger flag 跟随 MSD 的 automatic bit。
         * EN: If auto_trigger is not explicit, align the Quectel trigger flag
         *     with the MSD automatic bit.
         */
        cfg->auto_trigger = cfg->automatic_activation ? 1 : 0;
    }

    if (cfg->dial && cfg->emergency && !cfg->emergency_confirmed)
    {
        printf("--confirm-emergency is required when --dial and --emergency are used.\n");
        return false;
    }

    if (cfg->dial && cfg->emergency && !cfg->lab_override &&
        (cfg->skip_sim_check || cfg->skip_network_check || cfg->skip_audio_init))
    {
        /*
         * CN: 真实 emergency eCall 不允许跳过 SIM/network/audio 检查，除非显式 lab override。
         * EN: Real emergency eCall cannot skip SIM/network/audio checks unless
         *     lab override is explicitly requested.
         */
        printf("Emergency eCall cannot skip SIM/network/audio checks without --lab-override.\n");
        return false;
    }

    if (cfg->dial && !cfg->emergency && cfg->test_number[0] == '\0')
    {
        printf("--test-number is required for test eCall dialing.\n");
        return false;
    }

    if (cfg->has_latitude != cfg->has_longitude)
    {
        printf("--lat and --lon must be provided together.\n");
        return false;
    }

    if (optind != argc)
    {
        printf("Unexpected positional argument: %s\n", argv[optind]);
        return false;
    }

    update_position_trust(cfg);

    return true;
}

/*
 * CN:
 * 位置可信度只在 lat/lon 都存在且用户没有强制 untrusted 时为 true。这样不会把
 * 半个坐标或人工标记为不可信的位置写成可信。
 *
 * EN:
 * Location is trusted only when both latitude and longitude exist and the user
 * has not forced untrusted mode. This avoids marking partial or explicitly
 * untrusted position as reliable.
 */
static void update_position_trust(app_config_t *cfg)
{
    cfg->position_trusted = cfg->has_latitude && cfg->has_longitude && !cfg->force_untrusted_position;
}

/*
 * CN:
 * EN 15722 车辆方向是 2-degree resolution，所以 bearing/2 后四舍五入到 0..179。
 *
 * EN:
 * EN 15722 vehicle direction uses 2-degree resolution, so bearing is divided by
 * two and rounded into the 0..179 range.
 */
static void update_direction_from_bearing(app_config_t *cfg, float bearing)
{
    int direction;

    if (!(bearing >= 0.0f && bearing < 360.0f))
    {
        return;
    }

    direction = (int)((bearing / 2.0f) + 0.5f);
    if (direction < 0)
    {
        direction = 0;
    }
    if (direction > 179)
    {
        direction = 0;
    }

    cfg->direction = (uint8_t)direction;
    cfg->has_direction = true;
}

/*
 * CN:
 * 和 parse_double_scaled_location() 相同，但输入已经是 double，主要用于 GNSS callback
 * 得到的坐标。
 *
 * EN:
 * Same conversion as parse_double_scaled_location(), but the input is already a
 * double from the GNSS callback.
 */
static bool scaled_location_from_double(double value, int32_t min_value, int32_t max_value, int32_t *out)
{
    double scaled;

    if (out == NULL || min_value > max_value || value != value)
    {
        return false;
    }

    scaled = value * 3600000.0;
    if (scaled < (double)min_value || scaled > (double)max_value)
    {
        return false;
    }

    *out = (int32_t)((scaled >= 0.0) ? (scaled + 0.5) : (scaled - 0.5));
    return true;
}

/*
 * CN:
 * EN 15722 把 17 位 VIN 拆成 WMI(3)、VDS(6)、VIS model year(1) 和 VIS sequence/plant(7)。
 *
 * EN:
 * EN 15722 splits a 17-character VIN into WMI(3), VDS(6), VIS model year(1),
 * and VIS sequence/plant(7).
 */
static void set_vin(msd_vin_t *dst, const char *vin)
{
    memcpy(dst->isowmi, vin, 3);
    memcpy(dst->isovds, vin + 3, 6);
    memcpy(dst->isovis_modelyear, vin + 9, 1);
    memcpy(dst->isovis_seq_plant, vin + 10, 7);
}

/*
 * CN:
 * 把命令行 propulsion 字符串映射到 MSD 的 bit field。hybrid 同时置 gasoline 和
 * electric，other 显式写入 other_storage。
 *
 * EN:
 * Maps the CLI propulsion string into the MSD bit field. hybrid sets gasoline
 * and electric together; other explicitly maps to other_storage.
 */
static void set_propulsion(msd_vehicle_propulsion_storage_type_t *dst, const char *propulsion)
{
    if (strcmp(propulsion, "gasoline") == 0)
        dst->gasoline_tank_present = true;
    else if (strcmp(propulsion, "diesel") == 0)
        dst->diesel_tank_present = true;
    else if (strcmp(propulsion, "naturalgas") == 0)
        dst->compressed_ntural_gas = true;
    else if (strcmp(propulsion, "propane") == 0)
        dst->liquid_propane_gas = true;
    else if (strcmp(propulsion, "electric") == 0)
        dst->electric_energy_storage = true;
    else if (strcmp(propulsion, "hydrogen") == 0)
        dst->hydrogen_storage = true;
    else if (strcmp(propulsion, "hybrid") == 0)
    {
        dst->gasoline_tank_present = true;
        dst->electric_energy_storage = true;
    }
    else
        dst->other_storage = true;
}

/*
 * CN:
 * GNSS callback 只保存定位数据，不做日志、不做 SDK 调用、不做耗时计算。这样符合
 * callback 尽量轻量的设计原则。
 *
 * EN:
 * The GNSS callback only stores the location fix. It does not log, call SDK
 * APIs, or perform expensive work, keeping callback execution lightweight.
 */
static void gnss_location_cb(const ql_gnss_location_t location)
{
    if ((location.flags & QL_LOCATION_HAS_LAT_LONG_BIT) == 0)
    {
        return;
    }

    /* SDK callbacks must not block. A later report can replace a sample
     * dropped while the consumer briefly owns this lock. */
    if (pthread_mutex_trylock(&g_gnss_lock) != 0)
    {
        return;
    }
    g_gnss_latitude = location.latitude;
    g_gnss_longitude = location.longitude;
    if ((location.flags & QL_LOCATION_HAS_BEARING_BIT) != 0)
    {
        g_gnss_bearing = location.bearing;
        g_gnss_bearing_valid = 1;
    }
    g_gnss_fix_received = 1;
    pthread_mutex_unlock(&g_gnss_lock);
}

static bool gnss_fix_received(void)
{
    bool received;

    pthread_mutex_lock(&g_gnss_lock);
    received = (g_gnss_fix_received != 0);
    pthread_mutex_unlock(&g_gnss_lock);

    return received;
}

/*
 * CN:
 * 可选 GNSS 采集流程：初始化 GNSS、注册 callback、启动定位、等待 fix，最后把
 * WGS-84 坐标写入 cfg。超时不是致命错误；程序会继续使用 CLI 位置或 unknown
 * position，因为 eCall MSD 允许位置未知。
 *
 * EN:
 * Optional GNSS collection flow: initialize GNSS, register the callback, start
 * positioning, wait for a fix, then write WGS-84 coordinates into cfg. Timeout
 * is not fatal; the app continues with CLI location or unknown position because
 * an MSD may legally contain unknown location.
 */
static int collect_gnss_position(app_config_t *cfg)
{
    ql_gnss_report_callback_t cb;
    ql_err_t ret;
    int waited;
    int32_t scaled_latitude;
    int32_t scaled_longitude;
    double latitude;
    double longitude;
    float bearing;
    int bearing_valid;

    if (!g_running)
    {
        return QL_ERR_ABORTED;
    }

    memset(&cb, 0, sizeof(cb));
    cb.locationCb = gnss_location_cb;
    pthread_mutex_lock(&g_gnss_lock);
    g_gnss_fix_received = 0;
    g_gnss_bearing_valid = 0;
    g_gnss_latitude = 0.0;
    g_gnss_longitude = 0.0;
    g_gnss_bearing = 0.0f;
    pthread_mutex_unlock(&g_gnss_lock);

    ret = ql_gnss_init();
    if (ret != QL_ERR_OK)
    {
        app_log("ql_gnss_init failed, ret=%d", ret);
        return ret;
    }

    ret = ql_gnss_reg_cb(cb);
    if (ret != QL_ERR_OK)
    {
        app_log("ql_gnss_reg_cb failed, ret=%d", ret);
        ql_gnss_deinit();
        return ret;
    }

    ret = ql_loc_set_start_mode(QL_GNSS_HOT_START);
    if (ret != QL_ERR_OK)
    {
        app_log("ql_loc_set_start_mode warning, ret=%d", ret);
    }

    ret = ql_gnss_start(1000, QL_GNSS_SUPL_MODE_STANDALONE);
    if (ret != QL_ERR_OK)
    {
        app_log("ql_gnss_start failed, ret=%d", ret);
        ql_gnss_deinit();
        return ret;
    }

    for (waited = 0;
         waited < cfg->gnss_timeout_sec &&
         g_running &&
         !gnss_fix_received();
         waited++)
    {
        sleep(1);
    }

    ql_gnss_stop();
    ql_gnss_deinit();

    if (!g_running)
    {
        app_log("GNSS collection cancelled");
        return QL_ERR_ABORTED;
    }

    if (!gnss_fix_received())
    {
        app_log("GNSS fix timeout after %d seconds; using CLI location or unknown position.", cfg->gnss_timeout_sec);
        return QL_ERR_OK;
    }

    pthread_mutex_lock(&g_gnss_lock);
    latitude = g_gnss_latitude;
    longitude = g_gnss_longitude;
    bearing = g_gnss_bearing;
    bearing_valid = g_gnss_bearing_valid;
    pthread_mutex_unlock(&g_gnss_lock);

    if (!scaled_location_from_double(latitude, -324000000, 324000000, &scaled_latitude) ||
        !scaled_location_from_double(longitude, -648000000, 648000000, &scaled_longitude))
    {
        app_log("GNSS location out of MSD range: lat=%.8f lon=%.8f", latitude, longitude);
        return QL_ERR_OK;
    }

    cfg->latitude = scaled_latitude;
    cfg->longitude = scaled_longitude;
    cfg->has_latitude = true;
    cfg->has_longitude = true;
    if (bearing_valid)
    {
        update_direction_from_bearing(cfg, bearing);
    }
    update_position_trust(cfg);

    app_log("GNSS fix accepted: lat=%.8f lon=%.8f bearing_valid=%d",
            latitude,
            longitude,
            bearing_valid);
    return QL_ERR_OK;
}

/*
 * CN:
 * voice service full 表示普通测试 eCall 可以拨号。emergency eCall 在 limited
 * service 下也可能被允许，这符合紧急呼叫的网络行为；但后续还会检查 RAT。
 *
 * EN:
 * Full voice service is required for normal test eCall. Emergency eCall may be
 * allowed under limited service, matching emergency-call network behavior; RAT
 * checks are still applied afterward.
 */
static bool reg_state_allows_call(const app_config_t *cfg, QL_NW_SERVICE_TYPE_E reg_state)
{
    if (reg_state == QL_NW_SERVICE_FULL)
    {
        return true;
    }

    return cfg->emergency && reg_state == QL_NW_SERVICE_LIMITED;
}

/*
 * CN:
 * 把 ql_nw.h 的 radio tech enum 转成可读字符串，便于 EVK 远程日志判断当前是
 * GSM/UMTS/LTE/NR5G 还是未知状态。
 *
 * EN:
 * Converts the ql_nw.h radio-tech enum into readable text so remote EVK logs
 * clearly show whether the device is on GSM/UMTS/LTE/NR5G or an unknown RAT.
 */
static const char *radio_tech_name(QL_NW_RADIO_TECH_TYPE_E radio_tech)
{
    switch (radio_tech)
    {
    case QL_NW_RADIO_TECH_TD_SCDMA:
        return "TD-SCDMA";
    case QL_NW_RADIO_TECH_GSM:
        return "GSM";
    case QL_NW_RADIO_TECH_HSPAP:
        return "HSPAP";
    case QL_NW_RADIO_TECH_LTE:
        return "LTE";
    case QL_NW_RADIO_TECH_EHRPD:
        return "EHRPD";
    case QL_NW_RADIO_TECH_EVDO_B:
        return "EVDO_B";
    case QL_NW_RADIO_TECH_HSPA:
        return "HSPA";
    case QL_NW_RADIO_TECH_HSUPA:
        return "HSUPA";
    case QL_NW_RADIO_TECH_HSDPA:
        return "HSDPA";
    case QL_NW_RADIO_TECH_EVDO_A:
        return "EVDO_A";
    case QL_NW_RADIO_TECH_EVDO_0:
        return "EVDO_0";
    case QL_NW_RADIO_TECH_1xRTT:
        return "1xRTT";
    case QL_NW_RADIO_TECH_IS95B:
        return "IS95B";
    case QL_NW_RADIO_TECH_IS95A:
        return "IS95A";
    case QL_NW_RADIO_TECH_UMTS:
        return "UMTS";
    case QL_NW_RADIO_TECH_EDGE:
        return "EDGE";
    case QL_NW_RADIO_TECH_GPRS:
        return "GPRS";
    case QL_NW_RADIO_TECH_NR5G:
        return "NR5G";
    case QL_NW_RADIO_TECH_NONE:
        return "NONE";
    default:
        return "UNKNOWN";
    }
}

/*
 * CN:
 * Quectel eCall guide 的 IVS testing 部分要求 AG590E/AG590H 的 CS eCall 测试
 * 使用 GSM 或 UMTS，并且 LTE 不支持该 eCall 测试路径。因此默认 CS 模式只接受
 * 2G/3G family RAT；NG-eCall/IMS 测试必须显式使用 --require-ims。
 *
 * EN:
 * The Quectel eCall guide requires GSM or UMTS for AG590E/AG590H CS eCall IVS
 * testing and states that LTE is not supported for that eCall path. Therefore
 * the default CS mode accepts only 2G/3G-family RATs; NG-eCall/IMS testing must
 * be selected explicitly with --require-ims.
 */
static bool radio_tech_allows_cs_ecall(QL_NW_RADIO_TECH_TYPE_E radio_tech)
{
    switch (radio_tech)
    {
    case QL_NW_RADIO_TECH_GSM:
    case QL_NW_RADIO_TECH_EDGE:
    case QL_NW_RADIO_TECH_GPRS:
    case QL_NW_RADIO_TECH_UMTS:
    case QL_NW_RADIO_TECH_HSPAP:
    case QL_NW_RADIO_TECH_HSPA:
    case QL_NW_RADIO_TECH_HSUPA:
    case QL_NW_RADIO_TECH_HSDPA:
        return true;
    default:
        return false;
    }
}

/*
 * CN:
 * 以下 SIM state/app state/PIN state helper 只做日志字符串转换。远程 EVK 出问题时，
 * 日志能直接显示 absent、pin1_required、blocked 等状态，比只输出 enum 数字更好写报告。
 *
 * EN:
 * The following SIM state/app state/PIN state helpers only convert enums to log
 * strings. On a remote EVK, logs such as absent, pin1_required, or blocked are
 * much more useful for reports than raw enum numbers.
 */
static const char *sim_card_state_name(QL_SIM_CARD_STATE_E state)
{
    switch (state)
    {
    case QL_SIM_CARD_STATE_UNKNOWN:
        return "unknown";
    case QL_SIM_CARD_STATE_ABSENT:
        return "absent";
    case QL_SIM_CARD_STATE_PRESENT:
        return "present";
    case QL_SIM_CARD_STATE_ERROR_UNKNOWN:
        return "error_unknown";
    case QL_SIM_CARD_STATE_ERROR_POWER_DOWN:
        return "error_power_down";
    case QL_SIM_CARD_STATE_ERROR_POLL_ERROR:
        return "error_poll";
    case QL_SIM_CARD_STATE_ERROR_NO_ATR_RECEIVED:
        return "error_no_atr";
    case QL_SIM_CARD_STATE_ERROR_VOLT_MISMATCH:
        return "error_voltage_mismatch";
    case QL_SIM_CARD_STATE_ERROR_PARITY_ERROR:
        return "error_parity";
    case QL_SIM_CARD_STATE_ERROR_SIM_TECHNICAL_PROBLEMS:
        return "error_technical";
    default:
        return "invalid";
    }
}

/* CN: 把 SIM/USIM/ISIM app state 转成日志字符串。EN: Converts SIM/USIM/ISIM app state to log text. */
static const char *sim_app_state_name(QL_SIM_APP_STATE_E state)
{
    switch (state)
    {
    case QL_SIM_APP_STATE_UNKNOWN:
        return "unknown";
    case QL_SIM_APP_STATE_DETECTED:
        return "detected";
    case QL_SIM_APP_STATE_PIN1_REQ:
        return "pin1_required";
    case QL_SIM_APP_STATE_PUK1_REQ:
        return "puk1_required";
    case QL_SIM_APP_STATE_INITALIZATING:
        return "initializing";
    case QL_SIM_APP_STATE_PERSO_CK_REQ:
        return "perso_ck_required";
    case QL_SIM_APP_STATE_PERSO_PUK_REQ:
        return "perso_puk_required";
    case QL_SIM_APP_STATE_PERSO_PERMANENTLY_BLOCKED:
        return "perso_permanently_blocked";
    case QL_SIM_APP_STATE_PIN1_PERM_BLOCKED:
        return "pin1_permanently_blocked";
    case QL_SIM_APP_STATE_ILLEGAL:
        return "illegal";
    case QL_SIM_APP_STATE_READY:
        return "ready";
    default:
        return "invalid";
    }
}

/* CN: 把 PIN state 转成日志字符串。EN: Converts PIN state to log text. */
static const char *sim_pin_state_name(QL_SIM_PIN_STATE_E state)
{
    switch (state)
    {
    case QL_SIM_PIN_STATE_UNKNOWN:
        return "unknown";
    case QL_SIM_PIN_STATE_ENABLED_NOT_VERIFIED:
        return "enabled_not_verified";
    case QL_SIM_PIN_STATE_ENABLED_VERIFIED:
        return "enabled_verified";
    case QL_SIM_PIN_STATE_DISABLED:
        return "disabled";
    case QL_SIM_PIN_STATE_BLOCKED:
        return "blocked";
    case QL_SIM_PIN_STATE_PERMANENTLY_BLOCKED:
        return "permanently_blocked";
    default:
        return "invalid";
    }
}

/* CN: PIN1 关闭或已验证时才允许继续网络注册检查。EN: Continue to network registration only when PIN1 is disabled or verified. */
static bool sim_pin1_allows_registration(QL_SIM_PIN_STATE_E state)
{
    return state == QL_SIM_PIN_STATE_DISABLED ||
           state == QL_SIM_PIN_STATE_ENABLED_VERIFIED;
}

/*
 * CN:
 * SIM ready 的最低条件：卡存在、3GPP app ready、PIN1 已关闭或已验证。这样 EVK
 * 没 SIM/eSIM、PIN 未解锁、PUK blocked 时，会停在明确的 SIM not ready，而不是
 * 后面只看到模糊的 Network not ready。
 *
 * EN:
 * Minimal SIM-ready conditions: card present, 3GPP app ready, and PIN1 disabled
 * or already verified. This lets missing SIM/eSIM, locked PIN, or blocked PUK
 * fail clearly as SIM not ready instead of becoming a vague network failure.
 */
static bool sim_card_info_is_ready(const ql_sim_card_info_t *info)
{
    return info->state == QL_SIM_CARD_STATE_PRESENT &&
           info->app_3gpp.app_state == QL_SIM_APP_STATE_READY &&
           sim_pin1_allows_registration(info->app_3gpp.pin1_state);
}

/*
 * CN:
 * 每次等待 SIM 时都打印完整状态，包含 card、3GPP app、PIN1、PIN/PUK 剩余次数和 ISIM。
 * ISIM 对 IMS/NG-eCall 排查尤其有帮助。
 *
 * EN:
 * Logs detailed SIM state on each wait loop: card, 3GPP app, PIN1, PIN/PUK
 * retries, and ISIM. ISIM is especially useful when debugging IMS/NG-eCall.
 */
static void log_sim_card_info(const ql_sim_card_info_t *info, int waited, int timeout_sec)
{
    app_log("SIM status: card=%s 3gpp_app=%s pin1=%s pin1_retries=%u puk1_retries=%u isim_app=%s waited=%d/%d",
            sim_card_state_name(info->state),
            sim_app_state_name(info->app_3gpp.app_state),
            sim_pin_state_name(info->app_3gpp.pin1_state),
            (unsigned int)info->app_3gpp.pin1_num_retries,
            (unsigned int)info->app_3gpp.puk1_num_retries,
            sim_app_state_name(info->app_isim.app_state),
            waited,
            timeout_sec);
}

/*
 * CN:
 * 拨号前单独等待 SIM ready。ql_sim_init()/ql_sim_deinit() 和 sample 保持一致，
 * 循环读取 QL_SIM_SLOT_1 的 card info，直到 ready 或 timeout。
 *
 * EN:
 * Waits for SIM readiness before dialing. The ql_sim_init()/ql_sim_deinit()
 * pattern follows the sample, repeatedly reading QL_SIM_SLOT_1 card info until
 * ready or timeout.
 */
static int wait_for_sim_ready(int timeout_sec)
{
    ql_sim_card_info_t info;
    int ret;
    int waited;
    int init_waited;

    if (!g_running)
    {
        return QL_ERR_ABORTED;
    }

    for (init_waited = 0; init_waited <= timeout_sec && g_running; init_waited++)
    {
        ret = ql_sim_init();
        if (ret == QL_ERR_OK)
            break;
        app_log("ql_sim_init failed, ret=%d waited=%d/%d", ret, init_waited, timeout_sec);
        if (init_waited < timeout_sec)
            sleep(1);
    }
    if (ret != QL_ERR_OK)
    {
        return ret;
    }

    for (waited = 0; waited <= timeout_sec && g_running; waited++)
    {
        memset(&info, 0, sizeof(info));
        ret = ql_sim_get_card_info(QL_SIM_SLOT_1, &info);
        if (ret == QL_ERR_OK)
        {
            log_sim_card_info(&info, waited, timeout_sec);
            if (sim_card_info_is_ready(&info))
            {
                ql_sim_deinit();
                app_log("SIM ready");
                return QL_ERR_OK;
            }
        }
        else
        {
            app_log("ql_sim_get_card_info failed, ret=%d waited=%d/%d", ret, waited, timeout_sec);
        }

        if (waited < timeout_sec)
        {
            sleep(1);
        }
    }

    ql_sim_deinit();
    if (!g_running)
    {
        app_log("SIM readiness check cancelled");
        return QL_ERR_ABORTED;
    }
    app_log("SIM not ready");
    return QL_ERR_FAILED;
}

/*
 * CN:
 * 拨号前网络检查分两条路径：
 * 1. 默认 CS eCall：voice registration 必须可用，且 RAT 必须是 GSM/UMTS family。
 * 2. --require-ims：把本次运行视为 NG-eCall/IMS 测试，额外要求 IMS registered。
 *
 * data registration 也会记录到日志里，但当前 MVP 不主动建立 data call；它主要用于
 * 调试和报告中说明网络状态。
 *
 * EN:
 * Network readiness has two paths:
 * 1. Default CS eCall: voice registration must be usable and RAT must be
 *    GSM/UMTS-family.
 * 2. --require-ims: treats the run as NG-eCall/IMS testing and additionally
 *    requires IMS registration.
 *
 * Data registration is logged as diagnostic context, but this MVP does not
 * actively start a data call.
 */
static int wait_for_network_ready(const app_config_t *cfg)
{
    ql_nw_reg_status_info_t voice = {0};
    ql_nw_reg_status_info_t data = {0};
    uint8_t ims_reg_status = 0;
    int ret;
    int voice_ret;
    int data_ret;
    int ims_ret;
    int waited;
    int init_waited;
    bool voice_ok;
    bool ims_ok;
    bool rat_ok;

    if (!g_running)
    {
        return QL_ERR_ABORTED;
    }

    for (init_waited = 0;
         init_waited <= cfg->network_timeout_sec && g_running;
         init_waited++)
    {
        ret = ql_nw_init();
        if (ret == QL_ERR_OK)
            break;
        app_log("ql_nw_init failed, ret=%d waited=%d/%d",
                ret, init_waited, cfg->network_timeout_sec);
        if (init_waited < cfg->network_timeout_sec)
            sleep(1);
    }
    if (ret != QL_ERR_OK)
    {
        return ret;
    }

    for (waited = 0;
         waited <= cfg->network_timeout_sec && g_running;
         waited++)
    {
        memset(&voice, 0, sizeof(voice));
        memset(&data, 0, sizeof(data));
        ims_reg_status = 0;

        voice_ret = ql_nw_get_voice_reg_status(&voice);
        if (voice_ret != QL_ERR_OK)
        {
            app_log("ql_nw_get_voice_reg_status failed, ret=%d", voice_ret);
        }

        /*
         * CN: data 状态当前只用于日志诊断；CS eCall 不依赖这里主动建立 data call。
         * EN: Data status is diagnostic only here; CS eCall does not actively
         *     start a data call in this MVP.
         */
        data_ret = ql_nw_get_data_reg_status(&data);
        if (data_ret != QL_ERR_OK)
        {
            memset(&data, 0, sizeof(data));
        }

        /*
         * CN: --require-ims 打开时，IMS registered 是 NG-eCall/IMS 测试的必要条件。
         * EN: When --require-ims is set, IMS registration is required for the
         *     NG-eCall/IMS test path.
         */
        ims_ret = ql_nw_get_ims_reg_status(&ims_reg_status);
        if (ims_ret != QL_ERR_OK)
        {
            ims_reg_status = 0;
        }

        /*
         * CN:
         * 默认 CS eCall 必须是 GSM/UMTS-family RAT；--require-ims 表示本次是
         * NG-eCall/IMS 平台测试，所以不套用 CS RAT 规则。
         *
         * EN:
         * Default CS eCall must use a GSM/UMTS-family RAT. --require-ims means
         * this is an NG-eCall/IMS platform test, so CS RAT rules are not applied.
         */
        rat_ok = cfg->require_ims || radio_tech_allows_cs_ecall(voice.radio_tech);
        voice_ok = (voice_ret == QL_ERR_OK) &&
                   reg_state_allows_call(cfg, voice.reg_state) &&
                   rat_ok;
        ims_ok = !cfg->require_ims || ims_reg_status == 1U;

        app_log("network status: voice_ret=%d voice_reg=%d voice_rat=%d(%s) data_ret=%d data_reg=%d data_rat=%d(%s) ims_ret=%d ims=%u waited=%d/%d",
                voice_ret,
                voice.reg_state,
                voice.radio_tech,
                radio_tech_name(voice.radio_tech),
                data_ret,
                data.reg_state,
                data.radio_tech,
                radio_tech_name(data.radio_tech),
                ims_ret,
                (unsigned int)ims_reg_status,
                waited,
                cfg->network_timeout_sec);

        if (voice_ret == QL_ERR_OK &&
            reg_state_allows_call(cfg, voice.reg_state) &&
            !rat_ok)
        {
            app_log("Voice registered but RAT %d(%s) is not GSM/UMTS-family for CS eCall test; use --require-ims only for an NG-eCall/IMS test platform.",
                    voice.radio_tech,
                    radio_tech_name(voice.radio_tech));
        }

        if (voice_ok && ims_ok)
        {
            app_log("Network ready for %s mode", cfg->require_ims ? "NG-eCall/IMS" : "CS eCall");
            ql_nw_deinit();
            return QL_ERR_OK;
        }

        if (waited < cfg->network_timeout_sec)
        {
            sleep(1);
        }
    }

    ql_nw_deinit();
    if (!g_running)
    {
        app_log("Network readiness check cancelled");
        return QL_ERR_ABORTED;
    }
    app_log("Network not ready for requested eCall mode.");
    return QL_ERR_FAILED;
}

/*
 * CN:
 * 音频初始化放在 ql_voice_init()/拨号前。eCall 文档要求 codec 和 voice function
 * 正常；这里先让 SDK audio service ready，具体麦克风/扬声器/PCM 路径仍需在
 * 真实 EVK 上单独验证。
 *
 * EN:
 * Audio is initialized before ql_voice_init()/dialing. The eCall guide requires
 * codec and voice function to work; this function makes the SDK audio service
 * ready, while the actual microphone/speaker/PCM route still needs EVK testing.
 */
static int init_audio_service(void)
{
    int ret = QL_ERR_ABORTED;
    int retry;

    for (retry = 0; retry < 5 && g_running; retry++)
    {
        ret = ql_audio_init();
        if (ret == QL_ERR_OK)
        {
            app_log("ql_audio_init ret=0 retry=%d", retry + 1);
            return QL_ERR_OK;
        }
        app_log("ql_audio_init failed, ret=%d, retry=%d", ret, retry + 1);
        sleep(1);
    }

    if (!g_running)
    {
        return QL_ERR_ABORTED;
    }
    return ret;
}

/*
 * CN:
 * 构造 EN 15722 MSD：
 * - version 使用 ASN1_ECALL_MSD_VERSION_2。
 * - control 里写入自动/手动触发、test eCall 标志、位置可信度、车辆类型。
 * - VIN 按 WMI/VDS/VIS 拆到 msd_vin_t。
 * - 经纬度如果未知，使用 EN 15722 unknown value。
 * - passenger count 是 optional field，只有用户提供时才置 present。
 *
 * EN:
 * Builds the EN 15722 MSD:
 * - Uses ASN1_ECALL_MSD_VERSION_2.
 * - Writes automatic/manual trigger, test-eCall flag, position trust, and
 *   vehicle type into the control field.
 * - Splits VIN into WMI/VDS/VIS fields.
 * - Uses EN 15722 unknown values when location is unavailable.
 * - Passenger count is optional and marked present only when supplied.
 */
static QL_ERR_MSD_RESULT_E build_msd(const app_config_t *cfg, uint8_t *out, uint32_t *out_len)
{
    msd_t msd;
    time_t timestamp;

    if (cfg == NULL || out == NULL || out_len == NULL)
    {
        return QL_ERR_MSD_BADPARM;
    }

    timestamp = time(NULL);
    if (timestamp < 0 || (uint64_t)timestamp > UINT32_MAX)
    {
        app_log("System time cannot be represented in the MSD timestamp");
        return QL_ERR_MSD_GENERIC;
    }

    memset(&msd, 0, sizeof(msd));
    msd.version = ASN1_ECALL_MSD_VERSION_2;
    msd.msd_msg.msd_struct.message_identifier = 1;
    msd.msd_msg.msd_struct.control.automatic_activation = cfg->automatic_activation;
    msd.msd_msg.msd_struct.control.test_ecall = !cfg->emergency;
    msd.msd_msg.msd_struct.control.position_can_be_trusted = cfg->position_trusted;
    msd.msd_msg.msd_struct.control.veh_type = MSD_VEHICLE_PASSENGER_M1;
    set_vin(&msd.msd_msg.msd_struct.veh_identification_number, cfg->vin);
    set_propulsion(&msd.msd_msg.msd_struct.veh_propulsion_storage_type, cfg->propulsion);
    msd.msd_msg.msd_struct.timestamp = (uint32_t)timestamp;
    msd.msd_msg.msd_struct.veh_location.latitude = cfg->has_latitude ? cfg->latitude : APP_UNKNOWN_LATLON;
    msd.msd_msg.msd_struct.veh_location.longitude = cfg->has_longitude ? cfg->longitude : APP_UNKNOWN_LATLON;
    msd.msd_msg.msd_struct.veh_direction = cfg->has_direction ? cfg->direction : APP_UNKNOWN_DIRECTION;

    if (cfg->has_passengers)
    {
        /*
         * CN: passenger count 是 optional 字段，必须同时置 present bit 和实际数值。
         * EN: Passenger count is optional, so both the present bit and value
         *     must be set together.
         */
        msd.msd_msg.msd_struct.number_of_passengers_pres = true;
        msd.msd_msg.msd_struct.number_of_passengers = cfg->passengers;
    }

    /*
     * CN: 编码逻辑使用 Quectel sample 的 ql_msd_encode()，避免手写 ASN.1 bit packing。
     * EN: Encoding uses the Quectel sample ql_msd_encode() instead of hand-coded
     *     ASN.1 bit packing.
     */
    return ql_msd_encode(out, out_len, msd);
}

/*
 * CN:
 * 初始化 voice service。这里做重试，是因为远程 EVK 刚启动或服务刚恢复时，
 * ql_voice_init() 可能暂时失败。
 *
 * EN:
 * Initializes the voice service with retries. On a remote EVK, ql_voice_init()
 * may temporarily fail while the service is still starting or recovering.
 */
static int init_voice_service(void)
{
    int ret = QL_ERR_ABORTED;
    int retry;

    /* Voice guide section 4.3.1 recommends a 30-second startup retry window. */
    for (retry = 0; retry < 30 && g_running; retry++)
    {
        ret = ql_voice_init();
        if (ret == QL_ERR_OK)
        {
            app_log("ql_voice_init ret=0 retry=%d", retry + 1);
            return QL_ERR_OK;
        }
        app_log("ql_voice_init failed, ret=%d, retry=%d", ret, retry + 1);
        sleep(1);
    }

    if (!g_running)
    {
        return QL_ERR_ABORTED;
    }
    return ret;
}

/*
 * CN:
 * 响应 NG-eCall PULL MSD。注意：这个函数只能由 worker 调用，不能由
 * ecall_ims_send_msd_cb() 直接调用，否则会违反 Quectel callback 限制。
 *
 * EN:
 * Responds to NG-eCall PULL MSD. This function must be called only by the
 * worker thread, never directly by ecall_ims_send_msd_cb(), otherwise it would
 * violate the Quectel callback restriction.
 */
static int send_pull_msd_response(uint32_t trans_id)
{
    uint8_t msd[QL_VOICE_MAX_ECALL_MSD] = {0};
    uint32_t msd_len = 0;
    int ret;

    if (!copy_last_msd(msd, &msd_len))
    {
        app_log("[ecall] cannot send PULL MSD: no encoded MSD is available");
        return QL_ERR_FAILED;
    }

    ret = ql_voice_ecall_ims_send_msd(trans_id, msd, msd_len);
    app_log("[ecall] ql_voice_ecall_ims_send_msd trans_id=%u len=%u ret=%d",
            (unsigned int)trans_id,
            (unsigned int)msd_len,
            ret);
    return ret;
}

/*
 * CN:
 * 向模块更新当前 MSD。当前 MVP 使用最近一次编码好的 MSD；如果后续接入 CAN/crash
 * trigger，可以在 worker 中先刷新车辆状态再重新编码。
 *
 * EN:
 * Updates the current MSD in the module. The MVP reuses the latest encoded MSD.
 * After CAN/crash-trigger integration, the worker can refresh vehicle state and
 * re-encode the MSD before updating.
 */
static int update_msd_snapshot(const uint8_t *msd,
                               uint32_t msd_len,
                               const char *reason)
{
    int ret;

    if (msd == NULL || msd_len == 0U || msd_len > QL_VOICE_MAX_ECALL_MSD)
    {
        return QL_ERR_INVALID_ARG;
    }

    ret = ql_voice_ecall_update_msd(msd, msd_len);
    app_log("[ecall] ql_voice_ecall_update_msd reason=%s len=%u ret=%d",
            reason,
            (unsigned int)msd_len,
            ret);
    return ret;
}

static int update_latest_committed_msd(const char *reason)
{
    uint8_t msd[QL_VOICE_MAX_ECALL_MSD] = {0};
    uint32_t msd_len = 0;

    if (!copy_last_msd(msd, &msd_len))
    {
        app_log("[ecall] cannot update MSD for %s: no committed MSD is available",
                reason);
        return QL_ERR_FAILED;
    }
    return update_msd_snapshot(msd, msd_len, reason);
}

static void complete_work_item(app_work_completion_t *completion,
                               int platform_result)
{
    if (completion == NULL)
    {
        return;
    }

    pthread_mutex_lock(&completion->lock);
    completion->platform_result = platform_result;
    completion->done = true;
    pthread_cond_signal(&completion->cond);
    pthread_mutex_unlock(&completion->lock);
    release_work_completion(completion);
}

/*
 * CN:
 * eCall worker 是 callback 和 Quectel eCall API 之间的隔离层。它优先处理 critical
 * queue 中的 PULL/UPDATE，再处理普通日志。退出时会报告 drop count，方便判断测试
 * 中是否发生过队列压力。
 *
 * EN:
 * The eCall worker is the isolation layer between callbacks and Quectel eCall
 * APIs. It serves critical PULL/UPDATE work before normal logs. On exit it
 * reports drop counts so tests can reveal queue pressure.
 */
static void *ecall_worker_main(void *arg)
{
    app_work_item_t item;

    (void)arg;
    app_log("eCall worker started");

    while (dequeue_ecall_work(&item))
    {
        switch (item.type)
        {
        case APP_WORK_LOG:
            app_log("%s", item.text);
            break;
        case APP_WORK_SEND_PULL_MSD:
            (void)send_pull_msd_response(item.trans_id);
            break;
        case APP_WORK_UPDATE_MSD:
        {
            const char *reason = item.text[0] != '\0' ? item.text : "requested";
            int update_result = item.msd_len > 0U
                                    ? update_msd_snapshot(item.msd,
                                                          item.msd_len,
                                                          reason)
                                    : update_latest_committed_msd(reason);
            if (update_result == QL_ERR_OK && item.msd_len > 0U)
            {
                /* Commit client data before dequeuing a later PULL/update. */
                store_last_msd(item.msd, item.msd_len);
            }
            complete_work_item(item.completion, update_result);
            break;
        }
        case APP_WORK_VOICE_STATE:
            core_handle_voice_state(item.trans_id,
                                    item.value1,
                                    item.value2,
                                    item.value3);
            break;
        case APP_WORK_MSD_STATUS:
            core_handle_msd_status(item.trans_id, item.value1);
            break;
        case APP_WORK_FAULT:
            core_handle_fault(item.value1,
                              item.source[0] != '\0' ? item.source : "voice-service",
                              item.text[0] != '\0' ? item.text : "voice service failure");
            break;
        default:
            app_log("[ecall] unknown worker item type=%d", item.type);
            break;
        }
    }

    {
        int critical_drop_count =
            __sync_fetch_and_add(&g_critical_drop_count, 0);
        int log_drop_count = __sync_fetch_and_add(&g_log_drop_count, 0);

        if (critical_drop_count > 0)
        {
            app_log("eCall worker dropped %d critical item(s)",
                    critical_drop_count);
        }
        if (log_drop_count > 0)
        {
            app_log("eCall worker dropped %d log item(s)", log_drop_count);
        }
    }
    app_log("eCall worker stopped");
    return NULL;
}

/*
 * CN:
 * 启动 worker 前清空队列和 drop 计数，保证每次拨号测试的日志是独立的。
 *
 * EN:
 * Clears queues and drop counters before starting the worker so each dialing
 * test has independent diagnostics.
 */
static int start_ecall_worker(pthread_t *thread)
{
    int ret;

    if (!g_running)
    {
        return QL_ERR_ABORTED;
    }

    pthread_mutex_lock(&g_work_lock);
    g_log_head = 0;
    g_log_tail = 0;
    g_log_count = 0;
    g_critical_head = 0;
    g_critical_tail = 0;
    g_critical_count = 0;
    g_work_stop = false;
    g_log_drop_count = 0;
    g_critical_drop_count = 0;
    pthread_mutex_unlock(&g_work_lock);

    ret = pthread_create(thread, NULL, ecall_worker_main, NULL);
    if (ret != 0)
    {
        app_log("pthread_create for eCall worker failed, ret=%d", ret);
        return ret;
    }

    return QL_ERR_OK;
}

/*
 * CN: 停止 worker 时先发 stop signal，再 pthread_join，确保队列里已取出的任务完成。
 * EN: Worker shutdown signals stop first, then pthread_join waits for any
 *     already-dequeued work to finish.
 */
static void stop_ecall_worker(pthread_t *thread, bool *started)
{
    if (!*started)
    {
        return;
    }

    request_ecall_worker_stop();
    (void)pthread_join(*thread, NULL);
    *started = false;
}

/*
 * Bind the first callback observed after this operation's dial request to its
 * Quectel call id. Later callbacks for another eCall id are ignored, including
 * END records, so a stale/parallel call cannot terminate the current operation.
 */
static bool core_accept_callback_call_id(uint32_t call_id)
{
    uint32_t expected;

    if (call_id == 0U || !g_core_callback_window)
    {
        return false;
    }

    expected = g_core_active_call_id;
    if (expected == call_id)
    {
        return true;
    }
    if (expected != 0U)
    {
        return false;
    }

    return atomic_compare_exchange_strong(&g_core_active_call_id,
                                          &expected,
                                          call_id) ||
           expected == call_id;
}

static bool monotonic_deadline_after_seconds(uint32_t seconds,
                                             struct timespec *deadline)
{
    if (deadline == NULL || clock_gettime(CLOCK_MONOTONIC, deadline) != 0)
    {
        return false;
    }
    deadline->tv_sec += (time_t)seconds;
    return true;
}

static bool monotonic_deadline_reached(const struct timespec *deadline)
{
    struct timespec now;

    if (deadline == NULL || clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    {
        /* Fail safe: never let a broken clock disable a termination deadline. */
        return true;
    }
    return now.tv_sec > deadline->tv_sec ||
           (now.tv_sec == deadline->tv_sec && now.tv_nsec >= deadline->tv_nsec);
}

static bool wait_for_voice_end_confirmation(uint32_t timeout_seconds)
{
    struct timespec deadline;
    const struct timespec pause = {0, APP_TERMINATION_POLL_INTERVAL_NS};

    if (g_core_voice_end_observed)
    {
        return true;
    }
    if (!monotonic_deadline_after_seconds(timeout_seconds, &deadline))
    {
        return false;
    }

    while (!g_core_voice_end_observed && !monotonic_deadline_reached(&deadline))
    {
        (void)nanosleep(&pause, NULL);
    }
    return g_core_voice_end_observed;
}

/*
 * CN:
 * 所有 voice/eCall callback 都只做轻量入队或设置原子标志，不直接调用 Quectel
 * eCall API，也不做文件 I/O。关键队列只持有很短的 mutex 临界区。
 *
 * EN:
 * All voice/eCall callbacks only enqueue lightweight work or set atomic flags.
 * They do not call Quectel eCall APIs or perform file I/O. The critical queue
 * holds only a short mutex-protected section.
 */
static void voice_call_cb(ql_voice_record_array_t *arr)
{
    int i;
    int record_count;

    if (arr == NULL)
    {
        enqueue_ecall_log("[voice] call cb with NULL records");
        return;
    }

    record_count = arr->len;
    if (record_count < 0)
    {
        enqueue_ecall_log("[voice] invalid call record len: %d", arr->len);
        return;
    }
    if (record_count > QL_VOICE_MAX_RECORDS)
    {
        enqueue_ecall_log("[voice] call records truncated: %d -> %d",
                          arr->len,
                          QL_VOICE_MAX_RECORDS);
        record_count = QL_VOICE_MAX_RECORDS;
    }

    enqueue_ecall_log("[voice] call records: %d", record_count);
    for (i = 0; i < record_count; i++)
    {
        bool voice_state_queued;

        enqueue_ecall_log("[voice] id=%u state=%d type=%d dir=%d end=%d sip=%d number=%s",
                          (unsigned int)arr->records[i].id,
                          arr->records[i].state,
                          arr->records[i].call_type,
                          arr->records[i].dir,
                          arr->records[i].end_reason,
                          arr->records[i].sip_error_code,
                          arr->records[i].number);
        if (arr->records[i].call_type != QL_VOICE_CALL_TYPE_ECALL)
        {
            continue;
        }
        if (!core_accept_callback_call_id(arr->records[i].id))
        {
            continue;
        }
        voice_state_queued = enqueue_voice_state(arr->records[i].id,
                                                 arr->records[i].state,
                                                 arr->records[i].end_reason,
                                                 arr->records[i].sip_error_code);
        if (arr->records[i].state == QL_VOICE_STATE_END)
        {
            /* The id was accepted above; a full queue must not hang this call. */
            g_core_voice_end_observed = true;
            if (!voice_state_queued)
            {
                g_core_async_fault_code = -EAGAIN;
                g_core_async_fault_pending = true;
            }
            g_running = 0;
        }
    }
}

/*
 * CN: eCall event callback 只记录事件和入队 update，不直接调用 eCall API。
 * EN: eCall event callback only logs events and enqueues update work; it does
 *     not call eCall APIs directly.
 */
static void ecall_event_cb(ql_voice_ecall_event_t *event)
{
    bool should_update_msd;

    if (event == NULL)
    {
        enqueue_ecall_log("[ecall] event cb with NULL event");
        return;
    }

    /*
     * CN: PSAP 要求更新 MSD 时只入队，具体更新动作由 worker 稍后执行。
     * EN: When PSAP requests an MSD update, enqueue only; the worker performs
     *     the actual update later.
     */
    should_update_msd = g_auto_update_msd_enabled &&
                        event->msdupdate == QL_VOICE_ECALL_EVENT_MSDUPDATE_PSAP_REQURE_UPDATE_MSD;
    if (should_update_msd)
    {
        if (!enqueue_msd_update("psap-request"))
        {
            enqueue_core_fault(QL_ERR_FAILED,
                               "ecall-event",
                               "cannot queue PSAP MSD update request");
        }
    }

    /* Despite its name, the guide (section 4.3.7.3) defines this value as
     * successful IVS reset, not a failure of the active operation. */
    if (event->fail != QL_VOICE_ECALL_EVENT_FAIL_NONE &&
        event->fail != QL_VOICE_ECALL_EVENT_FAIL_IVS_RESET_TIMEOUT)
    {
        enqueue_core_fault(event->fail, "ecall-event", "Quectel eCall event reported a failure");
    }

    enqueue_ecall_log("[ecall] event fail=%d process=%d msd_update=%d establish=%d hack=%u extend=%d",
                      event->fail,
                      event->process,
                      event->msdupdate,
                      event->establish,
                      (unsigned int)event->hack_code,
                      event->extend_state);
}

/* CN: MSD 传输状态 callback，仅入队日志。EN: MSD transfer status callback; log-only via queue. */
static void ecall_status_cb(uint32_t id, QL_VOICE_ECALL_MSD_TRANS_STATUS_E status)
{
    if (core_accept_callback_call_id(id))
    {
        enqueue_msd_status(id, status);
    }
    enqueue_ecall_log("[ecall] call_id=%u msd_status=%d", (unsigned int)id, status);
}

/* CN: NG-eCall PULL callback，仅入队 trans_id。EN: NG-eCall PULL callback; enqueues trans_id only. */
static void ecall_ims_send_msd_cb(uint32_t trans_id)
{
    /*
     * CN: PULL callback 里不能直接发送 MSD，只能把 trans_id 入队交给 worker。
     * EN: The PULL callback must not send MSD directly; it only enqueues the
     *     transaction id for the worker.
     */
    if (g_pull_msd_response_enabled)
    {
        if (!enqueue_pull_msd_response(trans_id))
        {
            enqueue_core_fault(QL_ERR_FAILED,
                               "ims-pull",
                               "cannot queue mandatory PULL MSD response");
        }
    }
    enqueue_ecall_log("[ecall] PULL MSD requested, trans_id=%u", (unsigned int)trans_id);
}

/* CN: voice service 错误时请求主循环退出。EN: On voice service error, request main-loop exit. */
static void voice_service_error_cb(int error)
{
    enqueue_core_fault(error, "voice-service", "Quectel voice service error");
    enqueue_ecall_log("[voice] service error=%d", error);
    g_running = 0;
}

/*
 * CN:
 * 注册所有 voice/eCall callback。注册完成后，SDK 可以从自己的线程触发这些
 * callback，所以 worker 必须先启动，callback 也必须保持轻量。
 *
 * EN:
 * Registers all voice/eCall callbacks. After registration the SDK may invoke
 * them from its own threads, so the worker must already exist and callbacks
 * must remain lightweight.
 */
static int register_voice_callbacks(void)
{
    int ret = QL_ERR_ABORTED;
    int retry;

    for (retry = 0; retry < 10 && g_running; retry++)
    {
        ret = ql_voice_set_call_cb(voice_call_cb);
        if (ret != QL_ERR_OK)
            goto retry_register;

        ret = ql_voice_ecall_set_event_cb(ecall_event_cb);
        if (ret != QL_ERR_OK)
            goto retry_register;

        ret = ql_voice_ecall_set_status_cb(ecall_status_cb);
        if (ret != QL_ERR_OK)
            goto retry_register;

        ret = ql_voice_ecall_set_ims_send_msd_cb(ecall_ims_send_msd_cb);
        if (ret != QL_ERR_OK)
            goto retry_register;

        ret = ql_voice_set_service_error_cb(voice_service_error_cb);
        if (ret == QL_ERR_OK)
        {
            app_log("Voice/eCall callbacks registered retry=%d", retry + 1);
            return QL_ERR_OK;
        }

retry_register:
        app_log("Voice/eCall callback registration failed, ret=%d retry=%d", ret, retry + 1);
        sleep(1);
    }

    if (!g_running)
    {
        return QL_ERR_ABORTED;
    }
    return ret;
}

/*
 * CN:
 * 配置 eCall runtime。当前 MVP 使用文档中的核心配置：
 * enable=1、voice_mute=1、normal mode、report_event=1、EU standard、
 * ecall_use_sim_num=0。timer/redial 暂用模块默认值，等 eCall tester 阶段再细调。
 *
 * EN:
 * Configures the eCall runtime. The MVP sets the document-relevant core fields:
 * enable=1, voice_mute=1, normal mode, report_event=1, EU standard, and
 * ecall_use_sim_num=0. Timers/redial use module defaults until eCall tester
 * tuning is available.
 */
static int configure_ecall_runtime(void)
{
    ql_voice_ecall_config_t config;
    int item;
    int ret = QL_ERR_ABORTED;
    int retry;

    memset(&config, 0, sizeof(config));
    item = QL_VOICE_ECALL_CONFIG_ENABLE |
           QL_VOICE_ECALL_CONFIG_VOICE_MUTE |
           QL_VOICE_ECALL_CONFIG_MODE |
           QL_VOICE_ECALL_CONFIG_REPORT_EVENT |
           QL_VOICE_ECALL_CONFIG_STANDARD |
           QL_VOICE_ECALL_CONFIG_USE_SIM_NUM;

    /*
     * CN:
     * 这些字段是 MVP 必须显式设置的 eCall runtime 配置。timer/redial 暂不写死，
     * 保留模块默认值，等 eCall tester/PSAP simulator 阶段再按测试规范调。
     *
     * EN:
     * These are the eCall runtime fields the MVP sets explicitly. Timers/redial
     * are not hard-coded yet; module defaults are kept until eCall tester/PSAP
     * simulator tuning defines exact values.
     */
    config.enable = 1;
    config.voice_mute = 1;
    config.mode = QL_VOICE_ECALL_MODE_NORMAL;
    config.report_event = 1;
    config.standard = 0;
    config.ecall_use_sim_num = 0;

    for (retry = 0; retry < 10 && g_running; retry++)
    {
        ret = ql_voice_ecall_set_config(item, &config);
        app_log("ql_voice_ecall_set_config ret=%d retry=%d enable=%u voice_mute=%u mode=%d report_event=%u standard=%u use_sim_num=%u",
                ret,
                retry + 1,
                (unsigned int)config.enable,
                (unsigned int)config.voice_mute,
                config.mode,
                (unsigned int)config.report_event,
                (unsigned int)config.standard,
                (unsigned int)config.ecall_use_sim_num);
        if (ret == QL_ERR_OK)
        {
            return QL_ERR_OK;
        }
        sleep(1);
    }

    if (!g_running)
    {
        return QL_ERR_ABORTED;
    }
    return ret;
}

/*
 * CN:
 * 发起 eCall。test eCall 需要 test_number；emergency eCall 不写 test_number，
 * 但 parse_args() 已经要求用户显式 --confirm-emergency，避免误拨真实紧急号码。
 *
 * EN:
 * Starts the eCall. Test eCall uses test_number; emergency eCall leaves it
 * empty. parse_args() has already required --confirm-emergency to avoid
 * accidental real emergency dialing.
 */
static int dial_ecall(const app_config_t *cfg, const uint8_t *msd, uint32_t msd_len)
{
    ql_voice_ecall_info_t info;
    int ret;

    if (cfg == NULL || msd == NULL || msd_len == 0U)
    {
        return QL_ERR_INVALID_ARG;
    }

    memset(&info, 0, sizeof(info));
    if (msd_len > sizeof(info.msd))
    {
        app_log("MSD too long for ql_voice_ecall_info_t: %u", (unsigned int)msd_len);
        return QL_ERR_INVALID_ARG;
    }

    memcpy(info.msd, msd, msd_len);
    info.msd_len = msd_len;
    info.type = cfg->emergency ? QL_VOICE_ECALL_TYPE_EMERGENCY : QL_VOICE_ECALL_TYPE_TEST;
    info.auto_trigger = cfg->auto_trigger;

    if (!cfg->emergency)
    {
        /*
         * CN: 只有 test eCall 写入测试号码；emergency eCall 由模块/网络紧急呼叫逻辑处理。
         * EN: Only test eCall carries a test number; emergency eCall is handled
         *     through the module/network emergency-call path.
         */
        copy_cstr(info.test_number, sizeof(info.test_number), cfg->test_number);
    }

    if (!g_running)
    {
        app_log("eCall cancelled before ql_voice_ecall_dial");
        return QL_ERR_ABORTED;
    }

    ret = ql_voice_ecall_dial(&info);
    app_log("ql_voice_ecall_dial ret=%d", ret);
    return ret;
}

/* A previous process/call may still own the modem, including after an
 * unconfirmed hangup. Never rely on our operation thread being idle alone. */
static int verify_modem_idle(void)
{
    ql_voice_record_array_t records = {0};
    int ret = ql_voice_get_records(&records);
    if (ret != QL_ERR_OK)
    {
        return ret;
    }
    if (records.len < 0 || records.len > QL_VOICE_MAX_RECORDS)
    {
        return QL_ERR_FAILED;
    }
    for (int i = 0; i < records.len; ++i)
    {
        if (records.records[i].state != QL_VOICE_STATE_END)
        {
            return -EBUSY;
        }
    }
    return QL_ERR_OK;
}

static const char *core_propulsion_name(ecall_core_propulsion_t propulsion)
{
    switch (propulsion)
    {
    case ECALL_CORE_PROPULSION_GASOLINE:
        return "gasoline";
    case ECALL_CORE_PROPULSION_DIESEL:
        return "diesel";
    case ECALL_CORE_PROPULSION_NATURAL_GAS:
        return "naturalgas";
    case ECALL_CORE_PROPULSION_PROPANE:
        return "propane";
    case ECALL_CORE_PROPULSION_ELECTRIC:
        return "electric";
    case ECALL_CORE_PROPULSION_HYDROGEN:
        return "hydrogen";
    case ECALL_CORE_PROPULSION_OTHER:
        return "other";
    case ECALL_CORE_PROPULSION_HYBRID:
        return "hybrid";
    default:
        return NULL;
    }
}

static bool core_vehicle_data_valid(const ecall_core_vehicle_data_t *vehicle)
{
    size_t i;

    if (vehicle == NULL ||
        strnlen(vehicle->vin, sizeof(vehicle->vin)) != ECALL_CORE_VIN_LENGTH ||
        core_propulsion_name(vehicle->propulsion) == NULL)
    {
        return false;
    }
    for (i = 0; i < ECALL_CORE_VIN_LENGTH; i++)
    {
        if (!vin_char_allowed((char)toupper((unsigned char)vehicle->vin[i])))
        {
            return false;
        }
    }
    if (vehicle->position_valid &&
        (vehicle->latitude_milliarcseconds < -324000000 ||
         vehicle->latitude_milliarcseconds > 324000000 ||
         vehicle->longitude_milliarcseconds < -648000000 ||
         vehicle->longitude_milliarcseconds > 648000000))
    {
        return false;
    }
    if (vehicle->direction_valid && vehicle->direction_2deg > 179)
    {
        return false;
    }
    return true;
}

static bool core_start_request_valid(const ecall_core_start_request_t *request)
{
    if (request == NULL || request->client_id == 0U ||
        request->client_request_id == 0 ||
        !core_vehicle_data_valid(&request->vehicle))
    {
        return false;
    }
    if (!request->emergency &&
        (strnlen(request->test_number, sizeof(request->test_number)) ==
             sizeof(request->test_number) ||
         !phone_number_string_valid(request->test_number)))
    {
        return false;
    }
    return true;
}

static bool core_vehicle_data_equal(const ecall_core_vehicle_data_t *left,
                                    const ecall_core_vehicle_data_t *right)
{
    return strcmp(left->vin, right->vin) == 0 &&
           left->propulsion == right->propulsion &&
           left->position_valid == right->position_valid &&
           left->latitude_milliarcseconds == right->latitude_milliarcseconds &&
           left->longitude_milliarcseconds == right->longitude_milliarcseconds &&
           left->position_trusted == right->position_trusted &&
           left->direction_valid == right->direction_valid &&
           left->direction_2deg == right->direction_2deg &&
           left->passenger_count_valid == right->passenger_count_valid &&
           left->passenger_count == right->passenger_count;
}

static bool core_start_requests_equal(const ecall_core_start_request_t *left,
                                      const ecall_core_start_request_t *right)
{
    return left->client_id == right->client_id &&
           left->client_request_id == right->client_request_id &&
           left->emergency == right->emergency &&
           left->automatic_activation == right->automatic_activation &&
           left->acquire_gnss == right->acquire_gnss &&
           left->require_ims == right->require_ims &&
           strcmp(left->test_number, right->test_number) == 0 &&
           core_vehicle_data_equal(&left->vehicle, &right->vehicle);
}

static void core_vehicle_to_config(const ecall_core_vehicle_data_t *vehicle,
                                   app_config_t *cfg)
{
    size_t i;

    copy_cstr(cfg->vin, sizeof(cfg->vin), vehicle->vin);
    for (i = 0; i < ECALL_CORE_VIN_LENGTH; i++)
    {
        cfg->vin[i] = (char)toupper((unsigned char)cfg->vin[i]);
    }
    copy_cstr(cfg->propulsion,
              sizeof(cfg->propulsion),
              core_propulsion_name(vehicle->propulsion));

    cfg->has_latitude = vehicle->position_valid != 0;
    cfg->has_longitude = vehicle->position_valid != 0;
    cfg->latitude = vehicle->latitude_milliarcseconds;
    cfg->longitude = vehicle->longitude_milliarcseconds;
    cfg->force_untrusted_position = vehicle->position_valid &&
                                    !vehicle->position_trusted;
    cfg->has_direction = vehicle->direction_valid != 0;
    cfg->direction = vehicle->direction_2deg;
    cfg->has_passengers = vehicle->passenger_count_valid != 0;
    cfg->passengers = vehicle->passenger_count;
    update_position_trust(cfg);
}

static void core_request_to_config(const ecall_core_start_request_t *request,
                                   app_config_t *cfg)
{
    init_default_config(cfg);
    cfg->dial = true;
    cfg->emergency = request->emergency != 0;
    cfg->emergency_confirmed = cfg->emergency;
    cfg->automatic_activation = request->automatic_activation != 0;
    cfg->auto_trigger = cfg->automatic_activation ? 1 : 0;
    cfg->use_gnss = request->acquire_gnss != 0;
    cfg->require_ims = request->require_ims != 0;
    cfg->auto_update_msd = true;
    cfg->disable_pull_msd_response = false;
    copy_cstr(cfg->test_number, sizeof(cfg->test_number), request->test_number);
    core_vehicle_to_config(&request->vehicle, cfg);
}

static void core_mark_thread_finished(void)
{
    pthread_mutex_lock(&g_core_lock);
    g_core_thread_running = false;
    pthread_cond_broadcast(&g_core_cond);
    pthread_mutex_unlock(&g_core_lock);
}

static void *ecall_core_operation_main(void *arg)
{
    ecall_core_start_request_t request;
    app_config_t cfg;
    uint8_t msd[QL_VOICE_MAX_ECALL_MSD] = {0};
    uint32_t msd_len = 0;
    QL_ERR_MSD_RESULT_E msd_ret;
    int ret = QL_ERR_OK;
    bool audio_initialized = false;
    bool voice_initialized = false;
    bool ecall_worker_started = false;
    bool failed = false;
    bool cancelled;
    bool dial_accepted = false;
    bool watchdog_expired = false;
    bool termination_unconfirmed = false;
    int termination_code = 0;
    int hangup_ret = QL_ERR_OK;
    uint32_t hangup_timeout_seconds;
    uint32_t test_max_duration_seconds = 0U;
    struct timespec test_deadline;
    const char *failure_detail = NULL;
    pthread_t ecall_worker;

    (void)arg;
    pthread_mutex_lock(&g_core_lock);
    request = g_core_request;
    pthread_mutex_unlock(&g_core_lock);
    core_request_to_config(&request, &cfg);

    g_pull_msd_response_enabled = 1;
    g_auto_update_msd_enabled = 1;
    core_set_state(ECALL_CORE_STATE_PREPARING, 0, "preparing eCall");

    if (cfg.use_gnss)
    {
        ret = collect_gnss_position(&cfg);
        if (ret != QL_ERR_OK)
        {
            failed = !core_cancel_or_shutdown_requested();
            failure_detail = "GNSS collection failed";
            goto cleanup;
        }
    }

    msd_ret = build_msd(&cfg, msd, &msd_len);
    if (msd_ret != QL_ERR_MSD_SUCCESS)
    {
        ret = (int)msd_ret;
        failed = true;
        failure_detail = "MSD encoding failed";
        goto cleanup;
    }
    store_last_msd(msd, msd_len);
    app_log("SOME/IP operation MSD length=%u bytes", (unsigned int)msd_len);
    log_msd_hex(msd, msd_len);

    if (core_cancel_or_shutdown_requested())
    {
        goto cleanup;
    }

    ret = wait_for_sim_ready(cfg.sim_timeout_sec);
    if (ret != QL_ERR_OK)
    {
        failed = !core_cancel_or_shutdown_requested();
        failure_detail = "SIM readiness check failed";
        goto cleanup;
    }

    ret = wait_for_network_ready(&cfg);
    if (ret != QL_ERR_OK)
    {
        failed = !core_cancel_or_shutdown_requested();
        failure_detail = "network readiness check failed";
        goto cleanup;
    }

    ret = init_audio_service();
    if (ret != QL_ERR_OK)
    {
        failed = true;
        failure_detail = "audio initialisation failed";
        goto cleanup;
    }
    audio_initialized = true;

    ret = init_voice_service();
    if (ret != QL_ERR_OK)
    {
        failed = !core_cancel_or_shutdown_requested();
        failure_detail = "voice initialisation failed";
        goto cleanup;
    }
    voice_initialized = true;

    ret = verify_modem_idle();
    if (ret != QL_ERR_OK)
    {
        failed = true;
        failure_detail = "modem idle state not confirmed; refusing another dial";
        goto cleanup;
    }

    ret = start_ecall_worker(&ecall_worker);
    if (ret != QL_ERR_OK)
    {
        failed = true;
        failure_detail = "eCall worker start failed";
        goto cleanup;
    }
    ecall_worker_started = true;

    ret = register_voice_callbacks();
    if (ret != QL_ERR_OK)
    {
        failed = !core_cancel_or_shutdown_requested();
        failure_detail = "voice callback registration failed";
        goto cleanup;
    }

    ret = configure_ecall_runtime();
    if (ret != QL_ERR_OK)
    {
        failed = !core_cancel_or_shutdown_requested();
        failure_detail = "eCall runtime configuration failed";
        goto cleanup;
    }

    if (core_cancel_or_shutdown_requested())
    {
        goto cleanup;
    }

    if (!cfg.emergency)
    {
        test_max_duration_seconds = atomic_load_explicit(
            &g_core_test_call_max_duration_seconds,
            memory_order_relaxed);
        if (!monotonic_deadline_after_seconds(test_max_duration_seconds,
                                              &test_deadline))
        {
            ret = errno != 0 ? -errno : QL_ERR_FAILED;
            failed = true;
            failure_detail = "cannot start TEST call safety watchdog";
            goto cleanup;
        }
    }

    /* Only callbacks observed inside this operation's dial window may bind a call. */
    g_core_active_call_id = 0U;
    g_core_voice_end_observed = false;
    g_core_callback_window = true;
    core_set_state(ECALL_CORE_STATE_DIALING, 0, "submitting eCall dial request");
    ret = dial_ecall(&cfg, msd, msd_len);
    if (ret != QL_ERR_OK)
    {
        g_core_callback_window = false;
        failed = true;
        failure_detail = "eCall dial failed";
        goto cleanup;
    }
    dial_accepted = true;

    while (g_running && !core_cancel_or_shutdown_requested())
    {
        const struct timespec pause = {0, APP_TERMINATION_POLL_INTERVAL_NS};

        if (!cfg.emergency && monotonic_deadline_reached(&test_deadline))
        {
            pthread_mutex_lock(&g_core_lock);
            g_core_cancel_requested = true;
            pthread_mutex_unlock(&g_core_lock);
            watchdog_expired = true;
            core_set_state(ECALL_CORE_STATE_TERMINATING,
                           -ETIMEDOUT,
                           "TEST call server watchdog expired");
            g_running = 0;
            break;
        }
        (void)nanosleep(&pause, NULL);
    }

cleanup:
    cancelled = core_cancel_or_shutdown_requested();
    if (dial_accepted && !g_core_voice_end_observed)
    {
        core_set_state(ECALL_CORE_STATE_TERMINATING,
                       watchdog_expired ? -ETIMEDOUT : 0,
                       cancelled ? "terminating cancelled eCall"
                                 : "terminating eCall after failure");
        hangup_ret = ql_voice_ecall_hangup();
        app_log("ql_voice_ecall_hangup ret=%d", hangup_ret);
        hangup_timeout_seconds = atomic_load_explicit(
            &g_core_hangup_confirmation_timeout_seconds,
            memory_order_relaxed);
        if (!wait_for_voice_end_confirmation(hangup_timeout_seconds))
        {
            termination_unconfirmed = true;
            termination_code = hangup_ret != QL_ERR_OK ? hangup_ret : -ETIMEDOUT;
        }
    }

    /* Ignore any callback that arrives after this operation starts teardown. */
    g_core_callback_window = false;

    stop_ecall_worker(&ecall_worker, &ecall_worker_started);
    if (voice_initialized)
    {
        ql_voice_deinit();
    }
    if (audio_initialized)
    {
        ql_audio_deinit();
    }

    if (!cancelled && g_core_async_fault_pending)
    {
        failed = true;
        ret = (int)g_core_async_fault_code;
        failure_detail = "Quectel callback reported a fatal error";
        g_core_async_fault_pending = 0;
    }

    if (termination_unconfirmed)
    {
        core_set_state(ECALL_CORE_STATE_FAILED,
                       termination_code,
                       hangup_ret != QL_ERR_OK
                           ? "eCall hangup request failed; voice end unconfirmed"
                           : "eCall hangup timed out; voice end unconfirmed");
    }
    else if (cancelled)
    {
        core_set_state(ECALL_CORE_STATE_CANCELLED,
                       watchdog_expired ? -ETIMEDOUT : ret,
                       watchdog_expired
                           ? "TEST call stopped by server watchdog"
                           : (dial_accepted
                                  ? "eCall cancelled; voice end confirmed"
                                  : "eCall cancelled before dial"));
    }
    else if (failed)
    {
        core_set_state(ECALL_CORE_STATE_FAILED,
                       ret,
                       failure_detail != NULL ? failure_detail : "eCall operation failed");
    }
    else
    {
        ecall_core_status_t status;
        if (ecall_core_get_status(0U, 0U, &status) == ECALL_CORE_RESULT_OK &&
            status.state != ECALL_CORE_STATE_COMPLETED &&
            status.state != ECALL_CORE_STATE_FAILED &&
            status.state != ECALL_CORE_STATE_CANCELLED)
        {
            core_set_state(ECALL_CORE_STATE_COMPLETED, 0, "eCall completed");
        }
    }

    core_mark_thread_finished();
    return NULL;
}

ecall_core_result_t ecall_core_init(const ecall_core_config_t *config,
                                    ecall_core_event_cb_t callback,
                                    void *user_data)
{
    if (config != NULL)
    {
        size_t approved_number_length = strnlen(config->approved_test_number,
                                                sizeof(config->approved_test_number));
        if ((approved_number_length == sizeof(config->approved_test_number)) ||
            (approved_number_length > 0U &&
             !phone_number_string_valid(config->approved_test_number)) ||
            (config->test_call_max_duration_seconds != 0U &&
             (config->test_call_max_duration_seconds < APP_MIN_TEST_CALL_MAX_DURATION_SECONDS ||
              config->test_call_max_duration_seconds > APP_MAX_TEST_CALL_MAX_DURATION_SECONDS)) ||
            (config->hangup_confirmation_timeout_seconds != 0U &&
             (config->hangup_confirmation_timeout_seconds < APP_MIN_HANGUP_CONFIRMATION_TIMEOUT_SECONDS ||
              config->hangup_confirmation_timeout_seconds > APP_MAX_HANGUP_CONFIRMATION_TIMEOUT_SECONDS)))
        {
            return ECALL_CORE_RESULT_INVALID_ARGUMENT;
        }
    }

    pthread_mutex_lock(&g_core_lock);
    if (g_core_thread_running)
    {
        pthread_mutex_unlock(&g_core_lock);
        return ECALL_CORE_RESULT_BUSY;
    }

    memset(&g_core_request, 0, sizeof(g_core_request));
    memset(&g_core_status, 0, sizeof(g_core_status));
    g_core_status.state = ECALL_CORE_STATE_IDLE;
    g_core_status.msd_state = ECALL_CORE_MSD_PENDING;
    g_core_status.voice_state = ECALL_CORE_VOICE_UNSPECIFIED;
    copy_cstr(g_core_status.detail, sizeof(g_core_status.detail), "eCall core ready");
    g_core_cancel_requested = false;
    g_core_shutdown_requested = false;
    g_core_event_callback = callback;
    g_core_event_user_data = user_data;
    g_core_allow_emergency = config != NULL && config->allow_emergency != 0;
    memset(g_core_approved_test_number, 0, sizeof(g_core_approved_test_number));
    if (config != NULL)
    {
        copy_cstr(g_core_approved_test_number,
                  sizeof(g_core_approved_test_number),
                  config->approved_test_number);
    }
    atomic_store_explicit(
        &g_core_msd_update_timeout_ms,
        config != NULL && config->msd_update_timeout_ms != 0U
            ? config->msd_update_timeout_ms
            : APP_DEFAULT_MSD_UPDATE_TIMEOUT_MS,
        memory_order_relaxed);
    atomic_store_explicit(
        &g_core_test_call_max_duration_seconds,
        config != NULL && config->test_call_max_duration_seconds != 0U
            ? config->test_call_max_duration_seconds
            : APP_DEFAULT_TEST_CALL_MAX_DURATION_SECONDS,
        memory_order_relaxed);
    atomic_store_explicit(
        &g_core_hangup_confirmation_timeout_seconds,
        config != NULL && config->hangup_confirmation_timeout_seconds != 0U
            ? config->hangup_confirmation_timeout_seconds
            : APP_DEFAULT_HANGUP_CONFIRMATION_TIMEOUT_SECONDS,
        memory_order_relaxed);
    g_core_callback_window = false;
    g_core_active_call_id = 0U;
    g_core_voice_end_observed = false;
    g_core_initialized = true;
    pthread_mutex_unlock(&g_core_lock);
    return ECALL_CORE_RESULT_OK;
}

static ecall_core_result_t core_start_locked(const ecall_core_start_request_t *request,
                                              uint64_t *operation_id)
{
    pthread_attr_t attr;
    pthread_t thread;
    int ret;

    if (operation_id == NULL || !core_start_request_valid(request))
    {
        return ECALL_CORE_RESULT_INVALID_ARGUMENT;
    }

    pthread_mutex_lock(&g_core_lock);
    if (!g_core_initialized || g_core_shutdown_requested)
    {
        pthread_mutex_unlock(&g_core_lock);
        return ECALL_CORE_RESULT_NOT_ALLOWED;
    }
    if (request->emergency && !g_core_allow_emergency)
    {
        pthread_mutex_unlock(&g_core_lock);
        return ECALL_CORE_RESULT_NOT_ALLOWED;
    }
    if (!request->emergency &&
        (g_core_approved_test_number[0] == '\0' ||
         strcmp(request->test_number, g_core_approved_test_number) != 0))
    {
        pthread_mutex_unlock(&g_core_lock);
        return ECALL_CORE_RESULT_NOT_ALLOWED;
    }

    if (request->client_id == g_core_request.client_id &&
        request->client_request_id == g_core_last_client_request_id &&
        g_core_status.operation_id != 0)
    {
        if (!core_start_requests_equal(request, &g_core_request))
        {
            pthread_mutex_unlock(&g_core_lock);
            return ECALL_CORE_RESULT_INVALID_ARGUMENT;
        }
        *operation_id = g_core_status.operation_id;
        ret = g_core_thread_running
                  ? ECALL_CORE_RESULT_ACCEPTED
                  : ECALL_CORE_RESULT_OK;
        pthread_mutex_unlock(&g_core_lock);
        return (ecall_core_result_t)ret;
    }
    if (g_core_thread_running)
    {
        *operation_id = g_core_status.operation_id;
        pthread_mutex_unlock(&g_core_lock);
        return ECALL_CORE_RESULT_BUSY;
    }

    g_core_request = *request;
    g_core_last_client_request_id = request->client_request_id;
    g_core_status.operation_id = g_core_next_operation_id++;
    g_core_status.client_id = request->client_id;
    g_core_status.client_request_id = request->client_request_id;
    g_core_status.emergency = request->emergency;
    g_core_status.state = ECALL_CORE_STATE_PREPARING;
    g_core_status.call_id = 0;
    g_core_status.msd_state = ECALL_CORE_MSD_PENDING;
    g_core_status.voice_state = ECALL_CORE_VOICE_UNSPECIFIED;
    g_core_status.last_platform_code = 0;
    copy_cstr(g_core_status.detail, sizeof(g_core_status.detail), "eCall accepted");
    g_core_cancel_requested = false;
    g_core_async_fault_pending = 0;
    g_core_async_fault_code = 0;
    g_core_callback_window = false;
    g_core_active_call_id = 0U;
    g_core_voice_end_observed = false;
    g_core_thread_running = true;
    g_running = 1;
    *operation_id = g_core_status.operation_id;
    pthread_mutex_unlock(&g_core_lock);

    if (pthread_attr_init(&attr) != 0)
    {
        core_set_state(ECALL_CORE_STATE_FAILED, QL_ERR_FAILED, "cannot initialise operation thread attributes");
        core_mark_thread_finished();
        return ECALL_CORE_RESULT_INTERNAL_ERROR;
    }
    (void)pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    ret = pthread_create(&thread, &attr, ecall_core_operation_main, NULL);
    pthread_attr_destroy(&attr);
    if (ret != 0)
    {
        core_set_state(ECALL_CORE_STATE_FAILED, ret, "cannot start eCall operation thread");
        core_mark_thread_finished();
        return ECALL_CORE_RESULT_INTERNAL_ERROR;
    }
    return ECALL_CORE_RESULT_ACCEPTED;
}

ecall_core_result_t ecall_core_start(const ecall_core_start_request_t *request,
                                     uint64_t *operation_id)
{
    ecall_core_result_t result;
    if (operation_id == NULL || !core_start_request_valid(request))
    {
        return ECALL_CORE_RESULT_INVALID_ARGUMENT;
    }
    *operation_id = 0;
    /* An old update must finish submitting its work before another operation
     * can reset the shared worker queue and MSD cache. */
    if (pthread_mutex_trylock(&g_core_update_lock) != 0)
    {
        return ECALL_CORE_RESULT_BUSY;
    }
    result = core_start_locked(request, operation_id);
    pthread_mutex_unlock(&g_core_update_lock);
    return result;
}

ecall_core_result_t ecall_core_cancel(uint32_t client_id,
                                      uint64_t operation_id)
{
    if (client_id == 0U || operation_id == 0)
    {
        return ECALL_CORE_RESULT_INVALID_ARGUMENT;
    }

    pthread_mutex_lock(&g_core_lock);
    if (!g_core_initialized ||
        g_core_status.client_id != client_id ||
        g_core_status.operation_id != operation_id)
    {
        pthread_mutex_unlock(&g_core_lock);
        return ECALL_CORE_RESULT_NOT_FOUND;
    }
    if (!g_core_thread_running)
    {
        pthread_mutex_unlock(&g_core_lock);
        return ECALL_CORE_RESULT_OK;
    }

    g_core_cancel_requested = true;
    g_core_status.state = ECALL_CORE_STATE_TERMINATING;
    copy_cstr(g_core_status.detail, sizeof(g_core_status.detail), "cancellation requested");
    pthread_mutex_unlock(&g_core_lock);
    g_running = 0;
    return ECALL_CORE_RESULT_ACCEPTED;
}

ecall_core_result_t ecall_core_get_status(uint32_t client_id,
                                          uint64_t operation_id,
                                          ecall_core_status_t *status)
{
    if (status == NULL)
    {
        return ECALL_CORE_RESULT_INVALID_ARGUMENT;
    }

    pthread_mutex_lock(&g_core_lock);
    if (!g_core_initialized)
    {
        pthread_mutex_unlock(&g_core_lock);
        return ECALL_CORE_RESULT_NOT_ALLOWED;
    }
    if (operation_id != 0 && operation_id != g_core_status.operation_id)
    {
        pthread_mutex_unlock(&g_core_lock);
        return ECALL_CORE_RESULT_NOT_FOUND;
    }
    if (client_id != 0U && client_id != g_core_status.client_id)
    {
        pthread_mutex_unlock(&g_core_lock);
        return ECALL_CORE_RESULT_NOT_FOUND;
    }
    *status = g_core_status;
    pthread_mutex_unlock(&g_core_lock);
    return ECALL_CORE_RESULT_OK;
}

ecall_core_result_t ecall_core_update_vehicle_data(
    uint32_t client_id,
    uint64_t operation_id,
    const ecall_core_vehicle_data_t *vehicle_data,
    int32_t *platform_code)
{
    ecall_core_start_request_t request;
    app_config_t cfg;
    uint8_t msd[QL_VOICE_MAX_ECALL_MSD] = {0};
    uint32_t msd_len = 0;
    QL_ERR_MSD_RESULT_E msd_ret;
    int update_ret = QL_ERR_FAILED;
    ecall_core_result_t result = ECALL_CORE_RESULT_INTERNAL_ERROR;

    if (client_id == 0U || operation_id == 0 || platform_code == NULL ||
        !core_vehicle_data_valid(vehicle_data))
    {
        return ECALL_CORE_RESULT_INVALID_ARGUMENT;
    }
    *platform_code = 0;

    /* Keep concurrent SOME/IP updates ordered through modem completion. */
    if (pthread_mutex_trylock(&g_core_update_lock) != 0)
    {
        return ECALL_CORE_RESULT_BUSY;
    }

    pthread_mutex_lock(&g_core_lock);
    if (!g_core_initialized ||
        client_id != g_core_status.client_id ||
        operation_id != g_core_status.operation_id)
    {
        pthread_mutex_unlock(&g_core_lock);
        result = ECALL_CORE_RESULT_NOT_FOUND;
        goto done;
    }
    if (g_core_shutdown_requested)
    {
        pthread_mutex_unlock(&g_core_lock);
        result = ECALL_CORE_RESULT_NOT_ALLOWED;
        goto done;
    }
    if (!g_core_thread_running ||
        g_core_cancel_requested ||
        (g_core_status.state != ECALL_CORE_STATE_DIALING &&
         g_core_status.state != ECALL_CORE_STATE_ACTIVE))
    {
        pthread_mutex_unlock(&g_core_lock);
        result = ECALL_CORE_RESULT_BUSY;
        goto done;
    }
    request = g_core_request;
    request.vehicle = *vehicle_data;
    pthread_mutex_unlock(&g_core_lock);

    core_request_to_config(&request, &cfg);
    msd_ret = build_msd(&cfg, msd, &msd_len);
    if (msd_ret != QL_ERR_MSD_SUCCESS)
    {
        *platform_code = (int32_t)msd_ret;
        goto done;
    }
    if (!enqueue_msd_update_and_wait(msd,
                                     msd_len,
                                     "someip-vehicle-update",
                                     &update_ret))
    {
        *platform_code = update_ret;
        result = update_ret == -ETIMEDOUT
                     ? ECALL_CORE_RESULT_TIMEOUT
                     : (update_ret == -EAGAIN
                            ? ECALL_CORE_RESULT_BUSY
                            : ECALL_CORE_RESULT_INTERNAL_ERROR);
        goto done;
    }
    *platform_code = update_ret;
    if (update_ret != QL_ERR_OK)
    {
        pthread_mutex_lock(&g_core_lock);
        if (g_core_initialized && operation_id == g_core_status.operation_id)
        {
            g_core_status.last_platform_code = update_ret;
        }
        pthread_mutex_unlock(&g_core_lock);
        goto done;
    }

    /* The worker committed the new encoded MSD for future PULL/PSAP updates.
     * Keep g_core_request unchanged for idempotent start retries. */
    result = ECALL_CORE_RESULT_OK;

done:
    pthread_mutex_unlock(&g_core_update_lock);
    return result;
}

void ecall_core_shutdown(void)
{
    /* Serialize teardown with a possibly blocking vehicle-data update. */
    pthread_mutex_lock(&g_core_update_lock);
    pthread_mutex_lock(&g_core_lock);
    if (!g_core_initialized)
    {
        pthread_mutex_unlock(&g_core_lock);
        pthread_mutex_unlock(&g_core_update_lock);
        return;
    }

    g_core_shutdown_requested = true;
    g_core_cancel_requested = g_core_thread_running;
    g_running = 0;
    while (g_core_thread_running)
    {
        pthread_cond_wait(&g_core_cond, &g_core_lock);
    }

    g_core_event_callback = NULL;
    g_core_event_user_data = NULL;
    g_core_allow_emergency = false;
    memset(g_core_approved_test_number, 0, sizeof(g_core_approved_test_number));
    atomic_store_explicit(&g_core_msd_update_timeout_ms,
                          APP_DEFAULT_MSD_UPDATE_TIMEOUT_MS,
                          memory_order_relaxed);
    atomic_store_explicit(&g_core_test_call_max_duration_seconds,
                          APP_DEFAULT_TEST_CALL_MAX_DURATION_SECONDS,
                          memory_order_relaxed);
    atomic_store_explicit(&g_core_hangup_confirmation_timeout_seconds,
                          APP_DEFAULT_HANGUP_CONFIRMATION_TIMEOUT_SECONDS,
                          memory_order_relaxed);
    g_core_callback_window = false;
    g_core_active_call_id = 0U;
    g_core_voice_end_observed = false;
    g_core_initialized = false;
    pthread_mutex_unlock(&g_core_lock);
    pthread_mutex_unlock(&g_core_update_lock);
}

/*
 * CN:
 * 主流程顺序：
 * 1. 解析参数并打开日志。
 * 2. 可选采集 GNSS。
 * 3. 构造并缓存 MSD；没有 --dial 时到这里结束，适合安全 dry run。
 * 4. 拨号前依次检查 SIM、网络、音频。
 * 5. 初始化 voice、启动 worker、注册 callback、配置 eCall、拨号。
 * 6. 等待 callback/用户 Ctrl+C，必要时 hangup，最后清理资源。
 *
 * EN:
 * Main flow:
 * 1. Parse arguments and open logs.
 * 2. Optionally collect GNSS.
 * 3. Build and cache MSD; without --dial the app stops here for safe dry run.
 * 4. Before dialing, check SIM, network, and audio in order.
 * 5. Initialize voice, start worker, register callbacks, configure eCall, dial.
 * 6. Wait for callbacks/user Ctrl+C, optionally hang up, then clean resources.
 */
#ifndef ECALL_CORE_LIBRARY_ONLY
int main(int argc, char **argv)
{
    app_config_t cfg;
    uint8_t msd[QL_VOICE_MAX_ECALL_MSD] = {0};
    uint32_t msd_len = 0;
    QL_ERR_MSD_RESULT_E msd_ret;
    int ret;
    bool audio_initialized = false;
    bool voice_initialized = false;
    bool ecall_worker_started = false;
    pthread_t ecall_worker;

    init_default_config(&cfg);
    if (!parse_args(argc, argv, &cfg))
    {
        print_usage(argv[0]);
        return EXIT_FAILURE;
    }

    g_pull_msd_response_enabled = cfg.disable_pull_msd_response ? 0 : 1;
    g_auto_update_msd_enabled = cfg.auto_update_msd ? 1 : 0;

    ret = open_log_file(cfg.log_file);
    if (ret != QL_ERR_OK)
    {
        return EXIT_FAILURE;
    }

    ret = install_signal_handlers();
    if (ret != QL_ERR_OK)
    {
        app_log("Cannot install SIGINT/SIGTERM handlers: %s", strerror(errno));
        close_log_file();
        return EXIT_FAILURE;
    }

    app_log("bosch_ecall_app starting: dial=%d emergency=%d use_gnss=%d require_ims=%d skip_sim_check=%d skip_network_check=%d skip_audio_init=%d lab_override=%d auto_update_msd=%d pull_response=%d",
            cfg.dial,
            cfg.emergency,
            cfg.use_gnss,
            cfg.require_ims,
            cfg.skip_sim_check,
            cfg.skip_network_check,
            cfg.skip_audio_init,
            cfg.lab_override,
            cfg.auto_update_msd,
            !cfg.disable_pull_msd_response);

    if (cfg.use_gnss)
    {
        /*
         * CN: GNSS 在构建 MSD 前采集；如果超时，collect_gnss_position() 会保留 CLI/unknown 位置。
         * EN: GNSS is collected before building the MSD. On timeout,
         *     collect_gnss_position() keeps CLI or unknown location.
         */
        ret = collect_gnss_position(&cfg);
        if (ret != QL_ERR_OK)
        {
            app_log("GNSS collection failed, ret=%d", ret);
            close_log_file();
            return EXIT_FAILURE;
        }
    }

    msd_ret = build_msd(&cfg, msd, &msd_len);
    if (msd_ret != QL_ERR_MSD_SUCCESS)
    {
        app_log("ql_msd_encode failed, ret=%d", msd_ret);
        close_log_file();
        return EXIT_FAILURE;
    }

    store_last_msd(msd, msd_len);
    app_log("MSD length=%u bytes", (unsigned int)msd_len);
    log_msd_hex(msd, msd_len);
    print_msd_hexstr(msd, msd_len);

    if (!cfg.dial)
    {
        /*
         * CN: dry run 到这里结束，不触碰 SIM/network/audio/voice/eCall 拨号路径。
         * EN: Dry run stops here and does not touch SIM/network/audio/voice/eCall
         *     dialing paths.
         */
        app_log("Dry run complete. Add --dial to start eCall dialing.");
        close_log_file();
        return EXIT_SUCCESS;
    }

    if (!cfg.skip_sim_check)
    {
        /*
         * CN: SIM 先于 network 检查，方便把“没 SIM/PIN 锁定”和“网络未注册”区分开。
         * EN: SIM is checked before network so missing/locked SIM is separated
         *     from network registration failure.
         */
        ret = wait_for_sim_ready(cfg.sim_timeout_sec);
        if (ret != QL_ERR_OK)
        {
            app_log("SIM readiness check failed, ret=%d", ret);
            close_log_file();
            return EXIT_FAILURE;
        }
    }

    if (!cfg.skip_network_check)
    {
        /*
         * CN: 网络检查会根据 CS eCall 或 NG-eCall/IMS 路径应用不同 readiness 条件。
         * EN: Network readiness applies different conditions for CS eCall and
         *     NG-eCall/IMS paths.
         */
        ret = wait_for_network_ready(&cfg);
        if (ret != QL_ERR_OK)
        {
            app_log("Network readiness check failed, ret=%d", ret);
            close_log_file();
            return EXIT_FAILURE;
        }
    }

    if (!cfg.skip_audio_init)
    {
        /*
         * CN: audio service 先初始化，降低拨号后才发现 codec/voice path 不可用的风险。
         * EN: Audio service is initialized first to reduce the risk of discovering
         *     codec/voice-path failure only after dialing.
         */
        ret = init_audio_service();
        if (ret != QL_ERR_OK)
        {
            app_log("Cannot init audio service, ret=%d", ret);
            close_log_file();
            return EXIT_FAILURE;
        }
        audio_initialized = true;
    }

    ret = init_voice_service();
    if (ret != QL_ERR_OK)
    {
        app_log("Cannot init voice service, ret=%d", ret);
        if (audio_initialized)
        {
            ql_audio_deinit();
        }
        close_log_file();
        return EXIT_FAILURE;
    }
    voice_initialized = true;

    ret = start_ecall_worker(&ecall_worker);
    if (ret != QL_ERR_OK)
    {
        app_log("Cannot start eCall worker, ret=%d", ret);
        if (voice_initialized)
        {
            ql_voice_deinit();
        }
        if (audio_initialized)
        {
            ql_audio_deinit();
        }
        close_log_file();
        return EXIT_FAILURE;
    }
    ecall_worker_started = true;

    /*
     * CN: worker 先启动，再注册 callback，确保 callback 一来就有地方入队。
     * EN: The worker starts before callbacks are registered, so incoming
     *     callbacks immediately have a queue consumer.
     */
    ret = register_voice_callbacks();
    if (ret != QL_ERR_OK)
    {
        app_log("Cannot register voice callbacks, ret=%d", ret);
        stop_ecall_worker(&ecall_worker, &ecall_worker_started);
        if (voice_initialized)
        {
            ql_voice_deinit();
        }
        if (audio_initialized)
        {
            ql_audio_deinit();
        }
        close_log_file();
        return EXIT_FAILURE;
    }

    ret = configure_ecall_runtime();
    if (ret != QL_ERR_OK)
    {
        app_log("Cannot configure eCall runtime, ret=%d", ret);
        stop_ecall_worker(&ecall_worker, &ecall_worker_started);
        if (voice_initialized)
        {
            ql_voice_deinit();
        }
        if (audio_initialized)
        {
            ql_audio_deinit();
        }
        close_log_file();
        return EXIT_FAILURE;
    }

    if (!g_running)
    {
        app_log("eCall cancelled before dialing");
        stop_ecall_worker(&ecall_worker, &ecall_worker_started);
        if (voice_initialized)
        {
            ql_voice_deinit();
        }
        if (audio_initialized)
        {
            ql_audio_deinit();
        }
        close_log_file();
        return EXIT_FAILURE;
    }

    ret = verify_modem_idle();
    if (ret == QL_ERR_OK)
    {
        g_core_active_call_id = 0U;
        g_core_voice_end_observed = false;
        g_core_callback_window = true;
        ret = dial_ecall(&cfg, msd, msd_len);
    }
    if (ret != QL_ERR_OK)
    {
        g_core_callback_window = false;
        stop_ecall_worker(&ecall_worker, &ecall_worker_started);
        if (voice_initialized)
        {
            ql_voice_deinit();
        }
        if (audio_initialized)
        {
            ql_audio_deinit();
        }
        close_log_file();
        return EXIT_FAILURE;
    }

    app_log("eCall started. Waiting for callbacks. Press Ctrl+C to exit.");
    while (g_running)
    {
        sleep(1);
    }

    if (cfg.hangup_on_exit)
    {
        ret = ql_voice_ecall_hangup();
        app_log("ql_voice_ecall_hangup ret=%d", ret);
    }

    g_core_callback_window = false;
    stop_ecall_worker(&ecall_worker, &ecall_worker_started);

    if (voice_initialized)
    {
        ql_voice_deinit();
    }
    if (audio_initialized)
    {
        ql_audio_deinit();
    }
    close_log_file();
    return EXIT_SUCCESS;
}
#endif
