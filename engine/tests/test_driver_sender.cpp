/* The engine's HELLO sender check against real Mach messages from this process. */
#include "DriverSender.hpp"

#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <unistd.h>

using namespace roomcut;

static int failures = 0;
#define CHECK(condition, message) do { if (!(condition)) { \
    std::fprintf(stderr, "FAIL: %s (%d)\n", message, __LINE__); ++failures; } } while (0)

namespace {

struct Message {
    mach_msg_header_t header;
    uint32_t payload[3];
};
struct Received {
    Message body;
    mach_msg_audit_trailer_t trailer;
};

// Send `payloadWords` words to `port` and receive them back with `options`.
bool roundTrip(mach_port_t port, uint32_t payloadWords, mach_msg_option_t options, Received& out) {
    Message message{};
    message.header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND, 0);
    message.header.msgh_size = static_cast<mach_msg_size_t>(sizeof(mach_msg_header_t) + payloadWords * 4);
    message.header.msgh_remote_port = port;
    message.header.msgh_id = 77;
    if (mach_msg(&message.header, MACH_SEND_MSG, message.header.msgh_size, 0, MACH_PORT_NULL,
                 MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL) != KERN_SUCCESS) return false;
    std::memset(&out, 0, sizeof(out));
    return mach_msg(&out.body.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT | options, 0, sizeof(out),
                    port, 1000, MACH_PORT_NULL) == KERN_SUCCESS;
}

} // namespace

int main() {
    mach_port_t port = MACH_PORT_NULL;
    CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port) == KERN_SUCCESS, "port");

    Received received{};
    for (const uint32_t words : {0u, 1u, 3u}) {
        CHECK(roundTrip(port, words, kReceiveSenderTrailer, received), "round trip");
        uid_t euid = 12345;
        CHECK(senderEuid(received.body.header, euid) && euid == geteuid(), "the sender is this process");
    }

    CHECK(roundTrip(port, 1, 0, received), "round trip without the trailer option");
    uid_t euid = 0;
    CHECK(!senderEuid(received.body.header, euid), "no audit trailer means no identity");

    CHECK(coreAudioUID() == 202, "_coreaudiod");
    CHECK(isDriverHost(202, 202) && isDriverHost(0, 202), "driver host and root");
    CHECK(!isDriverHost(501, 202), "an ordinary user is not");

    mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1);
    if (failures) {
        std::fprintf(stderr, "driver_sender test: %d FAILURE(S)\n", failures);
        return 1;
    }
    std::printf("driver_sender test: ALL PASSED\n");
    return 0;
}
