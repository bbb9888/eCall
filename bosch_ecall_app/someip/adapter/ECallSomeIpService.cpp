#include "ECallSomeIpService.hpp"

#include <cstring>
#include <iostream>
#include <string>
#include <utility>

namespace bosch::nad::ecall {

namespace {

const char* resultMessage(ecall_core_result_t result) {
    switch (result) {
    case ECALL_CORE_RESULT_OK:
        return "ok";
    case ECALL_CORE_RESULT_ACCEPTED:
        return "accepted";
    case ECALL_CORE_RESULT_INVALID_ARGUMENT:
        return "invalid argument";
    case ECALL_CORE_RESULT_BUSY:
        return "eCall core is busy";
    case ECALL_CORE_RESULT_NOT_FOUND:
        return "operation not found";
    case ECALL_CORE_RESULT_NOT_ALLOWED:
        return "operation not allowed";
    case ECALL_CORE_RESULT_INTERNAL_ERROR:
        return "internal error";
    case ECALL_CORE_RESULT_TIMEOUT:
        return "operation timed out";
    default:
        return "internal error";
    }
}

} // namespace

ECallSomeIpService::ECallSomeIpService(
    bool allowEmergency,
    std::string approvedTestNumber,
    std::uint32_t testCallMaxDurationSeconds,
    std::uint32_t hangupConfirmationTimeoutSeconds)
    : ECallServiceStub("ECallServer"),
      allowEmergency_(allowEmergency),
      approvedTestNumber_(std::move(approvedTestNumber)),
      testCallMaxDurationSeconds_(testCallMaxDurationSeconds),
      hangupConfirmationTimeoutSeconds_(hangupConfirmationTimeoutSeconds) {}

ECallSomeIpService::~ECallSomeIpService() {
    shutdown();
}

bool ECallSomeIpService::initialiseCore() {
    if (approvedTestNumber_.empty() ||
        approvedTestNumber_.size() >= ECALL_CORE_PHONE_BUFFER_SIZE ||
        approvedTestNumber_.find('\0') != std::string::npos) {
        return false;
    }

    shuttingDown_.store(false);
    ecall_core_config_t config{};
    config.allow_emergency = allowEmergency_ ? 1U : 0U;
    std::memcpy(config.approved_test_number,
                approvedTestNumber_.data(),
                approvedTestNumber_.size());
    config.approved_test_number[approvedTestNumber_.size()] = '\0';
    config.msd_update_timeout_ms = 2500U;
    config.test_call_max_duration_seconds = testCallMaxDurationSeconds_;
    config.hangup_confirmation_timeout_seconds =
        hangupConfirmationTimeoutSeconds_;
    const auto result = ecall_core_init(&config, &ECallSomeIpService::coreEventCallback, this);
    if (result != ECALL_CORE_RESULT_OK) {
        return false;
    }
    coreInitialised_.store(true);
    publishEvents_.store(true);
    return true;
}

void ECallSomeIpService::shutdown() {
    shuttingDown_.store(true);
    publishEvents_.store(false);
    {
        /* Wait for a start/cancel/status handler that entered before shutdown. */
        std::lock_guard<std::mutex> lock(coreRequestMutex_);
    }
    joinRequestWorkers();
    if (coreInitialised_.exchange(false)) {
        ecall_core_shutdown();
    }
    ECallServiceStub::stop();
}

void ECallSomeIpService::onStartECallRequest(
    const StartECallRequest& request,
    vsomeip::client_t client,
    std::shared_ptr<CallbackHandler<StartECallResponse>> ctx) {
    ecall_core_start_request_t coreRequest{};
    std::uint64_t operationId = 0;
    ecall_core_result_t result;
    ecall_core_status_t status{};
    StartECallResponse response;

    std::int32_t platformCode = 0;
    {
        std::lock_guard<std::mutex> lock(coreRequestMutex_);
        if (shuttingDown_.load()) {
            result = ECALL_CORE_RESULT_NOT_ALLOWED;
        } else if (!toCoreStartRequest(client, request, &coreRequest)) {
            result = ECALL_CORE_RESULT_INVALID_ARGUMENT;
        } else {
            result = ecall_core_start(&coreRequest, &operationId);
        }

        if (operationId != 0 &&
            ecall_core_get_status(client, operationId, &status) ==
                ECALL_CORE_RESULT_OK) {
            platformCode = status.last_platform_code;
            response.set_state(toProtoState(status.state));
        } else {
            response.set_state(ECALL_STATE_IDLE);
        }
    }
    fillCommand(result, operationId, platformCode, response.mutable_command());
    ctx->reply(response);
}

void ECallSomeIpService::onCancelECallRequest(
    const CancelECallRequest& request,
    vsomeip::client_t client,
    std::shared_ptr<CallbackHandler<CommandResponse>> ctx) {
    CommandResponse response;
    ecall_core_result_t result;
    {
        std::lock_guard<std::mutex> lock(coreRequestMutex_);
        result = shuttingDown_.load()
                     ? ECALL_CORE_RESULT_NOT_ALLOWED
                     : ecall_core_cancel(client, request.operation_id());
    }
    fillCommand(result, request.operation_id(), 0, &response);
    ctx->reply(response);
}

void ECallSomeIpService::onGetECallStatusRequest(
    const GetECallStatusRequest& request,
    vsomeip::client_t client,
    std::shared_ptr<CallbackHandler<GetECallStatusResponse>> ctx) {
    ecall_core_status_t status{};
    GetECallStatusResponse response;
    ecall_core_result_t result;
    {
        std::lock_guard<std::mutex> lock(coreRequestMutex_);
        result = shuttingDown_.load()
                     ? ECALL_CORE_RESULT_NOT_ALLOWED
                     : ecall_core_get_status(client, request.operation_id(), &status);
    }
    const auto operationId = result == ECALL_CORE_RESULT_OK
                                 ? status.operation_id
                                 : request.operation_id();
    fillCommand(result,
                operationId,
                result == ECALL_CORE_RESULT_OK ? status.last_platform_code : 0,
                response.mutable_command());
    if (result == ECALL_CORE_RESULT_OK) {
        fillProtoStatus(status, response.mutable_status());
    }
    ctx->reply(response);
}

void ECallSomeIpService::onUpdateVehicleDataRequest(
    const UpdateVehicleDataRequest& request,
    vsomeip::client_t client,
    std::shared_ptr<CallbackHandler<CommandResponse>> ctx) {
    if (shuttingDown_.load()) {
        CommandResponse response;
        fillCommand(ECALL_CORE_RESULT_NOT_ALLOWED,
                    request.operation_id(), 0, &response);
        ctx->reply(response);
        return;
    }

    bool expected = false;
    if (!vehicleUpdateInProgress_.compare_exchange_strong(expected, true)) {
        CommandResponse response;
        fillCommand(ECALL_CORE_RESULT_BUSY,
                    request.operation_id(), 0, &response);
        ctx->reply(response);
        return;
    }

    /* A completed std::thread remains joinable. Reap it before replacing it. */
    std::thread completedWorker;
    {
        std::lock_guard<std::mutex> lock(requestWorkersMutex_);
        if (vehicleUpdateWorker_.joinable()) {
            completedWorker = std::move(vehicleUpdateWorker_);
        }
    }
    if (completedWorker.joinable()) {
        completedWorker.join();
    }

    bool workerStarted = false;
    {
        std::lock_guard<std::mutex> lock(requestWorkersMutex_);
        if (!shuttingDown_.load()) {
            try {
                vehicleUpdateWorker_ = std::thread(
                    [this, client, request, ctx]() mutable {
                    try {
                        ecall_core_vehicle_data_t vehicle{};
                        CommandResponse response;
                        ecall_core_result_t result;
                        std::int32_t platformCode = 0;

                        if (!toCoreVehicle(request.vehicle_data(), &vehicle)) {
                            result = ECALL_CORE_RESULT_INVALID_ARGUMENT;
                        } else {
                            result = ecall_core_update_vehicle_data(client,
                                                                    request.operation_id(),
                                                                    &vehicle,
                                                                    &platformCode);
                        }
                        fillCommand(result, request.operation_id(), platformCode, &response);
                        ctx->reply(response);
                    } catch (...) {
                        /* An exception must not silently consume a request. */
                        try {
                            CommandResponse response;
                            fillCommand(ECALL_CORE_RESULT_INTERNAL_ERROR,
                                        request.operation_id(), 0, &response);
                            ctx->reply(response);
                        } catch (...) {
                            std::cerr << "Failed to reply to vehicle-data update" << std::endl;
                        }
                    }
                    vehicleUpdateInProgress_.store(false);
                });
                workerStarted = true;
            } catch (...) {
                // Fall through and return a deterministic transport response.
            }
        }
    }
    if (workerStarted) {
        return;
    }

    vehicleUpdateInProgress_.store(false);
    CommandResponse response;
    fillCommand(shuttingDown_.load() ? ECALL_CORE_RESULT_NOT_ALLOWED
                                     : ECALL_CORE_RESULT_INTERNAL_ERROR,
                request.operation_id(), 0, &response);
    ctx->reply(response);
}

void ECallSomeIpService::joinRequestWorkers() {
    std::thread worker;
    {
        std::lock_guard<std::mutex> lock(requestWorkersMutex_);
        if (vehicleUpdateWorker_.joinable()) {
            worker = std::move(vehicleUpdateWorker_);
        }
    }
    if (worker.joinable()) {
        worker.join();
    }
    vehicleUpdateInProgress_.store(false);
}

void ECallSomeIpService::coreEventCallback(const ecall_core_event_t* event,
                                           void* userData) {
    if (event == nullptr || userData == nullptr) {
        return;
    }
    static_cast<ECallSomeIpService*>(userData)->publishCoreEvent(*event);
}

void ECallSomeIpService::publishCoreEvent(const ecall_core_event_t& event) {
    if (!publishEvents_.load()) {
        return;
    }

    switch (event.type) {
    case ECALL_CORE_EVENT_STATE_CHANGED: {
        ECallStateChangedEvent payload;
        fillProtoStatus(event.status, payload.mutable_status());
        (void)eCallStateChanged(payload);
        break;
    }
    case ECALL_CORE_EVENT_MSD_TRANSFER: {
        MsdTransferStatusEvent payload;
        payload.set_operation_id(event.status.operation_id);
        payload.set_call_id(event.call_id);
        payload.set_state(toProtoMsdState(event.status.msd_state));
        payload.set_platform_status(event.platform_status);
        (void)msdTransferStatus(payload);
        break;
    }
    case ECALL_CORE_EVENT_VOICE_CALL: {
        VoiceCallChangedEvent payload;
        payload.set_operation_id(event.status.operation_id);
        payload.set_call_id(event.status.call_id);
        payload.set_state(toProtoVoiceState(event.status.voice_state));
        payload.set_end_reason(event.end_reason);
        payload.set_sip_code(event.sip_code);
        (void)voiceCallChanged(payload);
        break;
    }
    case ECALL_CORE_EVENT_FAULT: {
        FaultOccurredEvent payload;
        payload.set_operation_id(event.status.operation_id);
        payload.set_platform_code(event.platform_status);
        payload.set_source(event.source);
        payload.set_message(event.message);
        payload.set_fatal(event.fatal != 0);
        (void)faultOccurred(payload);
        break;
    }
    default:
        break;
    }
}

bool ECallSomeIpService::toCoreVehicle(const VehicleData& source,
                                       ecall_core_vehicle_data_t* target) {
    if (target == nullptr || source.vin().size() != ECALL_CORE_VIN_LENGTH) {
        return false;
    }

    std::memset(target, 0, sizeof(*target));
    std::memcpy(target->vin, source.vin().data(), ECALL_CORE_VIN_LENGTH);
    target->vin[ECALL_CORE_VIN_LENGTH] = '\0';

    switch (source.propulsion()) {
    case ECALL_PROPULSION_TYPE_GASOLINE:
        target->propulsion = ECALL_CORE_PROPULSION_GASOLINE;
        break;
    case ECALL_PROPULSION_TYPE_DIESEL:
        target->propulsion = ECALL_CORE_PROPULSION_DIESEL;
        break;
    case ECALL_PROPULSION_TYPE_NATURAL_GAS:
        target->propulsion = ECALL_CORE_PROPULSION_NATURAL_GAS;
        break;
    case ECALL_PROPULSION_TYPE_PROPANE:
        target->propulsion = ECALL_CORE_PROPULSION_PROPANE;
        break;
    case ECALL_PROPULSION_TYPE_ELECTRIC:
        target->propulsion = ECALL_CORE_PROPULSION_ELECTRIC;
        break;
    case ECALL_PROPULSION_TYPE_HYDROGEN:
        target->propulsion = ECALL_CORE_PROPULSION_HYDROGEN;
        break;
    case ECALL_PROPULSION_TYPE_OTHER:
        target->propulsion = ECALL_CORE_PROPULSION_OTHER;
        break;
    case ECALL_PROPULSION_TYPE_HYBRID:
        target->propulsion = ECALL_CORE_PROPULSION_HYBRID;
        break;
    default:
        return false;
    }

    target->position_valid = source.position_valid() ? 1U : 0U;
    if (source.position_valid()) {
        if (!source.has_position()) {
            return false;
        }
        target->latitude_milliarcseconds = source.position().latitude_milliarcseconds();
        target->longitude_milliarcseconds = source.position().longitude_milliarcseconds();
        target->position_trusted = source.position().trusted() ? 1U : 0U;
        target->direction_valid = source.position().direction_valid() ? 1U : 0U;
        if (source.position().direction_valid() && source.position().direction_2deg() > 179U) {
            return false;
        }
        target->direction_2deg = source.position().direction_valid()
            ? static_cast<std::uint8_t>(source.position().direction_2deg()) : 0U;
    }

    target->passenger_count_valid = source.passenger_count_valid() ? 1U : 0U;
    if (source.passenger_count_valid()) {
        if (source.passenger_count() > 255U) {
            return false;
        }
        target->passenger_count = static_cast<std::uint8_t>(source.passenger_count());
    }
    return true;
}

bool ECallSomeIpService::toCoreStartRequest(vsomeip::client_t client,
                                            const StartECallRequest& source,
                                            ecall_core_start_request_t* target) {
    if (target == nullptr || client == 0U || source.client_request_id() == 0 ||
        !source.has_vehicle_data()) {
        return false;
    }

    std::memset(target, 0, sizeof(*target));
    target->client_id = client;
    target->client_request_id = source.client_request_id();
    switch (source.call_type()) {
    case ECALL_CALL_TYPE_TEST:
        target->emergency = 0;
        if (source.test_number().size() >= ECALL_CORE_PHONE_BUFFER_SIZE ||
            source.test_number().find('\0') != std::string::npos) {
            return false;
        }
        std::memcpy(target->test_number,
                    source.test_number().data(),
                    source.test_number().size());
        target->test_number[source.test_number().size()] = '\0';
        break;
    case ECALL_CALL_TYPE_EMERGENCY:
        target->emergency = 1;
        break;
    default:
        return false;
    }
    switch (source.activation_type()) {
    case ECALL_ACTIVATION_TYPE_MANUAL:
        target->automatic_activation = 0;
        break;
    case ECALL_ACTIVATION_TYPE_AUTOMATIC:
        target->automatic_activation = 1;
        break;
    default:
        return false;
    }

    target->acquire_gnss = source.acquire_gnss() ? 1U : 0U;
    target->require_ims = source.require_ims() ? 1U : 0U;
    return toCoreVehicle(source.vehicle_data(), &target->vehicle);
}

ECallCommandResultCode ECallSomeIpService::toProtoResult(ecall_core_result_t result) {
    switch (result) {
    case ECALL_CORE_RESULT_OK:
        return ECALL_COMMAND_RESULT_CODE_OK;
    case ECALL_CORE_RESULT_ACCEPTED:
        return ECALL_COMMAND_RESULT_CODE_ACCEPTED;
    case ECALL_CORE_RESULT_INVALID_ARGUMENT:
        return ECALL_COMMAND_RESULT_CODE_INVALID_ARGUMENT;
    case ECALL_CORE_RESULT_BUSY:
        return ECALL_COMMAND_RESULT_CODE_BUSY;
    case ECALL_CORE_RESULT_NOT_FOUND:
        return ECALL_COMMAND_RESULT_CODE_NOT_FOUND;
    case ECALL_CORE_RESULT_NOT_ALLOWED:
        return ECALL_COMMAND_RESULT_CODE_NOT_ALLOWED;
    case ECALL_CORE_RESULT_INTERNAL_ERROR:
        return ECALL_COMMAND_RESULT_CODE_INTERNAL_ERROR;
    case ECALL_CORE_RESULT_TIMEOUT:
        return ECALL_COMMAND_RESULT_CODE_TIMEOUT;
    default:
        return ECALL_COMMAND_RESULT_CODE_INTERNAL_ERROR;
    }
}

ECallState ECallSomeIpService::toProtoState(ecall_core_state_t state) {
    switch (state) {
    case ECALL_CORE_STATE_IDLE: return ECALL_STATE_IDLE;
    case ECALL_CORE_STATE_PREPARING: return ECALL_STATE_PREPARING;
    case ECALL_CORE_STATE_DIALING: return ECALL_STATE_DIALING;
    case ECALL_CORE_STATE_ACTIVE: return ECALL_STATE_ACTIVE;
    case ECALL_CORE_STATE_TERMINATING: return ECALL_STATE_TERMINATING;
    case ECALL_CORE_STATE_COMPLETED: return ECALL_STATE_COMPLETED;
    case ECALL_CORE_STATE_FAILED: return ECALL_STATE_FAILED;
    case ECALL_CORE_STATE_CANCELLED: return ECALL_STATE_CANCELLED;
    case ECALL_CORE_STATE_UNSPECIFIED:
    default: return ECALL_STATE_UNSPECIFIED;
    }
}

ECallMsdTransferState ECallSomeIpService::toProtoMsdState(ecall_core_msd_state_t state) {
    switch (state) {
    case ECALL_CORE_MSD_PENDING: return ECALL_MSD_TRANSFER_STATE_PENDING;
    case ECALL_CORE_MSD_IN_PROGRESS: return ECALL_MSD_TRANSFER_STATE_IN_PROGRESS;
    case ECALL_CORE_MSD_SUCCEEDED: return ECALL_MSD_TRANSFER_STATE_SUCCEEDED;
    case ECALL_CORE_MSD_FAILED: return ECALL_MSD_TRANSFER_STATE_FAILED;
    case ECALL_CORE_MSD_UNSPECIFIED:
    default: return ECALL_MSD_TRANSFER_STATE_UNSPECIFIED;
    }
}

ECallVoiceCallState ECallSomeIpService::toProtoVoiceState(ecall_core_voice_state_t state) {
    switch (state) {
    case ECALL_CORE_VOICE_DIALING: return ECALL_VOICE_CALL_STATE_DIALING;
    case ECALL_CORE_VOICE_RINGING: return ECALL_VOICE_CALL_STATE_RINGING;
    case ECALL_CORE_VOICE_ACTIVE: return ECALL_VOICE_CALL_STATE_ACTIVE;
    case ECALL_CORE_VOICE_ENDED: return ECALL_VOICE_CALL_STATE_ENDED;
    case ECALL_CORE_VOICE_UNSPECIFIED:
    default: return ECALL_VOICE_CALL_STATE_UNSPECIFIED;
    }
}

void ECallSomeIpService::fillProtoStatus(const ecall_core_status_t& source,
                                         ECallStatus* target) {
    target->set_operation_id(source.operation_id);
    target->set_state(toProtoState(source.state));
    target->set_call_id(source.call_id);
    target->set_msd_state(toProtoMsdState(source.msd_state));
    target->set_voice_state(toProtoVoiceState(source.voice_state));
    target->set_last_platform_code(source.last_platform_code);
    target->set_detail(source.detail);
    target->set_client_request_id(source.client_request_id);
    target->set_call_type(source.emergency != 0U
                              ? ECALL_CALL_TYPE_EMERGENCY
                              : ECALL_CALL_TYPE_TEST);
}

void ECallSomeIpService::fillCommand(ecall_core_result_t result,
                                     std::uint64_t operationId,
                                     std::int32_t platformCode,
                                     CommandResponse* response) {
    response->set_result(toProtoResult(result));
    response->set_operation_id(operationId);
    response->set_platform_code(platformCode);
    response->set_message(resultMessage(result));
}

} // namespace bosch::nad::ecall
