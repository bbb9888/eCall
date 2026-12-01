#include "DataTypeExampleServiceProxy.hpp"   // <── generated

#include <chrono>
#include <csignal>
#include <iostream>
#include <thread>

using namespace someip::gen::datatypeexample;

static std::atomic<bool> appRunning{true};

class MyDataTypeClient : public DataTypeExampleServiceProxy {
public:
    MyDataTypeClient()
        : DataTypeExampleServiceProxy("DataTypeExampleClient") {}

    // ── Availability ─────────────────────────────────────────────────────────
    void onServiceAvailable(vsomeip::service_t service, bool available) override {
        if (available) {
            std::cout << "[Client] DataTypeExampleClient service" << "0x" << std::hex << service << " is available\n";
        } else {
            std::cout << "[Client] DataTypeExampleClient service" << "0x" << std::hex << service << " not available\n";
        }
    }

    // ── Method response callbacks ─────────────────────────────────────────────

    void onDataMethodResponse(ReturnStatus ok,const dataResponse& response) override {
        if (ok != ReturnStatus::Ok) {
            std::cerr << "[Client] send failed\n"; return;
        }

        std::cout << "[Client] Data type Response result: " << std::boolalpha << response.result() << "\n";
    }

    void onVectorMethodResponse(ReturnStatus ok,const vectorResponse& response) override {
        if (ok != ReturnStatus::Ok) {
            std::cerr << "[Client] send failed\n"; return;
        }

        std::cout << "[Client] vector type Response result: " << std::boolalpha << response.result() << "\n";
    }

    void onSetTraceResponse(ReturnStatus status, const logConfiguration& response) {}
    void onGetSoftwareVersionResponse(ReturnStatus status, const softwareVersion& response) {}
    void onGetItcsResponse(ReturnStatus status, const itcList& response) {}
    void onSetSystemProfileUpdateResponse(ReturnStatus status, const systemState& response) {}
    void onGetTraceResponse(ReturnStatus status, const logConfiguration& response) {}
    void onItcsEvent(const itcList& event) {}
    void onTraceEvent(const tracesEvent& event) {}



    void sendDataTypeRequest(){
        sendDataReq();
    }

    void sendVectorRequest(){
        sendVectorReq();
        appRunning = false;
    }

protected:
    void sendDataReq() {
        dataRequest request;

        //double
        request.set_var_double(3.141592653589793);

        //float
        request.set_var_float(5.75f);

        //bool
        request.set_var_bool(true);

        //byte
        request.set_var_bytes("\x0A\x0B\x0C", 3);

        //string
        request.set_var_string("this is string");

        //uint32
        request.set_var_uint32(0x12345);

        //sint32
        request.set_var_sint32(98765);

        //fixed32
        request.set_var_fixed32(102030);

        //sfixed32
        request.set_var_sfixed32(405060);

        dataMethod(request);
    }

    void sendVectorReq(){
        vectorRequest request;

        //bool
        request.add_rep_bool(true);
        request.add_rep_bool(false);
        request.add_rep_bool(false);

        request.add_rep_double(1.2);
        request.add_rep_double(2.3);
        request.add_rep_double(3.4);
        request.add_rep_double(4.5);

        request.add_rep_byte("x02");
        request.add_rep_byte("\x04\x03");

        request.add_rep_string("this");
        request.add_rep_string("is");
        request.add_rep_string("vector");

        request.add_rep_uint32(0x1234);
        request.add_rep_uint32(0x5678);

        vectorMethod(request);


    }
};

// ─── main ─────────────────────────────────────────────────────────────────────

int main() {
    std::signal(SIGINT,  [](int){ appRunning = false; });
    std::signal(SIGTERM, [](int){ appRunning = false; });

    MyDataTypeClient client;
    client.start();   // non-blocking

    std::cout << "[Client] Started — waiting for service …\n";

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    client.sendDataTypeRequest();

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    client.sendVectorRequest();


    while (appRunning) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    std::cout << "[Client] Stopping\n";
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    client.stop();
    return 0;
}