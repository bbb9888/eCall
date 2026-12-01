#include "proxy/ECallServiceProxy.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cerrno>
#include <climits>
#include <condition_variable>
#include <cstddef>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>

namespace api = bosch::nad::ecall;

namespace {

volatile std::sig_atomic_t g_stopRequested = 0;
std::mutex g_outputMutex;

void handleSignal(int) {
    g_stopRequested = 1;
}

void printLine(const std::string& line) {
    std::lock_guard<std::mutex> lock(g_outputMutex);
    std::cout << line << std::endl;
}

void printError(const std::string& line) {
    std::lock_guard<std::mutex> lock(g_outputMutex);
    std::cerr << line << std::endl;
}

const char* returnStatusName(api::ReturnStatus status) {
    switch (status) {
    case api::ReturnStatus::Ok:
        return "Ok";
    case api::ReturnStatus::SerializeRequestFailed:
        return "SerializeRequestFailed";
    case api::ReturnStatus::DeserializeResponseFailed:
        return "DeserializeResponseFailed";
    case api::ReturnStatus::ResponseTimeout:
        return "ResponseTimeout";
    case api::ReturnStatus::ServiceNotAvailable:
        return "ServiceNotAvailable";
    case api::ReturnStatus::InternalError:
        return "InternalError";
    case api::ReturnStatus::PayloadTooLarge:
        return "PayloadTooLarge";
    default:
        return "Unknown";
    }
}

bool isTerminal(api::ECallState state) {
    return state == api::ECALL_STATE_COMPLETED ||
           state == api::ECALL_STATE_FAILED ||
           state == api::ECALL_STATE_CANCELLED;
}

void printCommand(const char* source, const api::CommandResponse& command) {
    std::ostringstream line;
    line << '[' << source << "] result="
         << api::ECallCommandResultCode_Name(command.result())
         << " operation_id=" << command.operation_id()
         << " platform_code=" << command.platform_code();
    if (!command.message().empty()) {
        line << " message=\"" << command.message() << '"';
    }
    printLine(line.str());
}

void printStatus(const char* source, const api::ECallStatus& status) {
    std::ostringstream line;
    line << '[' << source << "] operation_id=" << status.operation_id()
         << " client_request_id=" << status.client_request_id()
         << " call_type=" << api::ECallCallType_Name(status.call_type())
         << " state=" << api::ECallState_Name(status.state())
         << " call_id=" << status.call_id()
         << " msd=" << api::ECallMsdTransferState_Name(status.msd_state())
         << " voice=" << api::ECallVoiceCallState_Name(status.voice_state())
         << " platform_code=" << status.last_platform_code();
    if (!status.detail().empty()) {
        line << " detail=\"" << status.detail() << '"';
    }
    printLine(line.str());
}

struct Options {
    enum class Mode {
        Dial,
        StatusCurrent,
        CancelCurrent
    };

