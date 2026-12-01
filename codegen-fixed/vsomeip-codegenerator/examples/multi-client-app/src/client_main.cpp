#include "DiagServiceProxy.hpp"
#include "CanServiceProxy.hpp"

#include <chrono>
#include <csignal>
#include <iostream>
#include <thread>
#include <iomanip>
#include <mutex>
#include <condition_variable>

static std::atomic<bool> g_running{true};

struct SyncState {
    std::mutex mtx;
    std::condition_variable cv;
    bool diag_ready = false;
    bool can_ready  = false;
    int diag_responses = 0;
    int can_responses  = 0;
};

class MyDiagClient : public someip::gen::diag::DiagServiceProxy {
public:
    MyDiagClient(SyncState& s) : DiagServiceProxy("DiagClient"), sync_(s) {}

    void onServiceAvailable(vsomeip::service_t service, bool available) override {
        if (available) {
            std::cout << "[Client] Diag service " << std::hex << service << " is available\n";
            {
                if(service == someip::gen::diag::SERVICE_ID_0x0026) {
                    std::lock_guard<std::mutex> lk(sync_.mtx);
                    sync_.diag_ready = true;
                } else if (service == someip::gen::diag::SERVICE_ID_0x0020) {
                    std::cerr << "[Client] Diag Generic Service " << std::hex << service << " is available\n";
                }
            }
            sync_.cv.notify_one();
        } else {
            if(service == someip::gen::diag::SERVICE_ID_0x0026) {
                std::cout << "[Client] Diag service " << std::hex << service << " went away\n";
                std::lock_guard<std::mutex> lk(sync_.mtx);
                sync_.diag_ready = false;
            } else if (service == someip::gen::diag::SERVICE_ID_0x0020) {
                std::cerr << "[Client] Diag Generic Service " << std::hex << service << " went away\n";
            }
        }
    }

    void onComponentStatusResponse(someip::gen::diag::ReturnStatus ok, const someip::gen::diag::componentStatusResponse&) override {
        if (ok != someip::gen::diag::ReturnStatus::Ok) {
            std::cerr << "[Client] Diag response failed\n";
            return;
        }
        std::cout << "[Client] Diag componentStatusResponse received\n";
    }

    void onComponentStatusEvent(const someip::gen::diag::componentStatusResult& status) override{
        std::cout << "[client] diag component status received: ";
        for (unsigned char c : status.sccappstat()) {
            std::cout << "  SCCAPPSTATUS " << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(c) << "]\n";
        }
        for (unsigned char c : status.sccappver()) {
            std::cout << "  SCCAPPVERSION " << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(c) << "]\n";
        }
        {
            std::lock_guard<std::mutex> lk(sync_.mtx);
            sync_.diag_responses++;
        }
        sync_.cv.notify_one();
    }

    void onSetDiagItc(const someip::gen::diag::diagItc& itc) override {
        std::cout << "[Client] Received DiagItc:\n";
        for (int i = 0; i < itc.itc_size(); ++i) {
            for (unsigned char c : itc.itc(i)) {
                std::cout << "  DiagItc[" << std::hex << std::setw(2) << std::setfill('0')
                          << static_cast<int>(c) << "]\n";
            }
        }
    }

    void sendComponentStatus() {
        someip::gen::diag::componentStatusRequest req;
        req.set_appstatus("\x10", 1);
        req.set_appversion("\x20", 1);
        std::cout << "[Client] Sending Diag component status request\n";
        componentStatus(req);
    }

    void onItcsEvent(const someip::gen::diag::itcList& event) {}
    void onGetItcsResponse(someip::gen::diag::ReturnStatus status, const someip::gen::diag::itcList& response) {}
    void onGetSoftwareVersionResponse(someip::gen::diag::ReturnStatus status, const someip::gen::diag::softwareVersion& response) {}
    void onSetTraceResponse(someip::gen::diag::ReturnStatus status, const someip::gen::diag::logConfiguration& response) {}
    void onSetSystemProfileUpdateResponse(someip::gen::diag::ReturnStatus status, const someip::gen::diag::systemState& response) {}
    void onGetTraceResponse(someip::gen::diag::ReturnStatus status, const someip::gen::diag::logConfiguration& response) {}
    void onTraceEvent(const someip::gen::diag::tracesEvent& event){}

private:
    friend class MyCanClient;   // so main can access the shared state
    SyncState& sync_;
};

class MyCanClient : public someip::gen::can::CanServiceProxy {
public:
    MyCanClient(SyncState& s) : CanServiceProxy("CanClient"), sync_(s) {}   // ← fixed app name

