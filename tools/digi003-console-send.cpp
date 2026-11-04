// SPDX-License-Identifier: Apache-2.0
// Queues opaque bytes for the Digi 003 console port (selector 1019).
// Build/sign and probe procedure: Digi003 protocol README.
#include "../ASFWDriver/Audio/Wire/Digi003/Digi003ConsoleTransmit.hpp"
#include "../ASFWDriver/Audio/Wire/Digi003/Digi003SurfaceFeedback.hpp"
#include "../ASFWDriver/Audio/Wire/Digi003/Digi003SurfaceCommand.hpp"
#include <IOKit/IOKitLib.h>
#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <csignal>
#include <thread>

namespace D = ASFW::Audio::Digi003;
static volatile std::sig_atomic_t interrupted = 0;
static void Interrupt(int) { interrupted = 1; }

static bool ParseNumber(const char* text, uint32_t& value) {
    if (!text || !std::isdigit(static_cast<unsigned char>(*text))) return false;
    const bool hex = text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
    char* end{};
    errno = 0;
    const auto parsed = std::strtoul(text, &end, hex ? 16 : 10);
    if (errno || end == text || *end || parsed > UINT32_MAX) return false;
    value = static_cast<uint32_t>(parsed);
    return true;
}

template <size_t N>
static bool SetFeedback(const std::expected<std::array<uint8_t, N>, D::SurfaceFeedbackError>& message,
                        D::ConsoleTransmitRequestWithPort& request) {
    if (!message) {
        std::fprintf(stderr, "Invalid feedback field (error=%u); no data sent\n",
                     static_cast<unsigned>(message.error()));
        return false;
    }
    std::copy(message->begin(), message->end(), request.bytes.begin());
    request.length = N;
    return true;
}

struct Connection {
    io_connect_t value{};
    ~Connection() { if (value) IOServiceClose(value); }
};

static bool ParseHex(const char* text, D::ConsoleTransmitRequestWithPort& request) {
    const char* p = text;
    while (*p) {
        if (std::isspace(static_cast<unsigned char>(*p)) || *p == ',') { ++p; continue; }
        if (!std::isxdigit(static_cast<unsigned char>(p[0])) ||
            !std::isxdigit(static_cast<unsigned char>(p[1])) ||
            (p[2] && !std::isspace(static_cast<unsigned char>(p[2])) && p[2] != ',')) return false;
        if (request.length >= request.bytes.size()) return false;
        const char pair[3] = {p[0], p[1], 0};
        request.bytes[request.length++] = static_cast<uint8_t>(std::strtoul(pair, nullptr, 16));
        p += 2;
    }
    return request.length > 0;
}