    Mode mode{Mode::Dial};
    std::string testNumber;
    std::string vin;
    api::ECallPropulsionType propulsion{api::ECALL_PROPULSION_TYPE_UNSPECIFIED};
    bool acquireGnss{true};
    bool requireIms{false};
    bool confirmed{false};
    bool confirmCancel{false};
    int maxDurationSeconds{180};
};

void printUsage(const char* program) {
    std::cout
        << "Usage:\n"
        << "  " << program << " --test-number <approved-number> --vin <17-char-vin>\\\n"
        << "      --propulsion <type> --confirm-test-call [options]\n\n"
        << "  " << program << " --status-current\n"
        << "  " << program << " --cancel-current --confirm-cancel\n\n"
        << "Required:\n"
        << "  --test-number <number>     Approved non-emergency eCall test endpoint\n"
        << "  --vin <vin>                17-character test VIN (I, O and Q are invalid)\n"
        << "  --propulsion <type>        gasoline, diesel, naturalgas, propane, electric,\n"
        << "                             hydrogen, other or hybrid\n"
        << "  --confirm-test-call        Confirm that a real TEST call may be placed\n\n"
        << "Options:\n"
        << "  --no-gnss                  Do not acquire a fresh GNSS position\n"
        << "  --require-ims              Fail unless IMS service is available\n"
        << "  --max-duration <seconds>   Auto-cancel after 10..3600 seconds (default 180)\n"
        << "  --status-current           Query this client's latest operation; never dial\n"
        << "  --cancel-current           Cancel this client's active TEST operation\n"
        << "  --confirm-cancel           Required with --cancel-current; operation ID is\n"
        << "                             also confirmed interactively\n"
        << "  --help                     Show this help\n\n"
        << "This tool only sends ECALL_CALL_TYPE_TEST. Public emergency numbers are\n"
        << "rejected. It never enables emergency eCall.\n";
}

std::optional<api::ECallPropulsionType> parsePropulsion(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    if (value == "gasoline") return api::ECALL_PROPULSION_TYPE_GASOLINE;
    if (value == "diesel") return api::ECALL_PROPULSION_TYPE_DIESEL;
    if (value == "naturalgas") return api::ECALL_PROPULSION_TYPE_NATURAL_GAS;
    if (value == "propane") return api::ECALL_PROPULSION_TYPE_PROPANE;
    if (value == "electric") return api::ECALL_PROPULSION_TYPE_ELECTRIC;
    if (value == "hydrogen") return api::ECALL_PROPULSION_TYPE_HYDROGEN;
    if (value == "other") return api::ECALL_PROPULSION_TYPE_OTHER;
    if (value == "hybrid") return api::ECALL_PROPULSION_TYPE_HYBRID;
    return std::nullopt;
}

bool parseDuration(const std::string& text, int* value) {
    if (value == nullptr || text.empty()) {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const long parsed = std::strtol(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || *end != '\0' ||
        parsed < 10 || parsed > 3600 || parsed > INT_MAX) {
        return false;
    }
    *value = static_cast<int>(parsed);
    return true;
}

bool validateVin(std::string* vin) {
    if (vin == nullptr || vin->size() != 17) {
        return false;
    }
    const std::string allowed = "0123456789ABCDEFGHJKLMNPRSTUVWXYZ";
    std::transform(vin->begin(), vin->end(), vin->begin(), [](unsigned char ch) {
        return static_cast<char>(std::toupper(ch));
    });
    return std::all_of(vin->begin(), vin->end(), [&allowed](char ch) {
        return allowed.find(ch) != std::string::npos;
    });
}

bool validateTestNumber(const std::string& number, std::string* reason) {
    if (number.empty() || number.size() >= 64) {
        if (reason != nullptr) *reason = "number must contain 1..63 characters";
        return false;
    }

    std::size_t firstDigit = 0;
    if (number.front() == '+') {
        firstDigit = 1;
    }
    if (firstDigit == number.size() ||
        !std::all_of(number.begin() + static_cast<std::ptrdiff_t>(firstDigit),
                     number.end(), [](unsigned char ch) { return std::isdigit(ch) != 0; })) {
        if (reason != nullptr) {
            *reason = "only digits, with an optional leading '+', are allowed";
        }
        return false;
    }

    const std::string digits = number.substr(firstDigit);
    static constexpr std::array<const char*, 17> publicEmergencyNumbers{
        "000", "08", "100", "101", "102", "110", "111", "112", "113",
        "115", "118", "119", "120", "122", "911", "995", "999"
    };
    if (std::find(publicEmergencyNumbers.begin(), publicEmergencyNumbers.end(), digits) !=
        publicEmergencyNumbers.end()) {
        if (reason != nullptr) *reason = "public emergency numbers are blocked";
        return false;
    }
    return true;
}

bool parseOptions(int argc, char** argv, Options* options) {
    if (options == nullptr) {
        return false;
    }
    bool statusCurrent = false;
    bool cancelCurrent = false;
    bool sawDialOption = false;

    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--help") {
            printUsage(argv[0]);
            std::exit(0);
        }
        if (argument == "--no-gnss") {
            sawDialOption = true;
            options->acquireGnss = false;
            continue;
        }
        if (argument == "--require-ims") {
            sawDialOption = true;
            options->requireIms = true;
            continue;
        }
        if (argument == "--confirm-test-call") {
            sawDialOption = true;
            options->confirmed = true;
            continue;
        }
        if (argument == "--status-current") {
            statusCurrent = true;
            continue;
        }
        if (argument == "--cancel-current") {
            cancelCurrent = true;
            continue;
        }
        if (argument == "--confirm-cancel") {
            options->confirmCancel = true;
            continue;
        }
        if (i + 1 >= argc) {
            printError("Missing value for " + argument);
            return false;
        }
        const std::string value = argv[++i];
        if (argument == "--test-number") {
            sawDialOption = true;
            options->testNumber = value;
        } else if (argument == "--vin") {
            sawDialOption = true;
            options->vin = value;
        } else if (argument == "--propulsion") {
            sawDialOption = true;
            const auto propulsion = parsePropulsion(value);
            if (!propulsion.has_value()) {
                printError("Invalid propulsion value: " + value);
                return false;
            }
            options->propulsion = *propulsion;
        } else if (argument == "--max-duration") {
            sawDialOption = true;
            if (!parseDuration(value, &options->maxDurationSeconds)) {
                printError("--max-duration must be between 10 and 3600 seconds");
                return false;
            }
        } else {
            printError("Unknown argument: " + argument);
            return false;
        }
    }

