/* Execute the real core with a deterministic fake modem. No target library is linked. */
#define ECALL_CORE_LIBRARY_ONLY 1
#include "windows_monotonic_cond.h"
#include "../src/main.c"
#include <assert.h>

static _Atomic unsigned dial_count;
static _Atomic unsigned pull_count;
static _Atomic unsigned update_count;
static _Atomic unsigned event_count[5];
static _Atomic bool modem_live;
static _Atomic bool confirm_hangup = true;
static _Atomic int update_result;
static _Atomic int records_result;
static _Atomic unsigned update_delay_ms;
static ql_voice_call_cb_f mock_voice_cb;
static ql_voice_ecall_ims_send_msd_cb_f mock_pull_cb;
static ql_voice_ecall_status_cb_f mock_status_cb;
static uint8_t pulled_msd[QL_VOICE_MAX_ECALL_MSD];
static uint32_t pulled_len;

static void pause_ms(unsigned ms)
{
    struct timespec delay = {(time_t)(ms / 1000U), (long)(ms % 1000U) * 1000000L};
    nanosleep(&delay, NULL);
}

static void emit_voice(QL_VOICE_STATE_E state)
{
    ql_voice_record_array_t records = {0};
    records.len = 1;
    records.records[0].id = 42;
    records.records[0].call_type = QL_VOICE_CALL_TYPE_ECALL;
    records.records[0].state = state;
    assert(mock_voice_cb != NULL);
    mock_voice_cb(&records);
}

int ql_sim_init(void) { return QL_ERR_OK; }
int ql_sim_deinit(void) { return QL_ERR_OK; }
int ql_sim_get_card_info(QL_SIM_SLOT_E slot, ql_sim_card_info_t *info)
{
    (void)slot;
    memset(info, 0, sizeof(*info));
    info->state = QL_SIM_CARD_STATE_PRESENT;
    info->app_3gpp.app_state = QL_SIM_APP_STATE_READY;
    info->app_3gpp.pin1_state = QL_SIM_PIN_STATE_DISABLED;
    return QL_ERR_OK;
}
int ql_nw_init(void) { return QL_ERR_OK; }
int ql_nw_deinit(void) { return QL_ERR_OK; }
int ql_nw_get_voice_reg_status(ql_nw_reg_status_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->reg_state = QL_NW_SERVICE_FULL;
    info->radio_tech = QL_NW_RADIO_TECH_GSM;
    return QL_ERR_OK;
}
int ql_nw_get_data_reg_status(ql_nw_reg_status_info_t *info)
{ return ql_nw_get_voice_reg_status(info); }
int ql_nw_get_ims_reg_status(uint8_t *status) { *status = 1; return QL_ERR_OK; }
int ql_audio_init(void) { return QL_ERR_OK; }
int ql_audio_deinit(void) { return QL_ERR_OK; }
int ql_voice_init(void) { return QL_ERR_OK; }
int ql_voice_deinit(void) { return QL_ERR_OK; }
int ql_voice_get_records(ql_voice_record_array_t *records)
{
    memset(records, 0, sizeof(*records));
    if (modem_live) {
        records->len = 1;
        records->records[0].id = 42;
        records->records[0].call_type = QL_VOICE_CALL_TYPE_ECALL;
        records->records[0].state = QL_VOICE_STATE_ACTIVE;
    }
    return records_result;
}
int ql_voice_set_call_cb(ql_voice_call_cb_f cb) { mock_voice_cb = cb; return QL_ERR_OK; }
int ql_voice_ecall_set_event_cb(ql_voice_ecall_event_cb_f cb) { (void)cb; return QL_ERR_OK; }
int ql_voice_ecall_set_status_cb(ql_voice_ecall_status_cb_f cb) { mock_status_cb = cb; return QL_ERR_OK; }
int ql_voice_ecall_set_ims_send_msd_cb(ql_voice_ecall_ims_send_msd_cb_f cb)
{ mock_pull_cb = cb; return QL_ERR_OK; }
int ql_voice_set_service_error_cb(ql_voice_service_error_cb_f cb) { (void)cb; return QL_ERR_OK; }
int ql_voice_ecall_set_config(int item, ql_voice_ecall_config_t *config)
{ (void)item; (void)config; return QL_ERR_OK; }
int ql_voice_ecall_dial(ql_voice_ecall_info_t *info)
{
    assert(info->type == QL_VOICE_ECALL_TYPE_TEST);
    assert(!modem_live);
    modem_live = true;
    ++dial_count;
    emit_voice(QL_VOICE_STATE_DIALING);
    emit_voice(QL_VOICE_STATE_ACTIVE);
    mock_status_cb(42, QL_VOICE_ECALL_MSD_TRANSMISSION_STATUS_SUCCESS);
    return QL_ERR_OK;
}
int ql_voice_ecall_hangup(void)
{
    if (confirm_hangup) {
        modem_live = false;
        emit_voice(QL_VOICE_STATE_END);
    }
    return QL_ERR_OK;
}
int ql_voice_ecall_update_msd(const uint8_t *msd, uint32_t len)
{
    assert(msd != NULL && len > 0 && len <= QL_VOICE_MAX_ECALL_MSD);
    pause_ms(update_delay_ms);
    ++update_count;
    return update_result;
}
int ql_voice_ecall_ims_send_msd(uint32_t id, const uint8_t *msd, uint32_t len)
{
    assert(id == 77);
    memcpy(pulled_msd, msd, len);
    pulled_len = len;
    ++pull_count; /* publishes the buffer to the test thread */
    return QL_ERR_OK;
}
ql_err_t ql_gnss_init(void) { return QL_ERR_FAILED; }
ql_err_t ql_gnss_deinit(void) { return QL_ERR_OK; }
ql_err_t ql_gnss_reg_cb(ql_gnss_report_callback_t cb) { (void)cb; return QL_ERR_OK; }
ql_err_t ql_loc_set_start_mode(QL_GNSS_START_MODE_E mode) { (void)mode; return QL_ERR_OK; }
ql_err_t ql_gnss_start(int interval, QL_GNSS_FIX_MODE_E mode)
{ (void)interval; (void)mode; return QL_ERR_FAILED; }
void ql_gnss_stop(void) {}

