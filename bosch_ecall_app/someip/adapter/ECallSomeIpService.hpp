#pragma once

#include "ecall_core.h"
#include "stub/ECallServiceStub.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace bosch::nad::ecall {

class ECallSomeIpService final : public ECallServiceStub {
public:
    ECallSomeIpService(bool allowEmergency,
                       std::string approvedTestNumber,
                       std::uint32_t testCallMaxDurationSeconds,
                       std::uint32_t hangupConfirmationTimeoutSeconds);
    ~ECallSomeIpService() override;

    bool initialiseCore();
    void shutdown();

    void onStartECallRequest(
        const StartECallRequest& request,
        vsomeip::client_t client,
        std::shared_ptr<CallbackHandler<StartECallResponse>> ctx) override;
    void onCancelECallRequest(
        const CancelECallRequest& request,
        vsomeip::client_t client,
        std::shared_ptr<CallbackHandler<CommandResponse>> ctx) override;
    void onGetECallStatusRequest(
        const GetECallStatusRequest& request,
        vsomeip::client_t client,
        std::shared_ptr<CallbackHandler<GetECallStatusResponse>> ctx) override;
    void onUpdateVehicleDataRequest(
        const UpdateVehicleDataRequest& request,
        vsomeip::client_t client,
        std::shared_ptr<CallbackHandler<CommandResponse>> ctx) override;

private:
    static void coreEventCallback(const ecall_core_event_t* event, void* userData);
    void publishCoreEvent(const ecall_core_event_t& event);

    static bool toCoreVehicle(const VehicleData& source,
                              ecall_core_vehicle_data_t* target);
    static bool toCoreStartRequest(vsomeip::client_t client,
                                   const StartECallRequest& source,
                                   ecall_core_start_request_t* target);
    static ECallCommandResultCode toProtoResult(ecall_core_result_t result);
    static ECallState toProtoState(ecall_core_state_t state);
    static ECallMsdTransferState toProtoMsdState(ecall_core_msd_state_t state);
    static ECallVoiceCallState toProtoVoiceState(ecall_core_voice_state_t state);
    static void fillProtoStatus(const ecall_core_status_t& source,
                                ECallStatus* target);
    static void fillCommand(ecall_core_result_t result,
                            std::uint64_t operationId,
                            std::int32_t platformCode,
                            CommandResponse* response);
    void joinRequestWorkers();

    bool allowEmergency_;
    std::string approvedTestNumber_;
    std::uint32_t testCallMaxDurationSeconds_;
    std::uint32_t hangupConfirmationTimeoutSeconds_;
    std::atomic_bool coreInitialised_{false};
    std::atomic_bool publishEvents_{false};
    std::atomic_bool shuttingDown_{false};
    std::atomic_bool vehicleUpdateInProgress_{false};
    std::mutex coreRequestMutex_;
    std::mutex requestWorkersMutex_;
    std::thread vehicleUpdateWorker_;
};

} // namespace bosch::nad::ecall
