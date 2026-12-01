#include "ECallSomeIpService.hpp"

#include <chrono>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <thread>

namespace {

volatile std::sig_atomic_t g_running = 1;

constexpr std::uint32_t kDefaultTestCallMaxDurationSeconds = 180U;
constexpr std::uint32_t kDefaultHangupConfirmationTimeoutSeconds = 15U;
constexpr std::uint32_t kMinTestCallMaxDurationSeconds = 10U;
constexpr std::uint32_t kMaxTestCallMaxDurationSeconds = 3600U;
constexpr std::uint32_t kMinHangupConfirmationTimeoutSeconds = 1U;
constexpr std::uint32_t kMaxHangupConfirmationTimeoutSeconds = 60U;

void handleSignal(int) {
    g_running = 0;
}

void printUsage(const char* program) {
    std::cout
        << "Usage: " << program
        << " --approved-test-number <number> [options]\n"
        << "Options:\n"
        << "  --test-max-duration <10..3600>       Default: 180 seconds\n"
        << "  --hangup-confirmation-timeout <1..60> Default: 15 seconds\n"
        << "  --allow-emergency                     Disabled by default\n"
        << "\n"
        << "ECALL_APPROVED_TEST_NUMBER may supply the approved TEST number.\n"
        << "The server rejects every other TEST number.\n";
}

bool parseUnsigned(const char* text,
                   std::uint32_t minimum,
                   std::uint32_t maximum,
                   std::uint32_t* value) {
    char* end = nullptr;
    unsigned long parsed;

    if (text == nullptr || text[0] == '\0' || value == nullptr) {
        return false;
    }
    errno = 0;
    parsed = std::strtoul(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' ||
        parsed > std::numeric_limits<std::uint32_t>::max() ||
        parsed < minimum || parsed > maximum) {
        return false;
    }
    *value = static_cast<std::uint32_t>(parsed);
    return true;
}

bool isPublicEmergencyNumber(const std::string& number) {
    static const char* const blocked[] = {
        "000", "08", "100", "101", "102", "110", "111", "112",
        "113", "115", "118", "119", "120", "122", "911", "995",
        "999"
    };
    for (const char* value : blocked) {
        if (number == value) {
            return true;
        }
    }
    return false;
}

bool validApprovedTestNumber(const std::string& number) {
    if (number.empty() || number.size() >= ECALL_CORE_PHONE_BUFFER_SIZE ||
        isPublicEmergencyNumber(number)) {
        return false;
    }
    std::size_t index = number.front() == '+' ? 1U : 0U;
    if (index == number.size()) {
        return false;
    }
    for (; index < number.size(); ++index) {
        if (number[index] < '0' || number[index] > '9') {
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    bool allowEmergency = false;
    std::string approvedTestNumber;
    std::uint32_t testCallMaxDurationSeconds =
        kDefaultTestCallMaxDurationSeconds;
    std::uint32_t hangupConfirmationTimeoutSeconds =
        kDefaultHangupConfirmationTimeoutSeconds;

    if (const char* configuredNumber =
            std::getenv("ECALL_APPROVED_TEST_NUMBER")) {
        approvedTestNumber = configuredNumber;
    }

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--allow-emergency") == 0) {
            allowEmergency = true;
        } else if (std::strcmp(argv[i], "--approved-test-number") == 0 &&
                   i + 1 < argc) {
            approvedTestNumber = argv[++i];
        } else if (std::strcmp(argv[i], "--test-max-duration") == 0 &&
                   i + 1 < argc) {
            if (!parseUnsigned(argv[++i],
                               kMinTestCallMaxDurationSeconds,
                               kMaxTestCallMaxDurationSeconds,
                               &testCallMaxDurationSeconds)) {
                std::cerr << "Invalid --test-max-duration" << std::endl;
                return 2;
            }
        } else if (std::strcmp(argv[i], "--hangup-confirmation-timeout") == 0 &&
                   i + 1 < argc) {
            if (!parseUnsigned(argv[++i],
                               kMinHangupConfirmationTimeoutSeconds,
                               kMaxHangupConfirmationTimeoutSeconds,
                               &hangupConfirmationTimeoutSeconds)) {
                std::cerr << "Invalid --hangup-confirmation-timeout" << std::endl;
                return 2;
            }
        } else if (std::strcmp(argv[i], "--help") == 0) {
            printUsage(argv[0]);
            return 0;
        } else {
            printUsage(argv[0]);
            return 2;
        }
    }

    if (!validApprovedTestNumber(approvedTestNumber)) {
        std::cerr
            << "A non-emergency --approved-test-number is required; "
            << "only that exact TEST number will be accepted."
            << std::endl;
        return 2;
    }

    if (std::signal(SIGINT, handleSignal) == SIG_ERR ||
        std::signal(SIGTERM, handleSignal) == SIG_ERR) {
        std::cerr << "Failed to install signal handlers" << std::endl;
        return 1;
    }

    bosch::nad::ecall::ECallSomeIpService service(
        allowEmergency,
        approvedTestNumber,
        testCallMaxDurationSeconds,
        hangupConfirmationTimeoutSeconds);
    if (!service.initialiseCore()) {
        std::cerr << "Failed to initialise eCall core" << std::endl;
        return 1;
    }
    if (!service.start(bosch::nad::ecall::SERVICE_ID_0x0055)) {
        std::cerr << "Failed to start SOME/IP service 0x0055" << std::endl;
        service.shutdown();
        return 1;
    }

    std::cout << "Bosch eCall SOME/IP server started: service=0x0055 instance=0x5678"
              << " emergency=" << (allowEmergency ? "enabled" : "disabled")
              << " test-watchdog=" << testCallMaxDurationSeconds << "s"
              << std::endl;
    while (g_running != 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    service.shutdown();
    return 0;
}
