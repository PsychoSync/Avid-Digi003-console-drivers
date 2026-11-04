// SPDX-License-Identifier: Apache-2.0
// Build/sign instructions and capture procedure: Digi003 protocol README.
#include "../ASFWDriver/Audio/Wire/Digi003/Digi003ConsoleCapture.hpp"
#include "../ASFWDriver/Audio/Wire/Digi003/Digi003SurfaceInput.hpp"
#include <IOKit/IOKitLib.h>
#include <mach/mach_time.h>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace D = ASFW::Audio::Digi003;
static volatile std::sig_atomic_t interrupted = 0;
static void Interrupt(int) { interrupted = 1; }

struct Connection {
    io_connect_t value{};
    ~Connection() { if (value) IOServiceClose(value); }
};

static kern_return_t Query(io_connect_t connection, uint64_t after, D::ConsoleCapturePage& page) {
    D::ConsoleCaptureRequest request{};
    request.afterSequence = after;
    size_t size = sizeof(page);
    const auto kr = IOConnectCallStructMethod(connection, D::kConsoleCaptureSelector,
        &request, sizeof(request), &page, &size);
    if (kr != kIOReturnSuccess) return kr;
    if (size != sizeof(page) || page.version != D::kConsoleCaptureVersion ||
        page.recordCount > D::kConsoleCapturePageRecords ||
        page.oldestSequence == 0) return kIOReturnBadMessageID;
    uint64_t previous = after;
    for (uint32_t i = 0; i < page.recordCount; ++i) {
        const auto& r = page.records[i];
        if (r.sequence <= previous || r.sequence > page.latestSequence ||
            r.frames == 0 || r.frames > r.words.size()) return kIOReturnBadMessageID;
        previous = r.sequence;
    }
    if (page.nextSequence != previous) return kIOReturnBadMessageID;
    return kIOReturnSuccess;
}

static bool LabelValid(const char* label) {
    if (!label || !*label || std::strlen(label) > 80) return false;
    for (const char* p = label; *p; ++p) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '-' || *p == '_')) return false;
    }
    return true;
}

static void PrintSurfaceEvent(const D::SurfaceEvent& event, uint64_t sequence) {
    const char* kind = event.kind == D::SurfaceEventKind::Switch ? "switch" :
        event.kind == D::SurfaceEventKind::Fader ? "fader" :
        event.kind == D::SurfaceEventKind::Encoder ? "encoder" :
        event.kind == D::SurfaceEventKind::Jog ? "jog" : "shuttle";
    std::printf("{\"schemaVersion\":1,\"event\":\"native_input\",\"kind\":\"%s\","
        "\"sequence\":%llu,\"column\":%u,\"row\":%u,\"value\":%d}\n",
        kind, sequence, event.column, event.row, event.value);
}

