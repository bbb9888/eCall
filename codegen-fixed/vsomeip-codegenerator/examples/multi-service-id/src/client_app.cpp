#include "DiagnosticMultiServiceServiceProxy.hpp"   // <── generated

#include <chrono>
#include <csignal>
#include <iostream>
#include <sstream>
#include <thread>
#include <vector>

using namespace someipgen::bosch::diagnosticMultiService;

static std::atomic<bool> g_running{true};

class ClientApp : public DiagnosticMultiServiceServiceProxy {
public:
    ClientApp()
        : DiagnosticMultiServiceServiceProxy("ClientApp") {}

    // ── Availability ─────────────────────────────────────────────────────────
    void onServiceAvailable(vsomeip::service_t service_id, bool available) override {
        if (available) {
            std::cout << "[Client] DiagnosticMultiService service " << "0x0" << std::hex << service_id << " is available\n";
        } else {
            std::cout << "[Client] DiagnosticMultiService service " << "0x0" << std::hex << service_id << " not available\n";
        }
    }

    // ── Method response callbacks ─────────────────────────────────────────────

    void onSetPublicMethodResponse(ReturnStatus ok,const methodExample& response) override {
        if (ok != ReturnStatus::Ok) { std::cerr << "[Client] send failed\n"; return; }
        std::cout << "[Client] Response result: " << response.a() << "\n";
    }

    void onSetTraceResponse(ReturnStatus ok,const logConfiguration& response) override {
        if (ok != ReturnStatus::Ok) { std::cerr << "[Client] send failed\n"; return; }
        std::cout << "[Client] Response result: " << response.traceclass() << "\n";
    }

    void onGetSoftwareVersionResponse(ReturnStatus ok,const softwareVersion& response) override {
        if (ok != ReturnStatus::Ok) { std::cerr << "[Client] send failed\n"; return; }
        std::cout << "[Client] Response result: " << response.version() << "\n";
    }

    void onGetItcsResponse(ReturnStatus ok,const itcList& response) override {
        if (ok != ReturnStatus::Ok) { std::cerr << "[Client] send failed\n"; return; }
        std::cout << "[Client] Response result: " << response.items().at(0).itc() << "\n";
    }

    void onSetRestrictedMethodOneResponse(ReturnStatus ok,const methodExample& response) override {
        if (ok != ReturnStatus::Ok) { std::cerr << "[Client] send failed\n"; return; }
        std::cout << "[Client] Response result: " << response.a() << "\n";
    }

    void onSetSystemProfileUpdateResponse(ReturnStatus ok,const systemState& response) override {
        if (ok != ReturnStatus::Ok) { std::cerr << "[Client] send failed\n"; return; }
        std::cout << "[Client] Response result: " << "\n";
    }

    // ── Broadcast / event callbacks ───────────────────────────────────────────

    void onNotifyPublicEvent(const eventExample& status) override{
        std::cout << "[Client] Status received: " << status.a() << " " << std::dec << status.b() << std::endl;
    }

    void onNotifyRestrictedEvent(const eventExample& event) override{
        std::cout << "[Client] Status received: " << std::endl;
    }

    void onItcsEvent(const itcList& response) override {
        std::cout << "[Client] ITC event received: " << response.items().at(0).itc() << " " << response.items().at(0).status() << "\n";
    }

    void onGetTraceResponse(ReturnStatus status, const logConfiguration& response){}

    void onTraceEvent(const tracesEvent& event){}

    void sendNormalServiceRequest() {
        methodExample request;
        request.set_a("From service 0x0104");
        setPublicMethod(request);
    }

    void sendDiagnosticServiceRequest() {
        methodExample request;
        request.set_a("From service 0x0105");
        ReturnStatus ret = setRestrictedMethodOne(request);
        if( ret != ReturnStatus::Ok) {
            std::cout << "[Client] sendHelloFireForget failed\n" << static_cast<int>(ret) << "\n";
        }
    }

    void sendGenericServiceRequest() {
        getSoftwareVersion();
    }
protected:
};

// ─── main ─────────────────────────────────────────────────────────────────────

int main(int argc, char* argv[]) {
    std::signal(SIGINT,  [](int){ g_running = false; });
    std::signal(SIGTERM, [](int){ g_running = false; });

    if (argc < 2) {
        std::cerr << "Usage: ./clientapp <mode>\n";
        return 1;
    }

    ClientApp client;

    std::string mode = argv[1];

    if (mode == "normal") {
        std::cout << "Running in NORMAL mode\n";
        std::cout << "[Client] Starting client with service 0x0105 and 0x0100\n";
        client.start(SERVICE_ID_0x0105,SERVICE_ID_0x0100);
    }
    else if (mode == "diagnostic") {
        std::cout << "Running in DIAGNOSTIC mode\n";
        std::cout << "[Client] Starting client with service 0x0105, 0x0100 and 0x0106\n";
        client.start(SERVICE_ID_0x0105,SERVICE_ID_0x0100,SERVICE_ID_0x0106);
    }
    else {
        std::cerr << "Invalid mode: " << mode << "\n";
        return 1;
    }

    while (g_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        std::cout << "Choose Method to send \n"
                  << "1. Send 0x0105 Service method request\n"
                  << "2. Send 0x0100 Service method request\n"
                  << "3. Send 0x0106 Service method request\n"
                  << "Select an option: " << std::endl;
        int option;
        std::cin >> option;
        switch (option) {
            case 1:
                client.sendNormalServiceRequest();
                break;
            case 2:
                client.sendGenericServiceRequest();
                break;
            case 3:
                client.sendDiagnosticServiceRequest();
                break;
            default:
                std::cout << "Invalid option. Exiting...\n";
                g_running = false;
                break;
        }
    }

    std::cout << "[Client] Stopping\n";
    client.stop();
    return 0;
}