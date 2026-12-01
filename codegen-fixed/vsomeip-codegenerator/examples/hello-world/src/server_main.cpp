#include "HelloWorldServiceStub.hpp"   // <── generated

#include <chrono>
#include <csignal>
#include <iostream>
#include <thread>

static std::atomic<bool> runningApp{true};
static std::atomic<bool> syncResult{true};
// ─── Business logic lives here ───────────────────────────────────────────────
using namespace someip::gen::helloworld;
class HelloWorldServer : public HelloWorldServiceStub {
public:
    HelloWorldServer() : HelloWorldServiceStub("HelloWorldServer") {}

    // ── Handler: add ─────────────────────────────────────────────────────────
    //
    // The framework calls this on a vsomeip worker thread.
    // ctx->reply() can be called from *any* thread — even a thread pool.
    //
    void onSetHelloAsyncRequest(
        const someip::gen::helloworld::helloRequest& request,
        std::shared_ptr<CallbackHandler<helloResponse>> ctx) override
    {
        std::cout << "[Server] Received " << request.a()  << std::endl;

        helloResponse response;
        response.set_a(request.a() + " world");

        std::thread([ctx, response]() mutable {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            ctx->reply(response);
        }).detach();


        std::cout << "[Server] Send Alive broadcast " << std::endl;
        notifyEventStatus();

    }

    void onSetHelloNoPayloadRequest(
        std::shared_ptr<CallbackHandler<helloResponse>> ctx) override
    {
        std::cout << "[Server] Received request without payload" << std::endl;

        helloResponse response;
        response.set_a("This is without payload");

        std::thread([ctx, response]() mutable {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            ctx->reply(response);
        }).detach();

    }

    void onSetHelloFireForgetRequest(const fireForgetRequest& request) override {
        std::cout << "[Server] Received FireandForget: "<< request.a() << std::endl;
    }

    void onSetHelloSyncRequest(
        const helloRequest& request,
        std::shared_ptr<CallbackHandler<helloResponse>> ctx) override {
            std::cout << "[Server] Received synchronous request: " << request.a() << std::endl;

            if(syncResult){
                std::cout << "[Server] Simulating successful synchronous response\n";
                helloResponse response;
                response.set_a(request.a() + " from sync response");
                ctx->reply(response);
                syncResult = false; // Next sync request will timeout
            } else {
                std::cout << "[Server] Simulating failed synchronous response (timeout)\n";
                // Do not reply, causing the client to timeout
                return;
            }
        }

    void onSetTraceRequest(
        const logConfiguration& request,
        std::shared_ptr<CallbackHandler<logConfiguration>> ctx) override
    {
        std::cout << "[Server] Received SetTrace request: " << request.traceclass() << " " << request.severity() << " " << request.selectedchannel() << std::endl;
        logConfiguration response;
        response.set_traceclass(request.traceclass());
        response.set_severity(request.severity());
        response.set_selectedchannel(request.selectedchannel());
        ctx->reply(response);
    }

    virtual void onGetSoftwareVersionRequest(
        std::shared_ptr<CallbackHandler<softwareVersion>> ctx) override
    {
        std::cout << "[Server] Received GetSoftwareVersion request\n";
        softwareVersion response;
        response.set_version("1");
        response.set_returncode(0);
        ctx->reply(response);
    }

    void onGetItcsRequest(
        std::shared_ptr<CallbackHandler<itcList>> ctx){
        std::cout << "[Server] Received GetItcs request\n";
        itcList response;
        auto item = response.add_items();
        item->set_itc(42);
        item->set_status(0);
        ctx->reply(response);
        notifyItcsEvent();
        runningApp = false;
    }

    void onSetSystemProfileUpdateRequest(
        const systemState& request,
        std::shared_ptr<CallbackHandler<systemState>> ctx){
        std::cout << "[Server] Received SetSystemProfileUpdate request: " << request.systemstate() << std::endl;
        systemState response;
        response.set_systemstate(PowerState::ON);
        ctx->reply(response);
    }

    void onGetTraceRequest(
        std::shared_ptr<CallbackHandler<someip::gen::helloworld::logConfiguration>> ctx) {
        std::cout << "[Server] Received GetTrace request\n";
        notifyTraceEvent();
        logConfiguration response;
        response.set_traceclass(1);
        response.set_severity(Severity::SEVERITY_EMERG);
        response.set_selectedchannel(OutputChannel::OUTPUT_CHANNEL_FILE);
        ctx->reply(response);
        }


private:

    void notifyEventStatus(){

        aliveStatus status;
        status.set_a("Im alive");
        status.set_b(1);
        ReturnStatus result = notifyStatus(status);
        if (result != ReturnStatus::Ok) {
            std::cerr << "[Server] Failed to notify send status: " << static_cast<int>(result) << std::endl;
        }
    }

    void notifyItcsEvent(){
        itcList event;
        auto item = event.add_items();
        item->set_itc(99);
        item->set_status(1);
        ReturnStatus result = ItcsEvent(event);
        if (result != ReturnStatus::Ok) {
            std::cerr << "[Server] Failed to send ITC event: " << static_cast<int>(result) << std::endl;
        }
    }

    void notifyTraceEvent(){
        tracesEvent event;
        event.set_tracesmessage("This is a trace event");
        ReturnStatus result = traceEvent(event);
        if (result != ReturnStatus::Ok) {
            std::cerr << "[Server] Failed to send trace event: " << static_cast<int>(result) << std::endl;
        }
        std::cout << "[Server] Trace event sent\n";
    }
};

// ─── main ────────────────────────────────────────────────────────────────────

int main() {
    std::signal(SIGINT,  [](int){ runningApp = false; });
    std::signal(SIGTERM, [](int){ runningApp = false; });

    HelloWorldServer server;
    server.start();   // non-blocking — runs in background thread

    std::cout << "Helloworld server runningApp\n";

    while (runningApp) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(3000));
    std::cout << "Helloworld server stopping\n";
    server.stop();
    return 0;
}