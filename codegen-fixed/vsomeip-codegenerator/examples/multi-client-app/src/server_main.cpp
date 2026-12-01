#include "DiagServiceStub.hpp"   // <── generated
#include "CanServiceStub.hpp"   // <── generated

#include <chrono>
#include <csignal>
#include <iostream>
#include <thread>
#include <iomanip>

static std::atomic<bool> appRunning{true};
// ─── Business logic lives here ───────────────────────────────────────────────
//using namespace someip::gen::diag;

struct SyncState {
    std::mutex mtx;
    int count = 0;   // count how many requests received
};

class MyDiagServer : public someip::gen::diag::DiagServiceStub {
public:
    MyDiagServer(SyncState &s) : DiagServiceStub("diagServer"), sync(s) {}

    bool trigger = false;

    // ── Handler: add ─────────────────────────────────────────────────────────
    //
    // The framework calls this on a vsomeip worker thread.
    // ctx->reply() can be called from *any* thread — even a thread pool.
    //
    void onComponentStatusRequest(
        const someip::gen::diag::componentStatusRequest& request,
        std::shared_ptr<someip::gen::diag::CallbackHandler<someip::gen::diag::componentStatusResponse>> ctx) override
    {
        //std::cout << "[Server] Received, app status " << request.appstatus() << " app version: " << request.appversion()  << std::endl;

        for (unsigned char c : request.appstatus()) {
            std::cout << "AppStatus[" << std::hex << std::setw(2) << std::setfill('0')
            << static_cast<int>(c) << "]" << std::endl;
        }

        for (unsigned char c : request.appversion()) {
            std::cout << "AppVersion[" << std::hex << std::setw(2) << std::setfill('0')
            << static_cast<int>(c) << "]" << std::endl;
        }

        {
            std::lock_guard<std::mutex> lock(sync.mtx);
            sync.count++;

            if (sync.count == 2) {
                trigger = true;
                sync.count = 0; // reset
            }
        }

        someip::gen::diag::componentStatusResponse response;

        std::thread([ctx, response]() mutable {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            ctx->reply(response);
        }).detach();

        //appRunning = false;

    }

    void onSetTraceRequest(
        const someip::gen::diag::logConfiguration& request,
        std::shared_ptr<someip::gen::diag::CallbackHandler<someip::gen::diag::logConfiguration>> ctx){
    }

    void onGetSoftwareVersionRequest(
        std::shared_ptr<someip::gen::diag::CallbackHandler<someip::gen::diag::softwareVersion>> ctx){}
    void onGetItcsRequest(
        std::shared_ptr<someip::gen::diag::CallbackHandler<someip::gen::diag::itcList>> ctx){}

    void onSetSystemProfileUpdateRequest(
        const someip::gen::diag::systemState& request,
        std::shared_ptr<someip::gen::diag::CallbackHandler<someip::gen::diag::systemState>> ctx){}

    void onGetTraceRequest(
        std::shared_ptr<someip::gen::diag::CallbackHandler<someip::gen::diag::logConfiguration>> ctx) {}

    void sendItc(){
        notifyItcEvent();
    }

    void sendComponentResult(){
        notifyCsEvent();
    }

private:

    SyncState& sync;

    void notifyCsEvent(){
        someip::gen::diag::componentStatusResult result;
        result.set_sccappstat("\x03",1);
        result.set_sccappver("\x0b",1);
        someip::gen::diag::ReturnStatus resultStatus = componentStatusEvent(result);
        if (resultStatus != someip::gen::diag::ReturnStatus::Ok) {
            std::cerr << "[Server] Failed to notify component status event\n";
        }
    }

    void notifyItcEvent(){

        someip::gen::diag::diagItc itc;
        itc.add_itc("\x03", 1);
        itc.add_itc("\x04", 1);
        someip::gen::diag::ReturnStatus resultStatus = setDiagItc(itc);
        if (resultStatus != someip::gen::diag::ReturnStatus::Ok) {
            std::cerr << "[Server] Failed to notify diag ITC event\n";
        }
    }
};

class MyCanServer : public someip::gen::can::CanServiceStub {
public:
    MyCanServer(SyncState& s) : CanServiceStub("canServer"), sync(s) {}

    bool trigger = false;