    void onServiceAvailable(vsomeip::service_t service, bool available) override {
        if (available) {
            if(service==someip::gen::can::SERVICE_ID_0x0016) {
                std::cout << "[Client] Can service " << std::hex << service << " is available\n";
                {
                    std::lock_guard<std::mutex> lk(sync_.mtx);
                    sync_.can_ready = true;
                }
                sync_.cv.notify_one();
            } else if(service==someip::gen::can::SERVICE_ID_0x0010) {
                std::cerr << "[Client] Can Generic service " << std::hex << service << " is available\n";
            }
        } else {
            if(service==someip::gen::can::SERVICE_ID_0x0016) {
                std::cout << "[Client] Can service " << std::hex << service << " went away\n";
                {
                    std::lock_guard<std::mutex> lk(sync_.mtx);
                    sync_.can_ready = false;
                }
            } else if(service==someip::gen::can::SERVICE_ID_0x0010) {
                std::cerr << "[Client] Can Generic service " << std::hex << service << " went away\n";
            }
        }
    }

    void onComponentStatusResponse(someip::gen::can::ReturnStatus ok, const someip::gen::can::componentStatusResponse&) override {
        if (ok != someip::gen::can::ReturnStatus::Ok) {
            std::cerr << "[Client] Can response failed\n";
            return;
        }
        std::cout << "[Client] Can componentStatusResponse received\n";
    }

    void onComponentStatusEvent(const someip::gen::can::componentStatusResult& status) override{
        std::cout << "[client] CAN component status received: ";
        for (unsigned char c : status.sccappstat()) {
            std::cout << "  SCCAPPSTATUS " << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(c) << "]\n";
        }
        for (unsigned char c : status.sccappver()) {
            std::cout << "  SCCAPPVERSION " << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(c) << "]\n";
        }
        {
            std::lock_guard<std::mutex> lk(sync_.mtx);
            sync_.can_responses++;
        }
        sync_.cv.notify_one();
    }

    void onSetCanRaw(const someip::gen::can::canRaw& canraw) override {
        std::cout << "[Client] Received CanRaw:\n";
        for (int i = 0; i < canraw.itc_size(); ++i) {
            for (unsigned char c : canraw.itc(i)) {
                std::cout << "  CanRaw[" << std::hex << std::setw(2) << std::setfill('0')
                          << static_cast<int>(c) << "]\n";
            }
        }
    }

    void sendComponentStatus() {
        someip::gen::can::componentStatusRequest req;
        req.set_appstatus("\x40", 1);
        req.set_appversion("\x50", 1);
        std::cout << "[Client] Sending Can component status request\n";
        componentStatus(req);
    }

    void onItcsEvent(const someip::gen::can::itcList& event) {}
    void onGetItcsResponse(someip::gen::can::ReturnStatus status, const someip::gen::can::itcList& response) {}
    void onGetSoftwareVersionResponse(someip::gen::can::ReturnStatus status, const someip::gen::can::softwareVersion& response) {}
    void onSetTraceResponse(someip::gen::can::ReturnStatus status, const someip::gen::can::logConfiguration& response) {}
    void onSetSystemProfileUpdateResponse(someip::gen::can::ReturnStatus status, const someip::gen::can::systemState& response) {}
    void onGetTraceResponse(someip::gen::can::ReturnStatus status, const someip::gen::can::logConfiguration& response) {}
    void onTraceEvent(const someip::gen::can::tracesEvent& event){}

private:
    friend class MyDiagClient;
    SyncState& sync_;
};

// ─────────────────────────────────────────────────────────────────────
int main() {
    std::signal(SIGINT,  [](int){ g_running = false; });
    std::signal(SIGTERM, [](int){ g_running = false; });

    SyncState sync;

    MyDiagClient diagClient(sync);
    MyCanClient  canClient(sync);

    diagClient.start();
    canClient.start();

    std::cout << "[Client] Started — waiting for BOTH services …\n";

    // Wait until BOTH services are available
    {
        std::unique_lock<std::mutex> lk(sync.mtx);
        sync.cv.wait(lk, [&]() {
            return sync.diag_ready && sync.can_ready;
        });
    }

    std::cout << "[Client] BOTH services are ready → sending requests\n";

    diagClient.sendComponentStatus();
    canClient.sendComponentStatus();

    // Wait until BOTH responses are received OR shutdown requested
    {
        std::unique_lock<std::mutex> lk(sync.mtx);
        sync.cv.wait(lk, [&]() {
            return (sync.diag_responses >= 1 &&
                    sync.can_responses  >= 1) ||
                   !g_running;
        });

        if (sync.diag_responses >= 1 && sync.can_responses >= 1) {
            std::cout << "[Client] Both component status responses received → done\n";
        } else {
            std::cout << "[Client] Interrupted before receiving all responses\n";
        }
    }

    while (g_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        //g_running = false;
    }

    std::cout << "[Client] Stopping\n";
    diagClient.stop();
    canClient.stop();

    return 0;
}