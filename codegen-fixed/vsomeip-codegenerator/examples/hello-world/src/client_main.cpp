#include "HelloWorldServiceProxy.hpp"   // <── generated

#include <chrono>
#include <csignal>
#include <iostream>
#include <thread>

using namespace someip::gen::helloworld;

static std::atomic<bool> g_running{true};

class HelloWorldClient : public HelloWorldServiceProxy {
public:
    HelloWorldClient()
        : HelloWorldServiceProxy("HelloWorldClient") {}

    // ── Availability ─────────────────────────────────────────────────────────
    void onServiceAvailable(vsomeip::service_t service, bool available) override {
        if (available) {
            std::cout << "[Client] hello_world_client service " << std::hex << service << " is available\n";
        } else {
            std::cout << "[Client] hello_world_client service " << std::hex << service << " not available\n";
        }
    }

    // ── Method response callbacks ─────────────────────────────────────────────

    void onSetHelloAsyncResponse(ReturnStatus ok,const helloResponse& response) override {
        if (ok != ReturnStatus::Ok) { std::cerr << "[Client] send failed\n"; return; }
        std::cout << "[Client] Response result: " << response.a() << "\n";
    }

    // ── Broadcast / event callbacks ───────────────────────────────────────────

    void onNotifyStatus(const aliveStatus& status) override{
        std::cout << "[Client] Status received: " << status.a() << " " << std::dec << status.b() << std::endl;
    }

    void onSetHelloNoPayloadResponse(ReturnStatus ok, const helloResponse& response) override {
        if (ok != ReturnStatus::Ok) { std::cerr << "[Client] send failed\n"; return; }
        std::cout << "[Client] Response for no-payload method: " << response.a() << "\n";
    }


    void onSetTraceResponse(ReturnStatus ok, const logConfiguration& response){
        if (ok != ReturnStatus::Ok) { std::cerr << "[Client] send failed\n"; return; }
        std::cout << "[Client] Response for trace method: " <<
            response.traceclass() <<
            response.severity() <<
            response.selectedchannel() << "\n";
    }

    void onGetSoftwareVersionResponse(ReturnStatus ok, const softwareVersion& response){
        if (ok != ReturnStatus::Ok) { std::cerr << "[Client] send failed\n"; return; }
        std::cout << "[Client] Response for software version method: " <<
        response.version() <<
        response.returncode() << "\n";
    }

    void onGetItcsResponse(ReturnStatus ok, const itcList& response){
        if (ok != ReturnStatus::Ok) { std::cerr << "[Client] send failed\n"; return; }
        std::cout << "[Client] Response for GetItcs method: " <<
        response.items().at(0).itc() <<
        response.items().at(0).status() <<"\n";
    }

    void onSetSystemProfileUpdateResponse(ReturnStatus status, const systemState& response){
        if (status != ReturnStatus::Ok) { std::cerr << "[Client] send failed\n"; return; }
        std::cout << "[Client] Response for SetSystemProfileUpdate: " << response.systemstate() << "\n";
    }

    void onGetTraceResponse(ReturnStatus status, const logConfiguration& response){
        if (status != ReturnStatus::Ok) { std::cerr << "[Client] send failed\n"; return; }
        std::cout << "[Client] Response for GetTrace: " <<
        response.traceclass() <<
        response.severity() <<
        response.selectedchannel() << "\n";
    }

    void onItcsEvent(const itcList& event){
        std::cout << "[Client] ITC event received: " <<
        event.items().at(0).itc() <<
        event.items().at(0).status() << "\n";
        g_running = false;
    }

    void onTraceEvent(const tracesEvent& event){
        std::cout << "[Client] Trace event received: " <<
        event.tracesmessage() << "\n";
    }

    void sendReq(){
        asyncReq();
    }

    void FireForget(){
        fireForgetReq();
    }

    void sendSyncReq() {
        syncReq();
    }

    void sendWithoutPayload() {
        asyncReqNoPayload();
    }

    void sendSyncFail() {
        syncReqFail();
    }

    void sendSetTrace() {
        sendTrace();
    }

    void sendGetSoftwareVersion() {
        sendSoftwareVersion();
    }

    void sendSetProfileUpdate() {
        setSystemProfileUpdateReq();
    }

    void sendGetItcs() {
        sendItcs();
    }