    // ── Handler: add ─────────────────────────────────────────────────────────
    //
    // The framework calls this on a vsomeip worker thread.
    // ctx->reply() can be called from *any* thread — even a thread pool.
    //
    void onComponentStatusRequest(
        const someip::gen::can::componentStatusRequest& request,
        std::shared_ptr<someip::gen::can::CallbackHandler<someip::gen::can::componentStatusResponse>> ctx) override
    {
        //std::cout << "[Server] Received, app status " << request.appstatus() << " app version: " << request.appversion()  << std::endl;

        for (unsigned char c : request.appstatus()) {
            std::cout << "AppStatus[" << std::hex << std::setw(2) << std::setfill('0')
            << static_cast<int>(c) << "]" << std::endl;
        }

        for (unsigned char c : request.appversion()) {
            std::cout << "AppVersion[" << std::hex << std::setw(2) << std::setfill('0')
            << static_cast<int>(c) << "]" << std::endl;
        }

        {
            std::lock_guard<std::mutex> lock(sync.mtx);
            sync.count++;

            if (sync.count == 2) {
                trigger = true;
                sync.count = 0;
            }
        }

        someip::gen::can::componentStatusResponse response;

        std::thread([ctx, response]() mutable {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            ctx->reply(response);
        }).detach();

        //appRunning = false;

    }

    void onSetTraceRequest(
        const someip::gen::can::logConfiguration& request,
        std::shared_ptr<someip::gen::can::CallbackHandler<someip::gen::can::logConfiguration>> ctx){
    }

    void onGetSoftwareVersionRequest(
        std::shared_ptr<someip::gen::can::CallbackHandler<someip::gen::can::softwareVersion>> ctx){}
    void onGetItcsRequest(
        std::shared_ptr<someip::gen::can::CallbackHandler<someip::gen::can::itcList>> ctx){}

    void onSetSystemProfileUpdateRequest(
        const someip::gen::can::systemState& request,
        std::shared_ptr<someip::gen::can::CallbackHandler<someip::gen::can::systemState>> ctx){}

    void onGetTraceRequest(
        std::shared_ptr<someip::gen::can::CallbackHandler<someip::gen::can::logConfiguration>> ctx) {}

    void sendCanRaw(){
        notifyCrEvent();
    }

    void sendComponentResult(){
        notifyCsEvent();
    }

private:
    SyncState& sync;

    void notifyCsEvent(){
        someip::gen::can::componentStatusResult result;
        result.set_sccappstat("\x02",1);
        result.set_sccappver("\x0a",1);
        someip::gen::can::ReturnStatus resultStatus = componentStatusEvent(result);
        if (resultStatus != someip::gen::can::ReturnStatus::Ok) {
            std::cerr << "[Server] Failed to notify component status event\n";
        }
    }

    void notifyCrEvent(){

        someip::gen::can::canRaw itc;
        itc.add_itc("\x11", 1);
        itc.add_itc("\x12", 1);
        someip::gen::can::ReturnStatus resultStatus = setCanRaw(itc);
        if (resultStatus != someip::gen::can::ReturnStatus::Ok) {
            std::cerr << "[Server] Failed to notify CAN raw event\n";
        }
    }
};

// ─── main ────────────────────────────────────────────────────────────────────

int main() {
    std::signal(SIGINT,  [](int){ appRunning = false; });
    std::signal(SIGTERM, [](int){ appRunning = false; });

    SyncState s;
    MyDiagServer diagServer(s);
    MyCanServer canServer(s);

    std::thread srv_thread1([&diagServer]{
        diagServer.start();
    });

    std::thread srv_thread2([&canServer]{
        canServer.start();
    });

    std::cout << "diagServer server running\n";
    std::cout << "canServer server running\n";

    while (appRunning) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));

        if (diagServer.trigger || canServer.trigger) {
            diagServer.trigger = false;
            canServer.trigger  = false;

            diagServer.sendComponentResult();
            canServer.sendComponentResult();
        }
        diagServer.sendItc();
        canServer.sendCanRaw();
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        //appRunning = false;
    }

    std::cout << "diagServer server stopping\n";
    std::cout << "canServer server stopping\n";
    diagServer.stop();
    canServer.stop();

    srv_thread1.join();
    srv_thread2.join();
    return 0;
}