static void record_event(const ecall_core_event_t *event, void *user)
{ (void)user; ++event_count[event->type]; }

static ecall_core_status_t wait_state(ecall_core_state_t wanted, bool finished)
{
    ecall_core_status_t status = {0};
    for (unsigned i = 0; i < 500; ++i) {
        bool running;
        assert(ecall_core_get_status(1, 0, &status) == ECALL_CORE_RESULT_OK);
        pthread_mutex_lock(&g_core_lock);
        running = g_core_thread_running;
        pthread_mutex_unlock(&g_core_lock);
        if (status.state == wanted && (!finished || !running)) return status;
        pause_ms(10);
    }
    fprintf(stderr, "wanted state %d; got %d: %s\n", wanted, status.state, status.detail);
    abort();
}

static ecall_core_start_request_t request_for(uint64_t id)
{
    ecall_core_start_request_t request = {0};
    request.client_id = 1;
    request.client_request_id = id;
    strcpy(request.test_number, "5550100");
    strcpy(request.vehicle.vin, "BSCHECALLTEST0001");
    request.vehicle.propulsion = ECALL_CORE_PROPULSION_GASOLINE;
    request.vehicle.position_valid = 1;
    return request;
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    ecall_core_config_t config = {0};
    ecall_core_start_request_t request = request_for(1);
    ecall_core_vehicle_data_t vehicle = request.vehicle;
    ecall_core_status_t status;
    uint64_t operation, retry;
    int32_t code;
    uint8_t before[QL_VOICE_MAX_ECALL_MSD], after[QL_VOICE_MAX_ECALL_MSD];
    uint32_t before_len, after_len;
    strcpy(config.approved_test_number, "5550100");
    config.hangup_confirmation_timeout_seconds = 1;
    config.msd_update_timeout_ms = 500;
    assert(ecall_core_init(&config, record_event, NULL) == ECALL_CORE_RESULT_OK);

    assert(ecall_core_start(&request, &operation) == ECALL_CORE_RESULT_ACCEPTED);
    wait_state(ECALL_CORE_STATE_ACTIVE, false);
    assert(dial_count == 1);
    /* Vendor's misleadingly named RESET_TIMEOUT means successful IVS reset. */
    ql_voice_ecall_event_t reset_event = {0};
    reset_event.fail = QL_VOICE_ECALL_EVENT_FAIL_IVS_RESET_TIMEOUT;
    ecall_event_cb(&reset_event);
    assert(!g_core_async_fault_pending && g_running);
    assert(ecall_core_get_status(1, operation, &status) == ECALL_CORE_RESULT_OK);
    assert(status.state == ECALL_CORE_STATE_ACTIVE);
    /* Quectel forbids blocking work in callbacks: a busy queue lock must fail fast. */
    assert(pthread_mutex_lock(&g_work_lock) == 0);
    assert(!enqueue_voice_state(42, QL_VOICE_STATE_ACTIVE, 0, 0));
    assert(pthread_mutex_unlock(&g_work_lock) == 0);
    assert(ecall_core_cancel(2, operation) == ECALL_CORE_RESULT_NOT_FOUND);
    assert(ecall_core_get_status(2, operation, &status) == ECALL_CORE_RESULT_NOT_FOUND);
    assert(copy_last_msd(before, &before_len));
    vehicle.latitude_milliarcseconds = 3600000;
    ecall_core_result_t first_update = ecall_core_update_vehicle_data(1, operation, &vehicle, &code);
    assert(first_update == ECALL_CORE_RESULT_OK);
    assert(copy_last_msd(after, &after_len));
    assert(before_len == after_len && memcmp(before, after, after_len) != 0);
    assert(ecall_core_start(&request, &retry) == ECALL_CORE_RESULT_ACCEPTED);
    assert(retry == operation && dial_count == 1);
    mock_pull_cb(77);
    for (unsigned i = 0; i < 100 && pull_count == 0; ++i) pause_ms(5);
    assert(pull_count == 1 && pulled_len == after_len);
    assert(memcmp(pulled_msd, after, after_len) == 0);

    update_result = -123;
    vehicle.latitude_milliarcseconds *= 2;
    assert(ecall_core_update_vehicle_data(1, operation, &vehicle, &code) == ECALL_CORE_RESULT_INTERNAL_ERROR);
    assert(code == -123);
    assert(copy_last_msd(before, &before_len));
    assert(before_len == after_len && memcmp(before, after, after_len) == 0);
    update_result = 0;
    g_core_msd_update_timeout_ms = 30;
    update_delay_ms = 100;
    assert(ecall_core_update_vehicle_data(1, operation, &vehicle, &code) == ECALL_CORE_RESULT_TIMEOUT);
    pause_ms(150);
    assert(copy_last_msd(before, &before_len));
    assert(memcmp(before, after, after_len) != 0); /* late commit remains available to PULL */
    update_delay_ms = 0;
    assert(ecall_core_start(&request, &retry) == ECALL_CORE_RESULT_ACCEPTED);
    assert(retry == operation && dial_count == 1);
    request.vehicle.latitude_milliarcseconds = 42;
    assert(ecall_core_start(&request, &retry) == ECALL_CORE_RESULT_INVALID_ARGUMENT);
    assert(ecall_core_cancel(1, operation) == ECALL_CORE_RESULT_ACCEPTED);
    wait_state(ECALL_CORE_STATE_CANCELLED, true);

    /* An unconfirmed hangup must never lead to another modem dial. */
    confirm_hangup = false;
    request = request_for(2);
    assert(ecall_core_start(&request, &operation) == ECALL_CORE_RESULT_ACCEPTED);
    wait_state(ECALL_CORE_STATE_ACTIVE, false);
    assert(ecall_core_cancel(1, operation) == ECALL_CORE_RESULT_ACCEPTED);
    status = wait_state(ECALL_CORE_STATE_FAILED, true);
    assert(strstr(status.detail, "unconfirmed") != NULL && modem_live);
    request = request_for(3);
    assert(ecall_core_start(&request, &operation) == ECALL_CORE_RESULT_ACCEPTED);
    status = wait_state(ECALL_CORE_STATE_FAILED, true);
    assert(status.last_platform_code == -EBUSY && dial_count == 2);

    /* A query failure also prevents dialing; recovery requires a verified idle modem. */
    modem_live = false;
    records_result = -99;
    request = request_for(4);
    assert(ecall_core_start(&request, &operation) == ECALL_CORE_RESULT_ACCEPTED);
    status = wait_state(ECALL_CORE_STATE_FAILED, true);
    assert(status.last_platform_code == -99 && dial_count == 2);
    records_result = 0;
    confirm_hangup = true;
    request = request_for(5);
    assert(ecall_core_start(&request, &operation) == ECALL_CORE_RESULT_ACCEPTED);
    wait_state(ECALL_CORE_STATE_ACTIVE, false);
    modem_live = false;
    emit_voice(QL_VOICE_STATE_END);
    wait_state(ECALL_CORE_STATE_COMPLETED, true);
    assert(dial_count == 3);
    assert(event_count[ECALL_CORE_EVENT_STATE_CHANGED] > 0);
    assert(event_count[ECALL_CORE_EVENT_VOICE_CALL] > 0);
    assert(event_count[ECALL_CORE_EVENT_MSD_TRANSFER] > 0);
    ecall_core_shutdown();
    puts("PASS: lifecycle, ownership, MSD/PULL, retry, timeout, cancellation and modem recovery");
    return 0;
}