    if (statusCurrent && cancelCurrent) {
        printError("--status-current and --cancel-current are mutually exclusive");
        return false;
    }
    if (statusCurrent || cancelCurrent) {
        if (sawDialOption) {
            printError("Dial options cannot be combined with recovery commands");
            return false;
        }
        if (statusCurrent && options->confirmCancel) {
            printError("--confirm-cancel is only valid with --cancel-current");
            return false;
        }
        if (cancelCurrent && !options->confirmCancel) {
            printError("Refusing to cancel without --confirm-cancel");
            return false;
        }
        options->mode = statusCurrent ? Options::Mode::StatusCurrent
                                      : Options::Mode::CancelCurrent;
        return true;
    }

    if (options->confirmCancel) {
        printError("--confirm-cancel is only valid with --cancel-current");
        return false;
    }

    if (!options->confirmed) {
        printError("Refusing to dial without --confirm-test-call");
        return false;
    }
    std::string numberReason;
    if (!validateTestNumber(options->testNumber, &numberReason)) {
        printError("Invalid or unsafe --test-number: " + numberReason);
        return false;
    }
    if (!validateVin(&options->vin)) {
        printError("--vin must contain 17 valid VIN characters (I, O and Q are invalid)");
        return false;
    }
    if (options->propulsion == api::ECALL_PROPULSION_TYPE_UNSPECIFIED) {
        printError("--propulsion is required");
        return false;
    }
    return true;
}

class ManualTestClient final : public api::ECallServiceProxy {
public:
    ManualTestClient() : api::ECallServiceProxy("ECallManualTestClient") {}

    bool waitForService(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(stateMutex_);
        return stateChanged_.wait_for(lock, timeout, [this] { return serviceAvailable_; });
    }

    bool waitForStartResponse(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(stateMutex_);
        return stateChanged_.wait_for(lock, timeout, [this] { return startResponseReceived_; });
    }

    void prepareForStartAttempt() {
        std::lock_guard<std::mutex> lock(stateMutex_);
        startResponseReceived_ = false;
        startTransportStatus_ = api::ReturnStatus::InternalError;
        startResponse_.Clear();
    }

    bool waitForCancelResponse(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(stateMutex_);
        return stateChanged_.wait_for(lock, timeout, [this] { return cancelResponseReceived_; });
    }

    void prepareForCancelAttempt() {
        std::lock_guard<std::mutex> lock(stateMutex_);
        cancelResponseReceived_ = false;
        cancelTransportStatus_ = api::ReturnStatus::InternalError;
        cancelResponse_.Clear();
    }

    api::ReturnStatus startTransportStatus() const {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return startTransportStatus_;
    }

    api::StartECallResponse startResponse() const {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return startResponse_;
    }

