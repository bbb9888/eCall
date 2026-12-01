#include "DataTypeExampleServiceStub.hpp"   // <── generated

#include <chrono>
#include <csignal>
#include <iostream>
#include <thread>
#include <iomanip>

static std::atomic<bool> g_running{true};
// ─── Business logic lives here ───────────────────────────────────────────────
using namespace someip::gen::datatypeexample;

class MyDataTypeServer : public DataTypeExampleServiceStub {
public:
    MyDataTypeServer() : DataTypeExampleServiceStub("HelloWorldServer") {}

    // ── Handler: add ─────────────────────────────────────────────────────────
    //
    // The framework calls this on a vsomeip worker thread.
    // ctx->reply() can be called from *any* thread — even a thread pool.
    //
    void onDataMethodRequest(
        const dataRequest& request,
        std::shared_ptr<CallbackHandler<dataResponse>> ctx) override
    {
        std::cout << "[Server] Received Data \n"  <<
        "double: " << request.var_double() << "\n" <<
        "float: " << request.var_float() << "\n" <<
        "bool: " << std::boolalpha << request.var_bool() << " \n" <<
        "byte: ";
            for (unsigned char c : request.var_bytes()) {
                std::cout << std::hex << std::setw(2) << std::setfill('0')
                << static_cast<int>(c) << " ";
            }
        std::cout << std::dec <<
        "\nstring: " << request.var_string() << " \n" <<
        "uint32: " << request.var_uint32() << " \n" <<
        "sint32: " << request.var_sfixed32() << " \n" <<
        "fixed32: " << request.var_fixed32() << " \n" <<
        "sfixed32: " << request.var_sfixed32() << std::endl;

        dataResponse response;
        response.set_result(true);
        std::thread([ctx, response]() mutable {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            ctx->reply(response);
        }).detach();
        //g_running = false;

    }

    void onVectorMethodRequest(const vectorRequest& request,
        std::shared_ptr<CallbackHandler<vectorResponse>> ctx) override
    {
        std::cout << "[Server] Received vector" << std::endl;
        for(int i = 0; i < request.rep_double_size(); i++){
            std::cout << "double[" << i << "] :" << request.rep_double(i) << std::endl;
        }

        for(int i = 0; i < request.rep_bool_size(); i++){
            std::cout << "bool[" << i << "] :" << request.rep_bool(i) << std::endl;
        }

        for(int i = 0; i < request.rep_string_size(); i++){
            std::cout << "string[" << i << "] :" << request.rep_string(i) << std::endl;
        }

        for(int i = 0; i < request.rep_uint32_size(); i++){
            std::cout << "uint32[" << i << "] :" << request.rep_uint32(i) << std::endl;
        }

        for(int i = 0; i < request.rep_byte_size(); i++){
            std::cout << "byte" << i << std::endl;
            for (unsigned char c : request.rep_byte(i)) {
                std::cout << "byte[" << std::hex << std::setw(2) << std::setfill('0')
                << static_cast<int>(c) << "]" << std::endl;
            }
        }
        g_running = false;

    }

    void onSetTraceRequest(
        const logConfiguration& request,
        std::shared_ptr<CallbackHandler<logConfiguration>> ctx) {}

    void onGetSoftwareVersionRequest(
        std::shared_ptr<CallbackHandler<softwareVersion>> ctx) {}

    void onGetItcsRequest(
        std::shared_ptr<CallbackHandler<itcList>> ctx) {}

    void onSetSystemProfileUpdateRequest(
        const systemState& request,
        std::shared_ptr<CallbackHandler<systemState>> ctx) {}

    void onGetTraceRequest(
        std::shared_ptr<CallbackHandler<someip::gen::datatypeexample::logConfiguration>> ctx) {}


private:

    void _publish_status(){
    }
};

// ─── main ────────────────────────────────────────────────────────────────────

int main() {
    std::signal(SIGINT,  [](int){ g_running = false; });
    std::signal(SIGTERM, [](int){ g_running = false; });

    MyDataTypeServer server;

    server.start();

    std::cout << "Data Type Example server running\n";

    while (g_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    std::cout << "Data Type Example server stopping\n";
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    server.stop();
    return 0;
}