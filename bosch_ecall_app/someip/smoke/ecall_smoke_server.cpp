#include "stub/ECallServiceStub.hpp"

#include <chrono>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace api = bosch::nad::ecall;

namespace {

volatile std::sig_atomic_t g_running = 1;

void handleSignal(int) {
    g_running = 0;
}

void setCommand(api::CommandResponse* response,
                api::ECallCommandResultCode result,
                std::uint64_t operationId,
                const std::string& message) {
    response->set_result(result);
    response->set_operation_id(operationId);
    response->set_platform_code(0);
    response->set_message(message);
}

class SmokeServer final : public api::ECallServiceStub {
public:
    SmokeServer() : api::ECallServiceStub("ECallServer") {}

    void onStartECallRequest(
        const api::StartECallRequest& request,
        vsomeip::client_t client,
        std::shared_ptr<api::CallbackHandler<api::StartECallResponse>> ctx) override {
        api::StartECallResponse response;

        if (client == 0U || request.client_request_id() == 0) {
            setCommand(response.mutable_command(),
                       api::ECALL_COMMAND_RESULT_CODE_INVALID_ARGUMENT,
                       0,
                       "client_request_id must be non-zero");
            response.set_state(api::ECALL_STATE_IDLE);
            ctx->reply(response);
            return;
        }

        std::uint64_t operationId = 0;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            const std::string requestBytes = request.SerializeAsString();
            if (operationId_ != 0 && client == ownerClient_ &&
                request.client_request_id() == clientRequestId_) {
                if (requestBytes != startRequestBytes_) {
                    setCommand(response.mutable_command(),
                               api::ECALL_COMMAND_RESULT_CODE_INVALID_ARGUMENT,
                               operationId_,
                               "client_request_id was reused with different data");
                } else {
                    setCommand(response.mutable_command(),
                               active_ ? api::ECALL_COMMAND_RESULT_CODE_ACCEPTED
                                       : api::ECALL_COMMAND_RESULT_CODE_OK,
                               operationId_,
                               "idempotent retry; no additional operation was started");
                }
                response.set_state(state_);
                ctx->reply(response);
                return;
            }
            if (active_) {
                setCommand(response.mutable_command(),
                           api::ECALL_COMMAND_RESULT_CODE_BUSY,
                           operationId_,
                           "an eCall operation is already active");
                response.set_state(state_);
                ctx->reply(response);
                return;
            }

            active_ = true;
            operationId_ = nextOperationId_++;
            ownerClient_ = client;
            clientRequestId_ = request.client_request_id();
            callType_ = request.call_type();
            startRequestBytes_ = requestBytes;
            operationId = operationId_;
            state_ = api::ECALL_STATE_ACTIVE;
        }

        setCommand(response.mutable_command(),
                   api::ECALL_COMMAND_RESULT_CODE_ACCEPTED,
                   operationId,
                   "smoke request accepted; no modem call was made");
        response.set_state(api::ECALL_STATE_ACTIVE);
        ctx->reply(response);

        api::ECallStateChangedEvent event;
        fillStatus(event.mutable_status());
        (void)eCallStateChanged(event);
        api::VoiceCallChangedEvent voice;
        voice.set_operation_id(operationId);
        voice.set_call_id(42);
        voice.set_state(api::ECALL_VOICE_CALL_STATE_ACTIVE);
        (void)voiceCallChanged(voice);
    }