    api::ReturnStatus cancelTransportStatus() const {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return cancelTransportStatus_;
    }

    api::CommandResponse cancelResponse() const {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return cancelResponse_;
    }

    void onStartECallResponse(api::ReturnStatus status,
                              const api::StartECallResponse& response) override {
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            startTransportStatus_ = status;
            startResponse_ = response;
            startResponseReceived_ = true;
        }
        if (status == api::ReturnStatus::Ok) {
            printCommand("start-response", response.command());
            std::ostringstream line;
            line << "[start-response] state=" << api::ECallState_Name(response.state());
            printLine(line.str());
        } else {
            printError(std::string("[start-response] transport=") + returnStatusName(status));
        }
        stateChanged_.notify_all();
    }

    void onCancelECallResponse(api::ReturnStatus status,
                               const api::CommandResponse& response) override {
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            cancelTransportStatus_ = status;
            cancelResponse_ = response;
            cancelResponseReceived_ = true;
        }
        if (status == api::ReturnStatus::Ok) {
            printCommand("cancel-response", response);
        } else {
            printError(std::string("[cancel-response] transport=") + returnStatusName(status));
        }
        stateChanged_.notify_all();
    }

    void onUpdateVehicleDataResponse(api::ReturnStatus status,
                                     const api::CommandResponse& response) override {
        if (status == api::ReturnStatus::Ok) {
            printCommand("vehicle-update-response", response);
        } else {
            printError(std::string("[vehicle-update-response] transport=") +
                       returnStatusName(status));
        }
    }

    void onECallStateChanged(const api::ECallStateChangedEvent& event) override {
        printStatus("state-event", event.status());
    }

    void onMsdTransferStatus(const api::MsdTransferStatusEvent& event) override {
        std::ostringstream line;
        line << "[msd-event] operation_id=" << event.operation_id()
             << " call_id=" << event.call_id()
             << " state=" << api::ECallMsdTransferState_Name(event.state())
             << " platform_status=" << event.platform_status();
        printLine(line.str());
    }

    void onVoiceCallChanged(const api::VoiceCallChangedEvent& event) override {
        std::ostringstream line;
        line << "[voice-event] operation_id=" << event.operation_id()
             << " call_id=" << event.call_id()
             << " state=" << api::ECallVoiceCallState_Name(event.state())
             << " end_reason=" << event.end_reason()
             << " sip_code=" << event.sip_code();
        printLine(line.str());
    }

    void onFaultOccurred(const api::FaultOccurredEvent& event) override {
        std::ostringstream line;
        line << "[fault-event] operation_id=" << event.operation_id()
             << " source=\"" << event.source() << '"'
             << " platform_code=" << event.platform_code()
             << " fatal=" << (event.fatal() ? "true" : "false")
             << " message=\"" << event.message() << '"';
        printError(line.str());
    }

    void onServiceAvailable(vsomeip::service_t service, bool available) override {
        if (service != api::SERVICE_ID_0x0055) {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            serviceAvailable_ = available;
        }
        printLine(std::string("[service] 0x0055/0x5678 ") +
                  (available ? "available" : "unavailable"));
        stateChanged_.notify_all();
    }

private:
    mutable std::mutex stateMutex_;
    std::condition_variable stateChanged_;
    bool serviceAvailable_{false};
    bool startResponseReceived_{false};
    bool cancelResponseReceived_{false};
    api::ReturnStatus startTransportStatus_{api::ReturnStatus::InternalError};
    api::StartECallResponse startResponse_;
    api::ReturnStatus cancelTransportStatus_{api::ReturnStatus::InternalError};
    api::CommandResponse cancelResponse_;
};

std::uint64_t makeRequestId() {
    const auto wallClock = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const auto steadyClock = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto requestId = static_cast<std::uint64_t>(wallClock) ^
                           static_cast<std::uint64_t>(steadyClock);
    return requestId == 0 ? 1 : requestId;
}

