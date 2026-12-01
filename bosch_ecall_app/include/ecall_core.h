#ifndef BOSCH_ECALL_CORE_H
#define BOSCH_ECALL_CORE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ECALL_CORE_VIN_LENGTH 17
#define ECALL_CORE_VIN_BUFFER_SIZE 18
#define ECALL_CORE_PHONE_BUFFER_SIZE 64
#define ECALL_CORE_DETAIL_BUFFER_SIZE 192
#define ECALL_CORE_SOURCE_BUFFER_SIZE 32

typedef enum {
    ECALL_CORE_RESULT_OK = 0,
    ECALL_CORE_RESULT_ACCEPTED = 1,
    ECALL_CORE_RESULT_INVALID_ARGUMENT = 2,
    ECALL_CORE_RESULT_BUSY = 3,
    ECALL_CORE_RESULT_NOT_FOUND = 4,
    ECALL_CORE_RESULT_NOT_ALLOWED = 5,
    ECALL_CORE_RESULT_INTERNAL_ERROR = 6,
    ECALL_CORE_RESULT_TIMEOUT = 7
} ecall_core_result_t;

typedef enum {
    ECALL_CORE_PROPULSION_UNSPECIFIED = 0,
    ECALL_CORE_PROPULSION_GASOLINE = 1,
    ECALL_CORE_PROPULSION_DIESEL = 2,
    ECALL_CORE_PROPULSION_NATURAL_GAS = 3,
    ECALL_CORE_PROPULSION_PROPANE = 4,
    ECALL_CORE_PROPULSION_ELECTRIC = 5,
    ECALL_CORE_PROPULSION_HYDROGEN = 6,
    ECALL_CORE_PROPULSION_OTHER = 7,
    ECALL_CORE_PROPULSION_HYBRID = 8
} ecall_core_propulsion_t;

typedef enum {
    ECALL_CORE_STATE_UNSPECIFIED = 0,
    ECALL_CORE_STATE_IDLE = 1,
    ECALL_CORE_STATE_PREPARING = 2,
    ECALL_CORE_STATE_DIALING = 3,
    ECALL_CORE_STATE_ACTIVE = 4,
    ECALL_CORE_STATE_TERMINATING = 5,
    ECALL_CORE_STATE_COMPLETED = 6,
    ECALL_CORE_STATE_FAILED = 7,
    ECALL_CORE_STATE_CANCELLED = 8
} ecall_core_state_t;

typedef enum {
    ECALL_CORE_MSD_UNSPECIFIED = 0,
    ECALL_CORE_MSD_PENDING = 1,
    ECALL_CORE_MSD_IN_PROGRESS = 2,
    ECALL_CORE_MSD_SUCCEEDED = 3,
    ECALL_CORE_MSD_FAILED = 4
} ecall_core_msd_state_t;

typedef enum {
    ECALL_CORE_VOICE_UNSPECIFIED = 0,
    ECALL_CORE_VOICE_DIALING = 1,
    ECALL_CORE_VOICE_RINGING = 2,
    ECALL_CORE_VOICE_ACTIVE = 3,
    ECALL_CORE_VOICE_ENDED = 4
} ecall_core_voice_state_t;

typedef struct {
    char vin[ECALL_CORE_VIN_BUFFER_SIZE];
    ecall_core_propulsion_t propulsion;
    uint8_t position_valid;
    int32_t latitude_milliarcseconds;
    int32_t longitude_milliarcseconds;
    uint8_t position_trusted;
    uint8_t direction_valid;
    uint8_t direction_2deg;
    uint8_t passenger_count_valid;
    uint8_t passenger_count;
} ecall_core_vehicle_data_t;

typedef struct {
    /* Transport/application identity. Zero is reserved for internal core use. */
    uint32_t client_id;
    uint64_t client_request_id;
    uint8_t emergency;
    uint8_t automatic_activation;
    uint8_t acquire_gnss;
    uint8_t require_ims;
    char test_number[ECALL_CORE_PHONE_BUFFER_SIZE];
    ecall_core_vehicle_data_t vehicle;
} ecall_core_start_request_t;

typedef struct {
    uint64_t operation_id;
    uint32_t client_id;
    uint64_t client_request_id;
    uint8_t emergency;
    ecall_core_state_t state;
    uint32_t call_id;
    ecall_core_msd_state_t msd_state;
    ecall_core_voice_state_t voice_state;
    int32_t last_platform_code;
    char detail[ECALL_CORE_DETAIL_BUFFER_SIZE];
} ecall_core_status_t;

typedef enum {
    ECALL_CORE_EVENT_STATE_CHANGED = 1,
    ECALL_CORE_EVENT_MSD_TRANSFER = 2,
    ECALL_CORE_EVENT_VOICE_CALL = 3,
    ECALL_CORE_EVENT_FAULT = 4
} ecall_core_event_type_t;

typedef struct {
    ecall_core_event_type_t type;
    ecall_core_status_t status;
    uint32_t call_id;
    int32_t platform_status;
    int32_t end_reason;
    int32_t sip_code;
    uint8_t fatal;
    char source[ECALL_CORE_SOURCE_BUFFER_SIZE];
    char message[ECALL_CORE_DETAIL_BUFFER_SIZE];
} ecall_core_event_t;

typedef void (*ecall_core_event_cb_t)(const ecall_core_event_t *event,
                                      void *user_data);

typedef struct {
    /* Emergency dialing is disabled unless the trusted process owner enables it. */
    uint8_t allow_emergency;
    /* TEST calls are rejected unless this exact, non-emergency number is configured. */
    char approved_test_number[ECALL_CORE_PHONE_BUFFER_SIZE];
    /* Zero selects the core default. */
    uint32_t msd_update_timeout_ms;
    /* Server-side TEST call watchdog. Zero selects the core default. */
    uint32_t test_call_max_duration_seconds;
    /* Maximum wait for QL_VOICE_STATE_END after hangup. Zero selects the default. */
    uint32_t hangup_confirmation_timeout_seconds;
} ecall_core_config_t;

ecall_core_result_t ecall_core_init(const ecall_core_config_t *config,
                                    ecall_core_event_cb_t callback,
                                    void *user_data);

ecall_core_result_t ecall_core_start(
    const ecall_core_start_request_t *request,
    uint64_t *operation_id);

ecall_core_result_t ecall_core_cancel(uint32_t client_id,
                                      uint64_t operation_id);

ecall_core_result_t ecall_core_get_status(uint32_t client_id,
                                          uint64_t operation_id,
                                          ecall_core_status_t *status);

ecall_core_result_t ecall_core_update_vehicle_data(
    uint32_t client_id,
    uint64_t operation_id,
    const ecall_core_vehicle_data_t *vehicle_data,
    int32_t *platform_code);

void ecall_core_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