    void onCancelECallRequest(
        const api::CancelECallRequest& request,
        vsomeip::client_t client,
        std::shared_ptr<api::CallbackHandler<api::CommandResponse>> ctx) override {
        api::CommandResponse response;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            if (client != ownerClient_ || operationId_ == 0 ||
                request.operation_id() != operationId_) {
                setCommand(&response,
                           api::ECALL_COMMAND_RESULT_CODE_NOT_FOUND,
                           request.operation_id(),
                           "operation not found");
                ctx->reply(response);
                return;
            }

            active_ = false;
            state_ = api::ECALL_STATE_CANCELLED;
            setCommand(&response,
                       api::ECALL_COMMAND_RESULT_CODE_OK,
                       operationId_,
                       "operation cancelled");
        }
        ctx->reply(response);
        api::ECallStateChangedEvent event;
        fillStatus(event.mutable_status());
        (void)eCallStateChanged(event);
    }

    void onGetECallStatusRequest(
        const api::GetECallStatusRequest& request,
        vsomeip::client_t client,
        std::shared_ptr<api::CallbackHandler<api::GetECallStatusResponse>> ctx) override {
        api::GetECallStatusResponse response;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            if (operationId_ == 0 && request.operation_id() == 0) {
                setCommand(response.mutable_command(), api::ECALL_COMMAND_RESULT_CODE_OK,
                           0, "smoke server ready");
                fillStatusUnlocked(response.mutable_status());
            } else if (client != ownerClient_ ||
                (request.operation_id() != 0 &&
                 request.operation_id() != operationId_)) {
                setCommand(response.mutable_command(),
                           api::ECALL_COMMAND_RESULT_CODE_NOT_FOUND,
                           request.operation_id(),
                           "operation not found");
            } else {
                setCommand(response.mutable_command(),
                           api::ECALL_COMMAND_RESULT_CODE_OK,
                           operationId_,
                           "status available");
                fillStatusUnlocked(response.mutable_status());
            }
        }
        ctx->reply(response);
    }

    void onUpdateVehicleDataRequest(
        const api::UpdateVehicleDataRequest& request,
        vsomeip::client_t client,
        std::shared_ptr<api::CallbackHandler<api::CommandResponse>> ctx) override {
        api::CommandResponse response;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            if (!active_ || client != ownerClient_ || request.operation_id() != operationId_) {
                setCommand(&response, api::ECALL_COMMAND_RESULT_CODE_NOT_FOUND,
                           request.operation_id(), "operation not found");
            } else if (!request.has_vehicle_data() || request.vehicle_data().vin().size() != 17) {
                setCommand(&response, api::ECALL_COMMAND_RESULT_CODE_INVALID_ARGUMENT,
                           operationId_, "invalid vehicle data in smoke request");
            } else {
                setCommand(&response, api::ECALL_COMMAND_RESULT_CODE_OK,
                           operationId_, "vehicle data accepted by smoke server");
            }
        }
        ctx->reply(response);
        if (response.result() == api::ECALL_COMMAND_RESULT_CODE_OK) {
            api::MsdTransferStatusEvent event;
            event.set_operation_id(request.operation_id());
            event.set_call_id(42);
            event.set_state(api::ECALL_MSD_TRANSFER_STATE_SUCCEEDED);
            (void)msdTransferStatus(event);
        } else if (response.result() == api::ECALL_COMMAND_RESULT_CODE_INVALID_ARGUMENT) {
            api::FaultOccurredEvent event;
            event.set_operation_id(request.operation_id());
            event.set_source("smoke-validation");
            event.set_message("Synthetic non-fatal fault: invalid smoke vehicle data");
            event.set_platform_code(-22);
            event.set_fatal(false);
            (void)faultOccurred(event);
        }
    }

private:
    void fillStatus(api::ECallStatus* status) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        fillStatusUnlocked(status);
    }

    void fillStatusUnlocked(api::ECallStatus* status) const {
        status->set_operation_id(operationId_);
        status->set_state(state_);
        status->set_call_id(operationId_ == 0 ? 0 : 42);
        status->set_msd_state(api::ECALL_MSD_TRANSFER_STATE_PENDING);
        status->set_voice_state(
            operationId_ == 0 ? api::ECALL_VOICE_CALL_STATE_UNSPECIFIED
                              : (active_ ? api::ECALL_VOICE_CALL_STATE_ACTIVE
                                         : api::ECALL_VOICE_CALL_STATE_ENDED));
        status->set_last_platform_code(0);
        status->set_detail("SOME/IP smoke server; Quectel APIs are not invoked");
        status->set_client_request_id(clientRequestId_);
        status->set_call_type(callType_);
    }

    std::mutex stateMutex_;
    bool active_{false};
    vsomeip::client_t ownerClient_{0U};
    std::uint64_t clientRequestId_{0};
    api::ECallCallType callType_{api::ECALL_CALL_TYPE_UNSPECIFIED};
    std::string startRequestBytes_;
    std::uint64_t operationId_{0};
    std::uint64_t nextOperationId_{1};
    api::ECallState state_{api::ECALL_STATE_IDLE};
};

} // namespace

int main() {
    if (std::signal(SIGINT, handleSignal) == SIG_ERR ||
        std::signal(SIGTERM, handleSignal) == SIG_ERR) {
        std::cerr << "Failed to install signal handlers" << std::endl;
        return 1;
    }

    SmokeServer server;
    if (!server.start(api::SERVICE_ID_0x0055)) {
        std::cerr << "Failed to start ECall SOME/IP smoke server" << std::endl;
        return 1;
    }

    std::cout << "ECall SOME/IP smoke server is offering service 0x0055, instance 0x5678"
              << std::endl;
    while (g_running != 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    server.stop();
    return 0;
}