void waitInterruptibly(std::chrono::milliseconds duration) {
    const auto deadline = std::chrono::steady_clock::now() + duration;
    while (g_stopRequested == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

enum class QueryResult {
    Ok,
    NotFound,
    Error
};

QueryResult queryStatus(ManualTestClient& client,
                        std::uint64_t operationId,
                        api::ECallStatus* status,
                        const char* source,
                        bool printSuccessfulStatus = true) {
    api::GetECallStatusRequest request;
    api::GetECallStatusResponse response;
    request.set_operation_id(operationId);
    const auto transport = client.getECallStatus(
        request, response, std::chrono::seconds(3));
    if (transport != api::ReturnStatus::Ok) {
        printError(std::string("[") + source + "] transport=" +
                   returnStatusName(transport));
        return QueryResult::Error;
    }
    if (response.command().result() ==
        api::ECALL_COMMAND_RESULT_CODE_NOT_FOUND) {
        printCommand(source, response.command());
        return QueryResult::NotFound;
    }
    if (response.command().result() != api::ECALL_COMMAND_RESULT_CODE_OK) {
        printCommand(source, response.command());
        return QueryResult::Error;
    }
    if (response.status().operation_id() == 0 ||
        (operationId != 0 && response.status().operation_id() != operationId)) {
        printError(std::string("[") + source +
                   "] server returned an inconsistent operation_id");
        return QueryResult::Error;
    }
    if (status != nullptr) {
        *status = response.status();
    }
    if (printSuccessfulStatus) {
        printStatus(source, response.status());
    }
    return QueryResult::Ok;
}

bool sendCancel(ManualTestClient& client, std::uint64_t operationId) {
    api::CancelECallRequest request;
    request.set_operation_id(operationId);

    for (int attempt = 1; attempt <= 2; ++attempt) {
        client.prepareForCancelAttempt();
        const auto dispatch = client.cancelECall(request, std::chrono::seconds(5));
        if (dispatch != api::ReturnStatus::Ok) {
            printError(std::string("Could not dispatch cancelECall: ") +
                       returnStatusName(dispatch));
        } else if (!client.waitForCancelResponse(std::chrono::seconds(6))) {
            printError("No cancelECall response was received");
        } else if (client.cancelTransportStatus() == api::ReturnStatus::Ok) {
            const auto result = client.cancelResponse().result();
            return result == api::ECALL_COMMAND_RESULT_CODE_OK ||
                   result == api::ECALL_COMMAND_RESULT_CODE_ACCEPTED;
        }

        if (attempt < 2) {
            printLine("Retrying the same cancelECall operation once.");
        }
    }
    return false;
}

api::ECallState waitForTerminalState(ManualTestClient& client,
                                     std::uint64_t operationId,
                                     api::ECallState initialState,
                                     std::chrono::seconds timeout,
                                     const char* source) {
    api::ECallState state = initialState;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!isTerminal(state) && std::chrono::steady_clock::now() < deadline) {
        api::ECallStatus status;
        if (queryStatus(client, operationId, &status, source) == QueryResult::Ok) {
            state = status.state();
        }
        if (!isTerminal(state)) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }
    return state;
}

bool isRecoverableTestOperation(const api::ECallStatus& status,
                                std::uint64_t expectedRequestId = 0) {
    return status.operation_id() != 0 &&
           status.call_type() == api::ECALL_CALL_TYPE_TEST &&
           (expectedRequestId == 0 ||
            status.client_request_id() == expectedRequestId);
}

} // namespace