int main(int argc, char** argv) {
    if (argc == 3 && !std::strcmp(argv[1], "--decode-file")) {
        auto* file = std::fopen(argv[2], "rb");
        if (!file) { std::perror("Open raw MIDI file"); return 1; }
        D::SurfaceInputDecoder decoder;
        uint64_t offset{}, errors{};
        int byte{};
        while ((byte = std::fgetc(file)) != EOF) {
            const auto result = decoder.Feed(static_cast<uint8_t>(byte));
            ++offset;
            if (!result) {
                ++errors;
                std::fprintf(stderr, "Native decode error=%u at byte=%llu\n",
                    static_cast<unsigned>(result.error()), offset);
            } else if (*result) {
                PrintSurfaceEvent(**result, offset);
            }
        }
        const bool failed = std::ferror(file);
        std::fclose(file);
        if (failed || decoder.HasPartialMessage()) {
            std::fprintf(stderr, "Read failure or incomplete native message at end of file\n");
            return 1;
        }
        return errors || std::fflush(stdout) || std::ferror(stdout) ? 1 : 0;
    }
    const char* label = nullptr;
    double seconds = 10;
    bool statusOnly = false;
    bool decode = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--status")) statusOnly = true;
        else if (!std::strcmp(argv[i], "--decode")) decode = true;
        else if (!std::strcmp(argv[i], "--label") && i + 1 < argc) label = argv[++i];
        else if (!std::strcmp(argv[i], "--seconds") && i + 1 < argc) {
            char* end{};
            seconds = std::strtod(argv[++i], &end);
            if (!end || *end || !(seconds >= 1 && seconds <= 60)) {
                std::fprintf(stderr, "--seconds must be 1..60\n");
                return 2;
            }
        } else {
            std::fprintf(stderr, "Usage: %s --status | --label baseline|fader1-touch|... "
                "[--seconds 10] [--decode]\n", argv[0]);
            return 2;
        }
    }
    if (!statusOnly && !LabelValid(label)) {
        std::fprintf(stderr, "--label requires 1..80 ASCII letters/digits/hyphens/underscores\n");
        return 2;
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
    D::ConsoleCapturePage page{};
    // A reader can briefly race the producer; never spin indefinitely.
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        kr = Query(connection.value, 0, page);
        if (kr != kIOReturnBusy) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (kr) {
        std::fprintf(stderr, "Console query failed: 0x%x; selector 1018 requires the capture-enabled driver\n", kr);
        return 1;
    }
    if (statusOnly) {
        std::printf("{\"schemaVersion\":1,\"event\":\"status\",\"latestSequence\":%llu,"
            "\"overwritten\":%llu,\"contentionDrops\":%llu}\n",
            page.latestSequence, page.overwritten, page.contentionDrops);
        return std::ferror(stdout) ? 1 : 0;
    }
    std::signal(SIGINT, Interrupt);
    std::signal(SIGTERM, Interrupt);
    mach_timebase_info_data_t timebase{};
    kr = mach_timebase_info(&timebase);
    if (kr || timebase.denom == 0) {
        std::fprintf(stderr, "mach_timebase_info failed: 0x%x\n", kr);
        return 1;
    }
    uint64_t cursor = page.latestSequence;
    uint64_t drops = page.contentionDrops;
    uint64_t records = 0, lost = 0, contention = 0;
    uint64_t decodedEvents = 0, decodeErrors = 0;
    D::SurfaceInputDecoder decoder;
    std::optional<D::ConsoleSlotRecord> previousRecord;
    std::printf("{\"schemaVersion\":1,\"event\":\"start\",\"label\":\"%s\","
        "\"hostTicks\":\"%llu\",\"timebaseNumer\":%u,\"timebaseDenom\":%u,"
        "\"afterSequence\":%llu,\"seconds\":%.3f}\n",
        label, mach_absolute_time(), timebase.numer, timebase.denom, cursor, seconds);
    std::fprintf(stderr, "Capturing %s for %.1f s. Manipulate ONLY that control now.\n", label, seconds);
    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::duration<double>(seconds);
    while (!interrupted && std::chrono::steady_clock::now() < deadline) {
        kr = Query(connection.value, cursor, page);
        if (kr == kIOReturnBusy) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        if (kr) {
            std::fprintf(stderr, "Console query failed: 0x%x\n", kr);
            return 1;
        }
        if (page.latestSequence < cursor || page.contentionDrops < drops) {
            std::fprintf(stderr, "Driver capture state reset during recording\n");
            return 1;
        }
        if (page.contentionDrops != drops) {
            const auto delta = page.contentionDrops - drops;
            contention += delta;
            std::printf("{\"schemaVersion\":1,\"event\":\"loss\",\"kind\":\"contention\","
                "\"packets\":%llu}\n", delta);
            drops = page.contentionDrops;
            decoder.Reset();
            previousRecord.reset();
        }
        for (uint32_t i = 0; i < page.recordCount; ++i) {
            const auto& r = page.records[i];
            if (r.sequence != cursor + 1) {
                lost += r.sequence - cursor - 1;
                std::printf("{\"schemaVersion\":1,\"event\":\"loss\",\"kind\":\"overwrite\","
                    "\"afterSequence\":%llu,\"nextSequence\":%llu}\n", cursor, r.sequence);
                decoder.Reset();
                previousRecord.reset();
            }
            std::printf("{\"schemaVersion\":1,\"event\":\"console_slot\",\"label\":\"%s\","
                "\"sequence\":%llu,\"streamToken\":%llu,\"bindingGeneration\":%llu,"
                "\"timelineEpoch\":%llu,\"sampleFrame\":%llu,\"drainHostTicks\":\"%llu\","
                "\"drainCycleTimer\":\"%08x\",\"descriptor\":%u,\"rate\":%u,"
                "\"receiveTimestamp\":\"%04x\",\"dbc\":%u,\"frames\":%u,\"words\":[",
                label, r.sequence, r.streamToken, r.bindingGeneration, r.timelineEpoch,
                r.sampleFrame, r.drainHostTicks, r.drainCycleTimer, r.descriptorIndex,
                r.sampleRate, r.receiveTimestamp, r.dbc, r.frames);
            for (uint32_t f = 0; f < r.frames; ++f) {
                std::printf("%s\"%08x\"", f ? "," : "", r.words[f]);
            }
            std::puts("]}");
            if (decode) {
                if (previousRecord &&
                    (r.streamToken != previousRecord->streamToken ||
                     r.bindingGeneration != previousRecord->bindingGeneration ||
                     r.timelineEpoch != previousRecord->timelineEpoch ||
                     r.sampleRate != previousRecord->sampleRate ||
                     r.dbc != static_cast<uint8_t>(previousRecord->dbc + previousRecord->frames))) {
                    decoder.Reset();
                    std::printf("{\"schemaVersion\":1,\"event\":\"native_reset\","
                        "\"sequence\":%llu}\n", r.sequence);
                }
                for (uint32_t f = 0; f < r.frames; ++f) {
                    const auto bytes = D::DecodeSurfaceReceiveWord(r.words[f]);
                    if (!bytes) {
                        ++decodeErrors;
                        decoder.Reset();
                        std::printf("{\"schemaVersion\":1,\"event\":\"native_decode_error\","
                            "\"sequence\":%llu,\"error\":%u}\n", r.sequence,
                            static_cast<unsigned>(bytes.error()));
                        continue;
                    }
                    for (uint32_t b = 0; b < bytes->count; ++b) {
                        const auto event = decoder.Feed(bytes->bytes[b]);
                        if (!event) {
                            ++decodeErrors;
                            std::printf("{\"schemaVersion\":1,\"event\":\"native_decode_error\","
                                "\"sequence\":%llu,\"error\":%u}\n", r.sequence,
                                static_cast<unsigned>(event.error()));
                        } else if (*event) {
                            ++decodedEvents;
                            PrintSurfaceEvent(**event, r.sequence);
                        }
                    }
                }
                previousRecord = r;
            }
            cursor = r.sequence;
            ++records;
        }
        if (std::ferror(stdout)) {
            std::fprintf(stderr, "Capture output write failed\n");
            return 1;
        }
        if (cursor >= page.latestSequence) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
    if (decode && decoder.HasPartialMessage()) {
        ++decodeErrors;
        std::fprintf(stderr, "Native capture ended with an incomplete message\n");
    }
    std::printf("{\"schemaVersion\":1,\"event\":\"end\",\"records\":%llu,"
        "\"overwrittenPackets\":%llu,\"contentionDrops\":%llu,\"interrupted\":%s,"
        "\"decodedEvents\":%llu,\"decodeErrors\":%llu}\n",
        records, lost, contention, interrupted ? "true" : "false", decodedEvents, decodeErrors);
    if (std::fflush(stdout) || std::ferror(stdout)) {
        std::fprintf(stderr, "Capture output flush failed\n");
        return 1;
    }
    if (records == 0 || lost || contention || decodeErrors) {
        std::fprintf(stderr, "Incomplete capture: records=%llu overwritten=%llu contention=%llu. "
            "Audio must be streaming; do not infer a mapping from missing data. Decode errors=%llu.\n",
            records, lost, contention, decodeErrors);
        return 1;
    }
    return 0;
}
