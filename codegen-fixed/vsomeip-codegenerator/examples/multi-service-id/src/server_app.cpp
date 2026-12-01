#include "diagnosticMultiServiceServiceStub.hpp"   // <── generated

#include <chrono>
#include <csignal>
#include <iostream>
#include <sstream>
#include <thread>
#include <vector>

using namespace someipgen::bosch::diagnosticMultiService;

static std::atomic<bool> g_running{true};

class ServerApp : public diagnosticMultiServiceServiceStub {
public:
    ServerApp()
        : diagnosticMultiServiceServiceStub("ServerApp") {}

    // ── Method request callbacks ─────────────────────────────────────────────

    void onSetPublicMethodRequest(
        const methodExample& request,
        std::shared_ptr<CallbackHandler<methodExample>> ctx) override {
        std::cout << "[Server] onSetPublicMethodRequest Request received: " << request.a() << "\n";
        methodExample response;
        response.set_a("Response from Server from service 0x0104");
        ctx->reply(response);
    }

    void onSetTraceRequest(
        const logConfiguration& request,
        std::shared_ptr<CallbackHandler<logConfiguration>> ctx) override {
        std::cout << "[Server] onSetTraceRequest Request received: " << "\n";
    }

    void onGetSoftwareVersionRequest(
        std::shared_ptr<CallbackHandler<softwareVersion>> ctx) override {
        std::cout << "[Server] onGetSoftwareVersionRequest Request received" << "\n";
        softwareVersion response;
        response.set_version("v1.2.3");
        response.set_returncode(0);
        ctx->reply(response);
    }

    void onGetItcsRequest(
        std::shared_ptr<CallbackHandler<itcList>> ctx) override {
        std::cout << "[Server] onGetItcsRequest Request received: " << "\n";
    }

    void onSetRestrictedMethodOneRequest(
        const methodExample& request,
        std::shared_ptr<CallbackHandler<methodExample>> ctx) override {
        std::cout << "[Server] onSetRestrictedMethodOneRequest Request received: " << request.a() << "\n";
        methodExample response;
        response.set_a("Response from Server from service 0x0105");
        ctx->reply(response);
    }

    void onSetSystemProfileUpdateRequest(
        const systemState& request,
        std::shared_ptr<CallbackHandler<systemState>> ctx) override {
        std::cout << "[Server] onSetSystemProfileUpdateRequest Request received: " << "\n";
    }

    void onGetTraceRequest(
        std::shared_ptr<CallbackHandler<someipgen::bosch::diagnosticMultiService::logConfiguration>> ctx) {}

protected:
};

// ─── main ─────────────────────────────────────────────────────────────────────

int main(int argc, char* argv[]) {
    std::signal(SIGINT,  [](int){ g_running = false; });
    std::signal(SIGTERM, [](int){ g_running = false; });

    if (argc < 2) {
        std::cerr << "Usage: ./serverapp <mode>\n";
        return 1;
    }

    ServerApp server;

    std::string mode = argv[1];

    if (mode == "normal") {
        std::cout << "Running in NORMAL mode\n";
        std::cout << "Starting server with service 0x0105 and 0x0100\n";
        server.start(SERVICE_ID_0x0105,SERVICE_ID_0x0100);
    }
    else if (mode == "diagnostic") {
        std::cout << "Running in DIAGNOSTIC mode\n";
        std::cout << "Starting server with service 0x0105, 0x0100 and 0x0106\n";
        server.start(SERVICE_ID_0x0105,SERVICE_ID_0x0100,SERVICE_ID_0x0106);
    }
    else {
        std::cerr << "Invalid mode: " << mode << "\n";
        return 1;
    }

    while (g_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    std::cout << "[Server] Stopping\n";
    server.stop();
    return 0;
}