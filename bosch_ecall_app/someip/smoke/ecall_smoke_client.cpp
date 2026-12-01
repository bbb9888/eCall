#include "proxy/ECallServiceProxy.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <iostream>
#include <mutex>

namespace api = bosch::nad::ecall;

namespace {

class SmokeClient final : public api::ECallServiceProxy {
public:
    SmokeClient() : api::ECallServiceProxy("ECallClient") {}

    bool waitForService(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        return condition_.wait_for(lock, timeout, [this] { return available_; });
    }

    bool waitForStartResponse(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        return condition_.wait_for(lock, timeout, [this] { return startResponseReceived_; });
    }

    api::ReturnStatus startStatus() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return startStatus_;
    }

    api::StartECallResponse startResponse() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return startResponse_;
    }

    void onStartECallResponse(api::ReturnStatus status,
                              const api::StartECallResponse& response) override {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            startStatus_ = status;
            startResponse_ = response;
            startResponseReceived_ = true;
        }
        condition_.notify_all();
    }

    void onCancelECallResponse(api::ReturnStatus, const api::CommandResponse&) override {}
    void onUpdateVehicleDataResponse(api::ReturnStatus, const api::CommandResponse&) override {}
    void onECallStateChanged(const api::ECallStateChangedEvent&) override {}
    void onMsdTransferStatus(const api::MsdTransferStatusEvent&) override {}
    void onVoiceCallChanged(const api::VoiceCallChangedEvent&) override {}
    void onFaultOccurred(const api::FaultOccurredEvent&) override {}
    void onServiceAvailable(vsomeip::service_t service, bool available) override {
        if (service != api::SERVICE_ID_0x0055) {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            available_ = available;
        }
        condition_.notify_all();
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable condition_;
    bool available_{false};
    bool startResponseReceived_{false};
    api::ReturnStatus startStatus_{api::ReturnStatus::InternalError};
    api::StartECallResponse startResponse_;
};

} // namespace

int main() {
    SmokeClient client;
    if (!client.start(api::SERVICE_ID_0x0055)) {
        std::cerr << "Failed to start ECall SOME/IP smoke client" << std::endl;
        return 1;
    }

    if (!client.waitForService(std::chrono::seconds(10))) {
        std::cerr << "Service 0x0055/0x5678 did not become available" << std::endl;
        client.stop();
        return 2;
    }

    api::GetECallStatusRequest statusRequest;
    statusRequest.set_operation_id(0);
    api::GetECallStatusResponse statusResponse;
    const auto status = client.getECallStatus(
        statusRequest, statusResponse, std::chrono::seconds(3));
    if (status != api::ReturnStatus::Ok) {
        std::cerr << "getECallStatus failed with transport status "
                  << static_cast<int>(status) << std::endl;
        client.stop();
        return 3;
    }

    api::StartECallRequest startRequest;
    startRequest.set_client_request_id(1);
    startRequest.set_call_type(api::ECALL_CALL_TYPE_TEST);
    startRequest.set_activation_type(api::ECALL_ACTIVATION_TYPE_MANUAL);
    startRequest.set_test_number("5550100");
    startRequest.mutable_vehicle_data()->set_vin("WVWZZZ1JZXW000001");

    const auto dispatchStatus = client.startECall(startRequest);
    if (dispatchStatus != api::ReturnStatus::Ok ||
        !client.waitForStartResponse(std::chrono::seconds(3))) {
        std::cerr << "startECall did not return a response" << std::endl;
        client.stop();
        return 4;
    }

    const auto startResponse = client.startResponse();
    if (client.startStatus() != api::ReturnStatus::Ok ||
        startResponse.command().result() != api::ECALL_COMMAND_RESULT_CODE_ACCEPTED) {
        std::cerr << "startECall returned an unexpected result" << std::endl;
        client.stop();
        return 5;
    }

    std::cout << "SOME/IP smoke test passed; operation_id="
              << startResponse.command().operation_id() << std::endl;
    client.stop();
    return 0;
}