int main(int argc, char** argv) {
    D::ConsoleTransmitRequestWithPort request{};
    request.version = D::kConsoleTransmitVersion;
    request.streamIndex = 0;
    bool action = false;
    bool feedback = false, dryRun = false, transmitFeedback = false;
    bool nativeDriver = false, allowMotor = false;
    uint32_t flashPulses{}, flashMilliseconds{};
    D::SurfaceCommandRequest command{};
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--dry-run")) dryRun = true;
        else if (!std::strcmp(argv[i], "--transmit-feedback")) transmitFeedback = true;
        else if (!std::strcmp(argv[i], "--native-driver")) nativeDriver = true;
        else if (!std::strcmp(argv[i], "--allow-motor")) allowMotor = true;
        else if (!std::strcmp(argv[i], "--flash") && !flashPulses && i + 2 < argc) {
            if (!ParseNumber(argv[i + 1], flashPulses) || !ParseNumber(argv[i + 2], flashMilliseconds) ||
                flashPulses < 1 || flashPulses > 20 || flashMilliseconds < 100 || flashMilliseconds > 2000) {
                std::fprintf(stderr, "--flash requires pulses 1..20 and phase duration 100..2000 ms\n");
                return 2;
            }
            nativeDriver = true;
            i += 2;
        }
        else if (!std::strcmp(argv[i], "--status")) action = true;
        else if (!std::strcmp(argv[i], "--clear")) { request.flags |= D::kConsoleTransmitFlagClear; action = true; }
        else if (!std::strcmp(argv[i], "--port") && i + 1 < argc) {
            const char* port = argv[++i];
            if (!std::strcmp(port, "1") || !std::strcmp(port, "port1")) {
                request.version = D::kConsoleTransmitVersionWithPort;
                request.streamIndex = D::kMidiPort1StreamIndex;
            } else if (!std::strcmp(port, "2") || !std::strcmp(port, "port2")) {
                request.version = D::kConsoleTransmitVersionWithPort;
                request.streamIndex = D::kMidiPort2StreamIndex;
            } else if (!std::strcmp(port, "control")) {
                request.version = D::kConsoleTransmitVersion;
                request.streamIndex = 0;
            } else {
                std::fprintf(stderr, "--port must be 1, 2, or control\n");
                return 2;
            }
        }
        else if ((!std::strcmp(argv[i], "--ring-bitmap") ||
                  !std::strcmp(argv[i], "--meter-bitmap") ||
                  !std::strcmp(argv[i], "--button-led")) && request.length == 0 && !feedback) {
            const bool ring = !std::strcmp(argv[i], "--ring-bitmap");
            const bool meter = !std::strcmp(argv[i], "--meter-bitmap");
            const int count = ring ? 2 : 3;
            uint32_t id{}, value{}, state{};
            if (i + count >= argc || !ParseNumber(argv[i + 1], id) ||
                !ParseNumber(argv[i + 2], value) ||
                (!ring && !ParseNumber(argv[i + 3], state))) {
                std::fprintf(stderr, "Feedback requires %d unsigned decimal or 0x-prefixed fields\n", count);
                return 2;
            }
            const bool valid = ring ? SetFeedback(D::EncodeRingBitmap(id, value), request) :
                meter ? SetFeedback(D::EncodeMeterBitmap(id, value, state), request) :
                        SetFeedback(D::EncodeButtonLed(id, value, state), request);
            if (!valid) return 2;
            command.kind = ring ? D::SurfaceCommandKind::Ring :
                meter ? D::SurfaceCommandKind::Meter : D::SurfaceCommandKind::Button;
            command.component = id;
            command.value = value;
            command.auxiliary = ring ? 0 : state;
            i += count;
            feedback = action = true;
        }
        else if ((!std::strcmp(argv[i], "--motor-fader") ||
                  !std::strcmp(argv[i], "--ring-pattern") ||
                  !std::strcmp(argv[i], "--meter-planes") ||
                  !std::strcmp(argv[i], "--meter-levels") ||
                  !std::strcmp(argv[i], "--led-property")) && request.length == 0 && !feedback) {
            const bool motor = !std::strcmp(argv[i], "--motor-fader");
            const bool ring = !std::strcmp(argv[i], "--ring-pattern");
            const bool meter = !std::strcmp(argv[i], "--meter-planes");
            const bool levels = !std::strcmp(argv[i], "--meter-levels");
            const int count = motor ? 2 : ring ? 3 : meter ? 4 : 5;
            std::array<uint32_t, 5> fields{};
            bool valid = i + count < argc;
            for (int f = 0; valid && f < count; ++f) valid = ParseNumber(argv[i + 1 + f], fields[f]);
            if (!valid) {
                std::fprintf(stderr, "Native command requires %d unsigned numeric fields\n", count);
                return 2;
            }
            command.component = fields[0];
            command.value = fields[1];
            command.kind = motor ? D::SurfaceCommandKind::Motor : ring ? D::SurfaceCommandKind::RingPattern :
                meter ? D::SurfaceCommandKind::MeterPlanes :
                levels ? D::SurfaceCommandKind::MeterLevels : D::SurfaceCommandKind::LedProperty;
            if (!motor) command.auxiliary = fields[2];
            if (meter) command.extra = fields[3];
            if (levels) {
                command.extra = fields[3];
                command.property = fields[4];
            }
            if (!motor && !ring && !meter && !levels) {
                // CLI order: column, row, class, property, enabled.
                command.extra = fields[2];
                command.property = fields[3];
                command.auxiliary = fields[4];
            }
            i += count;
            feedback = action = nativeDriver = true;
        }
        else if ((!std::strcmp(argv[i], "--lcd-text") || !std::strcmp(argv[i], "--system-lcd-text")) &&
                 request.length == 0 && !feedback) {
            const bool system = !std::strcmp(argv[i], "--system-lcd-text");
            uint32_t address{};
            if (i + 2 >= argc || !ParseNumber(argv[i + 1], address)) {
                std::fprintf(stderr, "%s requires address and printable ASCII text\n", argv[i]);
                return 2;
            }
            const auto message = system ? D::EncodeSystemDisplayText(address, argv[i + 2]) :
                                          D::EncodeDisplayText(address, argv[i + 2]);
            if (!SetFeedback(message, request)) return 2;
            command.kind = system ? D::SurfaceCommandKind::SystemDisplay : D::SurfaceCommandKind::Display;
            command.component = address;
            for (size_t ch = 0; ch < 7; ++ch) command.characters[ch] = (*message)[ch + 7];
            i += 2;
            feedback = action = nativeDriver = true;
        }
        else if (!std::strcmp(argv[i], "--lcd-bytes") && request.length == 0 && !feedback) {
            uint32_t address{};
            D::ConsoleTransmitRequestWithPort characters{};
            if (i + 2 >= argc || !ParseNumber(argv[i + 1], address) ||
                !ParseHex(argv[i + 2], characters) || characters.length != 7) {
                std::fprintf(stderr, "--lcd-bytes requires address and exactly seven quoted hex bytes\n");
                return 2;
            }
            if (!SetFeedback(D::EncodeDisplayCell(address,
                std::span(characters.bytes).first(7)), request)) return 2;
            command.kind = D::SurfaceCommandKind::Display;
            command.component = address;
            std::copy_n(characters.bytes.begin(), 7, command.characters.begin());
            i += 2;
            feedback = action = true;
        }
        else if (!std::strcmp(argv[i], "--send") && i + 1 < argc && request.length == 0 && !feedback) {
            if (!ParseHex(argv[++i], request)) {
                std::fprintf(stderr, "--send takes 1..%u space-separated hex bytes, e.g. \"90 00 40\"\n",
                    D::kConsoleTransmitRequestBytes);
                return 2;
            }
            action = true;
        } else {
            action = false;
            break;
        }
    }
    const bool motor = feedback && command.kind == D::SurfaceCommandKind::Motor;
    if (!action || (transmitFeedback && !feedback) || (dryRun && request.length == 0 && !feedback) ||
        (nativeDriver && !feedback) || (allowMotor && !motor)) {
        std::fprintf(stderr, "Usage: %s --status | [--port 1|2|control] [--clear] [--send \"90 00 40\"]\n"
            "  --ring-bitmap ID(0..7) BITMAP(0..0x7ff)\n"
            "  --meter-bitmap ID(0..15) SEGMENTS(0..31) STATE(0..31)\n"
            "  --button-led COLUMN(0..15) ROW(0..31) FLAGS(0..3)\n"
            "  --lcd-bytes ADDRESS(0..31) \"xx xx xx xx xx xx xx\"\n"
            "  --motor-fader CHANNEL(0..7) POSITION(0..1023) [--allow-motor]\n"
            "  --ring-pattern CHANNEL(0..7) MODE(0..3) STEP(0..10; mode 3:0..5)\n"
            "  --meter-planes ID(0..15) LIT(0..31) MASK_A(0..31) MASK_B(0..31)\n"
            "  --meter-levels ID LEVEL_STEP(0..4) PEAK_STEP(0..4) CLIP(0|1) MODE(0=normal,1=alternate)\n"
            "  --led-property COLUMN ROW CLASS(0=plain,1=RG-switch,2=RG-led) PROPERTY(0..2) ENABLED(0|1)\n"
            "  --lcd-text ADDRESS \"ASCII text\" (0..7 characters, space-padded)\n"
            "  --system-lcd-text ADDRESS(0..7,16..23) \"ASCII text\" (6 characters in cells 7/23, otherwise 7)\n"
            "    Experimental host-status display family, not a proven ownership switch; requires build 48+.\n"
            "  --flash PULSES(1..20) PHASE_MS(100..2000) (button/LED-property only; finishes in requested state)\n"
            "New commands use selector 1020; --native-driver also routes existing typed commands there.\n"
            "Typed feedback previews by default; --transmit-feedback explicitly sends on control.\n"
            "Motor transmission also requires --allow-motor. There is no touch arbitration in this probe tool.\n"
            "--dry-run previews any payload without opening the driver.\n"
            "Bytes reach the console only while the 003 playback stream runs.\n", argv[0]);
        return 2;
    }
    if (feedback && request.version != D::kConsoleTransmitVersion) {
        std::fprintf(stderr, "Native feedback is restricted to --port control\n");
        return 2;
    }
    if (nativeDriver && (request.flags & D::kConsoleTransmitFlagClear)) {
        std::fprintf(stderr, "Native commands cannot be combined with --clear; clear separately\n");
        return 2;
    }
    if (flashPulses && (!feedback || (command.kind != D::SurfaceCommandKind::Button &&
        command.kind != D::SurfaceCommandKind::LedProperty) ||
        (command.kind == D::SurfaceCommandKind::Button && command.auxiliary == 0))) {
        std::fprintf(stderr, "--flash requires a nonzero button flag or an LED-property command\n");
        return 2;
    }
    if (nativeDriver) {
        if (motor && transmitFeedback && !dryRun && !allowMotor) {
            std::fprintf(stderr, "Motor transmission requires --allow-motor; keep hands clear\n");
            return 2;
        }
        command.flags = motor ? D::kSurfaceCommandAllowMotor : 0;
        const auto message = D::EncodeSurfaceCommand(command);
        if (!message) {
            std::fprintf(stderr, "Invalid native command (error=%u); no data sent\n",
                static_cast<unsigned>(message.error()));
            return 2;
        }
        request.length = message->length;
        std::copy_n(message->bytes.begin(), message->length, request.bytes.begin());
    }
    auto alternate = command;
    if (flashPulses) {
        alternate.auxiliary = command.kind == D::SurfaceCommandKind::Button ? 0 :
            (command.auxiliary ? 0 : 1);
    }
    if (dryRun || (feedback && !transmitFeedback)) {
        std::printf("{\"dryRun\":true,\"length\":%u,\"clearRequested\":%s,\"bytes\":\"",
                    request.length, request.flags & D::kConsoleTransmitFlagClear ? "true" : "false");
        for (uint32_t i = 0; i < request.length; ++i) {
            std::printf("%s%02X", i ? " " : "", request.bytes[i]);
        }
        std::printf("\",\"flashPulses\":%u,\"phaseMilliseconds\":%u", flashPulses, flashMilliseconds);
        if (flashPulses) {
            const auto phase = D::EncodeSurfaceCommand(alternate);
            if (!phase) {
                std::fprintf(stderr, "Invalid alternate flash phase; no data sent\n");
                return 2;
            }
            std::printf(",\"alternateBytes\":\"");
            for (uint32_t i = 0; i < phase->length; ++i) std::printf("%s%02X", i ? " " : "", phase->bytes[i]);
            std::printf("\"");
        }
        std::puts("}");
        return std::ferror(stdout) ? 1 : 0;
    }
    const auto service = IOServiceGetMatchingService(kIOMainPortDefault,
        IOServiceNameMatching("ASFWDriver"));
    if (!service) { std::fprintf(stderr, "ASFWDriver not found\n"); return 1; }
    Connection connection;
    auto kr = IOServiceOpen(service, mach_task_self(), 0, &connection.value);
    IOObjectRelease(service);
    if (kr) {
        std::fprintf(stderr, "IOServiceOpen failed: 0x%x; sign with the user-client entitlement\n", kr);
        return 1;
    }
    if (nativeDriver) {
        const auto send = [&](const D::SurfaceCommandRequest& next) {
            D::SurfaceCommandReply reply{};
            size_t size = sizeof(reply);
            const auto result = IOConnectCallStructMethod(connection.value, D::kSurfaceCommandSelector,
                &next, sizeof(next), &reply, &size);
            if (result || size != sizeof(reply) || reply.version != D::kSurfaceCommandVersion ||
                reply.acceptedBytes != request.length) {
                std::fprintf(stderr, "Native command failed or invalid reply: 0x%x (requires build %u+). "
                    "Do not retry motors automatically.\n", result,
                    next.kind == D::SurfaceCommandKind::SystemDisplay ? 48U : 47U);
                return false;
            }
            return true;
        };
        uint32_t accepted{};
        if (flashPulses) {
            std::signal(SIGINT, Interrupt);
            std::signal(SIGTERM, Interrupt);
            for (uint32_t pulse = 0; pulse < flashPulses && !interrupted; ++pulse) {
                if (!send(alternate)) return 1;
                accepted += request.length;
                std::this_thread::sleep_for(std::chrono::milliseconds(flashMilliseconds));
                if (!send(command)) return 1;
                accepted += request.length;
                std::this_thread::sleep_for(std::chrono::milliseconds(flashMilliseconds));
            }
        } else {
            if (!send(command)) return 1;
            accepted = request.length;
        }
        std::printf("{\"acceptedBytes\":%u,\"selector\":%u,\"hardwareConfirmed\":false,\"interrupted\":%s}\n",
            accepted, D::kSurfaceCommandSelector, interrupted ? "true" : "false");
        return std::ferror(stdout) ? 1 : interrupted ? 130 : 0;
    }
    D::ConsoleTransmitStatus status{};
    size_t size = sizeof(status);
    kr = IOConnectCallStructMethod(connection.value, D::kConsoleTransmitSelector,
        &request, sizeof(request), &status, &size);
    if (kr) {
        std::fprintf(stderr, "Console send failed: 0x%x%s\n", kr,
            kr == kIOReturnNoSpace ? " (queue full)" :
            kr == kIOReturnBadArgument ? "; selector 1019 port selection requires driver version-2 support" : "");
        return 1;
    }
    if (size != sizeof(status) || status.version != D::kConsoleTransmitVersion) {
        std::fprintf(stderr, "Unexpected status reply\n");
        return 1;
    }
    std::printf("{\"queued\":%u,\"pendingBytes\":%u,\"acceptedBytes\":%llu,\"sentBytes\":%llu,"
        "\"sentWords\":%llu,\"rejectedRequests\":%llu,\"clearedBytes\":%llu,\"contentionSkips\":%llu}\n",
        request.length, status.pendingBytes, status.acceptedBytes, status.sentBytes, status.sentWords,
        status.rejectedRequests, status.clearedBytes, status.contentionSkips);
    return std::ferror(stdout) ? 1 : 0;
}