    void sendGetTrace() {
        getTraceReq();
    }

protected:
    void asyncReq() {
        // All calls are non-blocking — response arrives via the callback above.
        {
            helloRequest req;
            req.set_a("Hello");
            std::cout << "[Client] Sending Hello\n";
            if(setHelloAsync(req) != ReturnStatus::Ok) {
                std::cerr << "[Client] callHelloAsync failed\n";
            }
        }
    }

    void fireForgetReq(){
        fireForgetRequest request;
        request.set_a("This Fire and forget from client");
        std::cout << "[Client] Sending fire and forget …\n";
        if(setHelloFireForget(request) != ReturnStatus::Ok) {
            std::cerr << "[Client] sendHelloFireForget failed\n";
        }
    }

    void asyncReqNoPayload(){
        std::cout << "[Client] Sending request without payload …\n";
        if(setHelloNoPayload() != ReturnStatus::Ok) {
            std::cerr << "[Client] callHelloNoPayload failed\n";
        }
    }

    void syncReq() {
        helloRequest request;
        request.set_a("Hello from sync request");

        helloResponse response;
        std::cout << "[Client] Sending synchronous request (default timeout)\n";
        ReturnStatus ret = setHelloSync(request, response);
        if (ReturnStatus::Ok == ret) {
            std::cout << "[Client] Sync response (default): " << response.a() << "\n";
        } else if (ReturnStatus::ResponseTimeout == ret) {
            std::cerr << "[Client] Sync request timed out (default)\n";
        } else {
            std::cerr << "[Client] Sync request failed (default)\n";
        }
    }

    void syncReqFail(){
        helloRequest request;
        helloResponse response_custom;
        std::cout << "[Client] Sending synchronous request (1500 ms timeout) Expected fail\n";
        ReturnStatus ret = setHelloSync(
            request,
            response_custom,
            std::chrono::milliseconds{1500});
        if (ReturnStatus::Ok == ret) {
            std::cout << "[Client] Sync response (custom): " << response_custom.a() << "\n";
        } else if(ReturnStatus::ResponseTimeout == ret) {
            std::cerr << "[Client] Sync request timed out (custom)\n";
        } else {
            std::cerr << "[Client] Sync request failed (custom)\n";
        }
    }

    void sendTrace() {
        logConfiguration request;
        request.set_traceclass(1);
        request.set_severity(Severity::SEVERITY_CRIT);
        request.set_selectedchannel(OutputChannel::OUTPUT_CHANNEL_SYSLOG);
        std::cout << "[Client] Sending trace configuration request …\n";
        if(setTrace(request) != ReturnStatus::Ok) {
            std::cerr << "[Client] setTrace failed\n";
        }
    }

    void sendSoftwareVersion() {
        std::cout << "[Client] Sending GetSoftwareVersion request …\n";
        if(getSoftwareVersion() != ReturnStatus::Ok) {
            std::cerr << "[Client] getSoftwareVersion failed\n";
        }
    }

    void sendItcs() {
        std::cout << "[Client] Sending GetItcs request …\n";
        if(getItcs() != ReturnStatus::Ok) {
            std::cerr << "[Client] getItcs failed\n";
        }
    }

    void setSystemProfileUpdateReq(){
        systemState request;
        request.set_systemstate(PowerState::OFF);
        std::cout << "[Client] Sending SetSystemProfileUpdate request …\n";
        if(setSystemProfileUpdate(request) != ReturnStatus::Ok) {
            std::cerr << "[Client] setSystemProfileUpdate failed\n";
        }
    }

    void getTraceReq(){
        std::cout << "[Client] Sending GetTrace request …\n";
        if(getTrace() != ReturnStatus::Ok) {
            std::cerr << "[Client] getTrace failed\n";
        }
    }
};

// ─── main ─────────────────────────────────────────────────────────────────────

int main() {
    std::signal(SIGINT,  [](int){ g_running = false; });
    std::signal(SIGTERM, [](int){ g_running = false; });

    HelloWorldClient client;
    client.start();   // non-blocking

    std::cout << "[Client] Started — waiting for service …\n";

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    client.sendReq();

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    client.sendWithoutPayload();

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    client.FireForget();

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    client.sendSyncReq();

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    client.sendSyncFail();

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    client.sendSetTrace();

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    client.sendGetSoftwareVersion();

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    client.sendSetProfileUpdate();

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    client.sendGetTrace();

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    client.sendGetItcs();

    while (g_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    std::cout << "[Client] Stopping\n";
    client.stop();
    return 0;
}