int main(int argc, char** argv) {
    Options options;
    if (!parseOptions(argc, argv, &options)) {
        printUsage(argv[0]);
        return 2;
    }

    if (options.mode == Options::Mode::Dial) {
        std::cout << "\nWARNING: this will place a real TEST eCall through the NAD.\n"
                  << "Destination: " << options.testNumber << "\n"
                  << "VIN:         " << options.vin << "\n"
                  << "Type the exact destination number again to continue: "
                  << std::flush;
        std::string typedNumber;
        if (!std::getline(std::cin, typedNumber) ||
            typedNumber != options.testNumber) {
            printError("Confirmation did not match. No request was sent.");
            return 3;
        }
    }

    if (std::signal(SIGINT, handleSignal) == SIG_ERR ||
        std::signal(SIGTERM, handleSignal) == SIG_ERR) {
        printError("Failed to install signal handlers");
        return 4;
    }

    ManualTestClient client;
    if (!client.start(api::SERVICE_ID_0x0055)) {
        printError("Failed to start ECallManualTestClient");
        return 5;
    }
    if (!client.waitForService(std::chrono::seconds(15))) {
        printError("Service 0x0055/0x5678 was not available within 15 seconds");
        client.stop();
        return 6;
    }
    if (options.mode == Options::Mode::Dial &&
        !client.waitForEvents(api::SERVICE_ID_0x0055, std::chrono::seconds(10))) {
        printError("Service found, but event-group subscription was not acknowledged");
        client.stop();
        return 6;
    }

    if (options.mode != Options::Mode::Dial) {
        api::ECallStatus currentStatus;
        const auto query = queryStatus(
            client, 0, &currentStatus, "current-status");
        if (query != QueryResult::Ok) {
            client.stop();
            return query == QueryResult::NotFound ? 7 : 8;
        }

        if (options.mode == Options::Mode::StatusCurrent) {
            client.stop();
            return 0;
        }

        if (!isRecoverableTestOperation(currentStatus)) {
            printError("Refusing to cancel: current operation is not identified as TEST");
            client.stop();
            return 9;
        }
        if (isTerminal(currentStatus.state())) {
            printLine("Current TEST operation is already terminal; no cancel was sent.");
            client.stop();
            return 0;
        }

        std::cout << "Type operation_id " << currentStatus.operation_id()
                  << " to cancel this TEST operation: " << std::flush;
        std::string typedOperationId;
        if (!std::getline(std::cin, typedOperationId) ||
            typedOperationId != std::to_string(currentStatus.operation_id())) {
            printError("Confirmation did not match. No cancel request was sent.");
            client.stop();
            return 10;
        }

        const bool cancelAcknowledged =
            sendCancel(client, currentStatus.operation_id());
        if (!cancelAcknowledged) {
            printError("Cancel acknowledgement was not received; checking server state.");
        }
        const auto finalState = waitForTerminalState(
            client,
            currentStatus.operation_id(),
            currentStatus.state(),
            std::chrono::seconds(65),
            "cancel-status");
        client.stop();
        printLine(std::string("Recovery cancel finished with state=") +
                  api::ECallState_Name(finalState));
        if (finalState == api::ECALL_STATE_CANCELLED ||
            finalState == api::ECALL_STATE_COMPLETED) {
            return 0;
        }
        return finalState == api::ECALL_STATE_FAILED ? 11 : 12;
    }

    if (g_stopRequested != 0) {
        printError("Interrupted before the start request was sent");
        client.stop();
        return 130;
    }

    api::StartECallRequest request;
    const std::uint64_t requestId = makeRequestId();
    request.set_client_request_id(requestId);
    request.set_call_type(api::ECALL_CALL_TYPE_TEST);
    request.set_activation_type(api::ECALL_ACTIVATION_TYPE_MANUAL);
    request.set_test_number(options.testNumber);
    request.set_acquire_gnss(options.acquireGnss);
    request.set_require_ims(options.requireIms);
    request.mutable_vehicle_data()->set_vin(options.vin);
    request.mutable_vehicle_data()->set_propulsion(options.propulsion);

    printLine("Sending TEST startECall request. Press Ctrl+C to request cancellation.");
    api::StartECallResponse startResponse;
    bool receivedStartResponse = false;
    for (int attempt = 1; attempt <= 3 && g_stopRequested == 0; ++attempt) {
        client.prepareForStartAttempt();
        const auto dispatch = client.startECall(request, std::chrono::seconds(5));
        if (dispatch != api::ReturnStatus::Ok) {
            printError(std::string("Could not dispatch startECall: ") +
                       returnStatusName(dispatch));
        } else if (!client.waitForStartResponse(std::chrono::seconds(6))) {
            printError("No startECall response was received");
        } else if (client.startTransportStatus() == api::ReturnStatus::Ok) {
            startResponse = client.startResponse();
            receivedStartResponse = true;
            break;
        }

        if (attempt < 3 && g_stopRequested == 0) {
            printLine("Retrying startECall with the same client_request_id; "
                      "the server must not start a second operation.");
            waitInterruptibly(std::chrono::milliseconds(500));
        }
    }

    std::uint64_t operationId = 0;
    api::ECallState finalState = api::ECALL_STATE_UNSPECIFIED;
    if (receivedStartResponse) {
        const auto result = startResponse.command().result();
        if ((result != api::ECALL_COMMAND_RESULT_CODE_ACCEPTED &&
             result != api::ECALL_COMMAND_RESULT_CODE_OK) ||
            startResponse.command().operation_id() == 0) {
            printError("The server rejected the TEST eCall request; no new call "
                       "will be monitored. Use --status-current to inspect any "
                       "earlier operation.");
            client.stop();
            return 9;
        }
        operationId = startResponse.command().operation_id();
        finalState = startResponse.state();
    } else {
        printError("All startECall response attempts failed; querying current "
                   "state before deciding whether the request was accepted.");
        api::ECallStatus recoveredStatus;
        if (queryStatus(client, 0, &recoveredStatus, "start-recovery") !=
                QueryResult::Ok ||
            !isRecoverableTestOperation(recoveredStatus, requestId)) {
            printError("The server did not report a matching TEST operation. "
                       "No automatic cancel was sent; the server TEST watchdog "
                       "remains the final safety limit.");
            client.stop();
            return 8;
        }
        operationId = recoveredStatus.operation_id();
        finalState = recoveredStatus.state();
        printLine("Recovered the accepted operation by client_request_id; "
                  "monitoring continues without starting another call.");
    }

    const auto monitorDeadline = std::chrono::steady_clock::now() +
        std::chrono::seconds(options.maxDurationSeconds);
    std::string lastStatusFingerprint;
    bool identityMismatch = false;

    while (g_stopRequested == 0 &&
           !isTerminal(finalState) &&
           std::chrono::steady_clock::now() < monitorDeadline) {
        api::ECallStatus status;
        if (queryStatus(client, operationId, &status, "status-poll", false) ==
            QueryResult::Ok) {
            if (!isRecoverableTestOperation(status, requestId)) {
                printError("[status-poll] operation identity or call type mismatch; "
                           "refusing automatic control of this operation");
                identityMismatch = true;
                break;
            }
            std::ostringstream fingerprint;
            fingerprint << status.state() << ':' << status.call_id() << ':'
                        << status.msd_state() << ':' << status.voice_state() << ':'
                        << status.last_platform_code() << ':' << status.detail();
            if (fingerprint.str() != lastStatusFingerprint) {
                printStatus("status-poll", status);
                lastStatusFingerprint = fingerprint.str();
            }
            finalState = status.state();
        }
        if (!isTerminal(finalState)) {
            waitInterruptibly(std::chrono::seconds(1));
        }
    }

    const bool durationExpired = std::chrono::steady_clock::now() >= monitorDeadline;
    if (!identityMismatch && !isTerminal(finalState) &&
        (g_stopRequested != 0 || durationExpired)) {
        printLine(g_stopRequested != 0
                      ? "Interrupt received; sending cancelECall."
                      : "Maximum test duration reached; sending cancelECall.");
        if (!sendCancel(client, operationId)) {
            printError("Cancel acknowledgement was not received; checking server state.");
        }
        finalState = waitForTerminalState(client,
                                          operationId,
                                          finalState,
                                          std::chrono::seconds(65),
                                          "cancel-status");
    }

    client.stop();
    printLine(std::string("Manual TEST eCall finished with state=") +
              api::ECallState_Name(finalState));

    if (finalState == api::ECALL_STATE_COMPLETED) return 0;
    if (finalState == api::ECALL_STATE_CANCELLED) return g_stopRequested != 0 ? 130 : 10;
    if (finalState == api::ECALL_STATE_FAILED) return 11;
    if (identityMismatch) return 13;
    return 12;
}
