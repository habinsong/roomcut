/*
 * DriverSender.hpp — who sent a message to the engine's service port.
 *
 * The service is visible to every process on the Mac, and a HELLO hands the
 * sender the audio ring: any process could take it over, play its own audio
 * through the engine and silence the real driver (which would not notice, as
 * its heartbeats keep being answered). The kernel stamps each message with the
 * sender's audit token; only the driver's host (_coreaudiod) or root counts.
 */
#ifndef ROOMCUT_DRIVER_SENDER_HPP
#define ROOMCUT_DRIVER_SENDER_HPP

#include <bsm/libbsm.h>
#include <mach/mach.h>
#include <pwd.h>
#include <sys/types.h>

namespace roomcut {

// Receive options that make the kernel append the audit trailer.
constexpr mach_msg_option_t kReceiveSenderTrailer =
    MACH_RCV_TRAILER_TYPE(MACH_MSG_TRAILER_FORMAT_0) | MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT);

// The sender's effective uid from a message received with the options above.
inline bool senderEuid(const mach_msg_header_t& header, uid_t& euid) {
    const mach_msg_size_t body = (header.msgh_size + sizeof(natural_t) - 1) & ~(sizeof(natural_t) - 1);
    const auto* trailer = reinterpret_cast<const mach_msg_audit_trailer_t*>(
        reinterpret_cast<const char*>(&header) + body);
    if (trailer->msgh_trailer_type != MACH_MSG_TRAILER_FORMAT_0 ||
        trailer->msgh_trailer_size < sizeof(mach_msg_audit_trailer_t)) return false;
    euid = audit_token_to_euid(trailer->msgh_audit);
    return true;
}

// The account coreaudiod and its driver hosts run as.
inline uid_t coreAudioUID() {
    const passwd* entry = getpwnam("_coreaudiod");
    return entry != nullptr ? entry->pw_uid : 202;
}

inline bool isDriverHost(uid_t euid, uid_t coreAudio) { return euid == 0 || euid == coreAudio; }

} // namespace roomcut
#endif
