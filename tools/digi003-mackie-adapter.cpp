// SPDX-License-Identifier: Apache-2.0
#include "Digi003MackieAdapter.hpp"
#include "../ASFWDriver/Audio/Wire/Digi003/Digi003ConsoleCapture.hpp"
#include <CoreAudio/CoreAudio.h>
#include <CoreMIDI/CoreMIDI.h>
#include <IOKit/IOKitLib.h>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace D = ASFW::Audio::Digi003;
namespace M = D::Mackie;
static volatile std::sig_atomic_t interrupted = 0;
static void Interrupt(int) { interrupted = 1; }
static void Check(OSStatus status, const char* operation) {
    if (status) throw std::runtime_error(std::string(operation) + ": " + std::to_string(status));
}

struct Inbox {
    std::mutex mutex;
    std::deque<std::vector<uint8_t>> packets;
    size_t bytes{};
    bool overflow{};
    void Push(const MIDIPacketList* list) {
        std::lock_guard lock(mutex);
        auto* packet = &list->packet[0];
        for (uint32_t i = 0; i < list->numPackets; ++i) {
            if (packets.size() >= 4096 || bytes + packet->length > 65536) {
                overflow = true;
                return;
            }
            packets.emplace_back(packet->data, packet->data + packet->length);
            bytes += packet->length;
            packet = MIDIPacketNext(packet);
        }
    }
    std::deque<std::vector<uint8_t>> Drain() {
        std::lock_guard lock(mutex);
        if (overflow) throw std::runtime_error("MIDI feedback inbox overflow; restart adapter");
        auto result = std::move(packets);
        packets.clear();
        bytes = 0;
        return result;
    }
};
static void Receive(const MIDIPacketList* list, void* context, void*) {
    static_cast<Inbox*>(context)->Push(list);
}

struct Midi {
    Inbox inbox;
    MIDIClientRef client{};
    MIDIEndpointRef source{}, destination{};
    ~Midi() { if (client) MIDIClientDispose(client); }
    void Open(bool stableIDs = true) {
        Check(MIDIClientCreate(CFSTR("ASFW Digi003 Mackie"), nullptr, nullptr, &client), "MIDIClientCreate");
        Check(MIDISourceCreate(client, CFSTR("ASFW Digi003 Mackie"), &source), "MIDISourceCreate");
        Check(MIDIDestinationCreate(client, CFSTR("ASFW Digi003 Mackie"), Receive, &inbox,
                                    &destination), "MIDIDestinationCreate");
        if (stableIDs) {
            Check(MIDIObjectSetIntegerProperty(source, kMIDIPropertyUniqueID, 0x41533031),
                  "stable source ID (is another adapter already running?)");
            Check(MIDIObjectSetIntegerProperty(destination, kMIDIPropertyUniqueID, 0x41533032),
                  "stable destination ID (is another adapter already running?)");
        }
        for (auto endpoint : {source, destination}) {
            Check(MIDIObjectSetStringProperty(endpoint, kMIDIPropertyManufacturer, CFSTR("ASFW")),
                  "MIDI manufacturer");
            Check(MIDIObjectSetStringProperty(endpoint, kMIDIPropertyModel, CFSTR("Mackie Control")),
                  "MIDI model");
        }
    }
    void Send(const M::Message& message) {
        alignas(MIDIPacketList) std::array<uint8_t, 512> storage{};
        auto* list = reinterpret_cast<MIDIPacketList*>(storage.data());
        if (!MIDIPacketListAdd(list, storage.size(), MIDIPacketListInit(list), 0,
                               message.size(), message.data())) {
            throw std::runtime_error("MIDI packet does not fit");
        }
        Check(MIDIReceived(source, list), "MIDIReceived");
    }
};

struct Connection {
    io_connect_t value{};
    ~Connection() { if (value) IOServiceClose(value); }
    void Open() {
        auto service = IOServiceGetMatchingService(kIOMainPortDefault,
                                                   IOServiceNameMatching("ASFWDriver"));
        if (!service) throw std::runtime_error("ASFWDriver not found");
        const auto kr = IOServiceOpen(service, mach_task_self(), 0, &value);
        IOObjectRelease(service);
        Check(kr, "IOServiceOpen (sign with digi003-console-capture.entitlements)");
    }
    D::ConsoleCapturePage Query(uint64_t after) {
        D::ConsoleCaptureRequest request{};
        request.afterSequence = after;
        D::ConsoleCapturePage page{};
        size_t size = sizeof(page);
        const auto kr = IOConnectCallStructMethod(value, D::kConsoleCaptureSelector,
            &request, sizeof(request), &page, &size);
        if (kr == kIOReturnBusy) return {.version = 0};
        Check(kr, "console capture");
        if (size != sizeof(page) || page.version != D::kConsoleCaptureVersion ||
            page.recordCount > page.records.size() || page.oldestSequence == 0) {
            throw std::runtime_error("invalid console capture page");
        }
        auto previous = after;
        for (uint32_t i = 0; i < page.recordCount; ++i) {
            const auto& record = page.records[i];
            if (record.sequence <= previous || record.sequence > page.latestSequence ||
                !record.frames || record.frames > record.words.size()) {
                throw std::runtime_error("invalid console capture record");
            }
            previous = record.sequence;
        }
        if (page.nextSequence != previous) throw std::runtime_error("invalid capture cursor");
        return page;
    }
    bool Send(const D::SurfaceCommandRequest& request) {
        const auto encoded = D::EncodeSurfaceCommand(request);
        if (!encoded) throw std::runtime_error("invalid native feedback command");
        D::SurfaceCommandReply reply{};
        size_t size = sizeof(reply);
        const auto kr = IOConnectCallStructMethod(value, D::kSurfaceCommandSelector,
            &request, sizeof(request), &reply, &size);
        if (kr == kIOReturnBusy || kr == kIOReturnNoResources) return false;
        Check(kr, "console feedback");
        if (size != sizeof(reply) || reply.version != D::kSurfaceCommandVersion ||
            reply.acceptedBytes != encoded->length) throw std::runtime_error("feedback not accepted");
        return true;
    }
};

struct KeepAlive {
    AudioDeviceID device{};
    AudioDeviceIOProcID proc{};
    ~KeepAlive() {
        if (proc) {
            const auto stopped = AudioDeviceStop(device, proc);
            const auto destroyed = AudioDeviceDestroyIOProcID(device, proc);
            if (stopped || destroyed) std::fprintf(stderr, "keep-alive cleanup: %d/%d\n", stopped, destroyed);
        }
    }
    static OSStatus Silence(AudioDeviceID, const AudioTimeStamp*, const AudioBufferList*,
        const AudioTimeStamp*, AudioBufferList* output, const AudioTimeStamp*, void*) {
        for (uint32_t i = 0; i < output->mNumberBuffers; ++i) {
            auto& buffer = output->mBuffers[i];
            if (buffer.mData) std::memset(buffer.mData, 0, buffer.mDataByteSize);
        }
        return noErr;
    }
    void Start() {
        AudioObjectPropertyAddress address{kAudioHardwarePropertyDevices,
            kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        UInt32 size{};
        Check(AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &address, 0, nullptr, &size),
              "audio device list size");
        std::vector<AudioDeviceID> devices(size / sizeof(AudioDeviceID));
        Check(AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, nullptr, &size,
                                         devices.data()), "audio device list");
        for (auto id : devices) {
            CFStringRef name{};
            address.mSelector = kAudioObjectPropertyName;
            size = sizeof(name);
            Check(AudioObjectGetPropertyData(id, &address, 0, nullptr, &size, &name), "audio device name");
            const bool match = name && CFStringFind(name, CFSTR("003"), 0).location != kCFNotFound &&
                CFStringFind(name, CFSTR("ASFW"), 0).location != kCFNotFound;
            if (name) CFRelease(name);
            if (match) { device = id; break; }
        }
        if (!device) throw std::runtime_error("ASFW 003 CoreAudio device not found");
        Check(AudioDeviceCreateIOProcID(device, Silence, nullptr, &proc), "keep-alive IOProc");
        // Disable capture for this silent, output-only client.
        address = {kAudioDevicePropertyIOProcStreamUsage, kAudioObjectPropertyScopeInput,
                   kAudioObjectPropertyElementMain};
        Check(AudioObjectGetPropertyDataSize(device, &address, 0, nullptr, &size), "input usage size");
        if (size < sizeof(AudioHardwareIOProcStreamUsage)) throw std::runtime_error("invalid input usage size");
        std::vector<uint64_t> storage((size + 7) / 8);
        auto* usage = reinterpret_cast<AudioHardwareIOProcStreamUsage*>(storage.data());
        usage->mIOProc = reinterpret_cast<void*>(proc);
        Check(AudioObjectGetPropertyData(device, &address, 0, nullptr, &size, usage), "input usage");
        if (offsetof(AudioHardwareIOProcStreamUsage, mStreamIsOn) +
            usage->mNumberStreams * sizeof(UInt32) > size) throw std::runtime_error("invalid input usage");
        std::fill_n(usage->mStreamIsOn, usage->mNumberStreams, 0);
        Check(AudioObjectSetPropertyData(device, &address, 0, nullptr, size, usage), "disable input");
        Check(AudioDeviceStart(device, proc), "keep-alive start");
    }
};

static void SelfTest() {
    Midi midi;
    midi.Open(false);
    Inbox observer;
    MIDIPortRef input{}, output{};
    Check(MIDIInputPortCreate(midi.client, CFSTR("adapter test input"), Receive, &observer, &input),
          "test input port");
    Check(MIDIPortConnectSource(input, midi.source, nullptr), "test source connect");
    Check(MIDIOutputPortCreate(midi.client, CFSTR("adapter test output"), &output), "test output port");
    M::Adapter adapter;
    const auto fader = adapter.Input({D::SurfaceEventKind::Fader, 0, 3, 1023});
    if (!fader) throw std::runtime_error("fader translation failed");
    midi.Send(*fader);
    const std::array<uint8_t, 3> feedback{0x90, 0x10, 127};
    MIDIPacketList list{};
    MIDIPacketListAdd(&list, sizeof(list), MIDIPacketListInit(&list), 0, feedback.size(), feedback.data());
    Check(MIDISend(output, midi.destination, &list), "test feedback send");
    for (unsigned i = 0; i < 100; ++i) {
        {
            std::lock_guard a(observer.mutex);
            std::lock_guard b(midi.inbox.mutex);
            if (!observer.packets.empty() && !midi.inbox.packets.empty()) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto received = observer.Drain(), replies = midi.inbox.Drain();
    if (received.size() != 1 || received.front() != *fader || replies.size() != 1 ||
        replies.front() != M::Message(feedback.begin(), feedback.end())) {
        throw std::runtime_error("CoreMIDI bidirectional delivery failed");
    }
    const auto commands = adapter.Feedback(replies.front());
    if (commands.size() != 1 || commands[0].component != 0 || commands[0].value != 2 ||
        !D::EncodeSurfaceCommand(commands[0])) throw std::runtime_error("feedback translation failed");
    std::puts("PASS: native fader -> virtual MIDI source; virtual destination -> native mute feedback. No hardware opened.");
}

int main(int argc, char** argv) {
    bool run = false, motors = false, trace = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--self-test")) {
            try { SelfTest(); return 0; }
            catch (const std::exception& error) { std::fprintf(stderr, "%s\n", error.what()); return 1; }
        }
        if (!std::strcmp(argv[i], "--run")) run = true;
        else if (!std::strcmp(argv[i], "--allow-motor")) motors = true;
        else if (!std::strcmp(argv[i], "--trace-faders")) trace = true;
        else { std::fprintf(stderr, "Usage: %s --self-test | --run [--allow-motor] [--trace-faders]\n", argv[0]); return 2; }
    }
    if (!run) { std::fprintf(stderr, "Use --run to enable live native feedback; motors remain off unless --allow-motor.\n"); return 2; }
    std::signal(SIGINT, Interrupt);
    std::signal(SIGTERM, Interrupt);
    Midi midi;
    M::Adapter adapter(motors);
    try {
        Connection connection;
        connection.Open();
        KeepAlive keepAlive;
        keepAlive.Start();
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        midi.Open();
        auto page = connection.Query(0);
        for (unsigned i = 0; !page.version && i < 100; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            page = connection.Query(0);
        }
        if (!page.version) throw std::runtime_error("capture remained busy");
        M::CaptureFollow follow{page.latestSequence, page.contentionDrops};
        auto& cursor = follow.cursor;
        D::SurfaceInputDecoder decoder;
        M::Framer framer;
        M::Handshake handshake;
        std::optional<D::ConsoleSlotRecord> previous;
        bool awaitNativeStatus = false;
        std::vector<D::SurfaceCommandRequest> pending;
        auto lastFlush = std::chrono::steady_clock::now();
        auto lastProgress = lastFlush;
        auto lastDecay = lastFlush;
        const auto enqueue = [&](const D::SurfaceCommandRequest& command) {
            for (auto& old : pending) {
                if (old.kind == command.kind && old.component == command.component &&
                    (old.kind != D::SurfaceCommandKind::Button || old.value == command.value)) {
                    old = command;
                    return;
                }
            }
            if (pending.size() >= 256) throw std::runtime_error("native feedback queue overflow");
            pending.push_back(command);
        };
        std::fprintf(stderr, "Ready: manually install Mackie Control in Logic with both ports 'ASFW Digi003 Mackie'. Motors %s; move each fader before motor follow. Ctrl-C stops.\n",
                     motors ? "enabled" : "OFF");
        midi.Send(M::Handshake::Query());
        while (!interrupted) {
            for (const auto& packet : midi.inbox.Drain()) for (auto byte : packet) {
                const auto message = framer.Feed(byte);
                if (!message) throw std::runtime_error(message.error());
                if (*message) {
                    const auto reply = handshake.Receive(**message);
                    if (!reply) throw std::runtime_error(reply.error());
                    if (*reply) {
                        midi.Send(**reply);
                        std::fprintf(stderr, "Answered Logic MCU connection request.\n");
                    }
                    if (trace && (**message).size() == 3 &&
                        (**message)[0] >= 0xe0 && (**message)[0] <= 0xe7) {
                        const auto& bytes = **message;
                        std::fprintf(stderr, "Logic -> 003 fader=%u MCU=%u motors=%s\n",
                            unsigned(bytes[0] - 0xe0 + 1),
                            unsigned(bytes[1] | bytes[2] << 7), motors ? "enabled" : "OFF");
                    }
                    for (const auto& command : adapter.Feedback(**message)) enqueue(command);
                }
            }
            page = connection.Query(cursor);
            if (page.version) {
                if (follow.Observe(page.latestSequence, page.contentionDrops,
                                   page.recordCount ? page.records[0].sequence : 0)) {
                    std::fprintf(stderr,
                        "Capture loss: resynchronizing at %llu (latest=%llu); releasing controls and disarming learned positions.\n",
                        cursor, page.latestSequence);
                    for (auto message : adapter.ReleaseAll()) midi.Send(message);
                    decoder.Reset();
                    previous.reset();
                    pending.clear();
                    awaitNativeStatus = true;
                }
                for (uint32_t i = 0; i < page.recordCount; ++i) {
                    const auto& record = page.records[i];
                    if (record.sequence != cursor + 1) throw std::runtime_error("console capture overwrite");
                    if (previous && (record.streamToken != previous->streamToken ||
                        record.bindingGeneration != previous->bindingGeneration ||
                        record.timelineEpoch != previous->timelineEpoch ||
                        record.sampleRate != previous->sampleRate ||
                        record.dbc != static_cast<uint8_t>(previous->dbc + previous->frames))) {
                        std::fprintf(stderr, "Native continuity changed; releasing held MCU notes, disarming learned positions.\n");
                        for (auto message : adapter.ReleaseAll()) midi.Send(message);
                        decoder.Reset();
                        pending.clear();
                        awaitNativeStatus = true;
                    }
                    for (uint32_t f = 0; f < record.frames; ++f) {
                        const auto bytes = D::DecodeSurfaceReceiveWord(record.words[f]);
                        if (!bytes) throw std::runtime_error("invalid console receive word");
                        for (uint32_t b = 0; b < bytes->count; ++b) {
                            const auto byte = bytes->bytes[b];
                            // A capture loss may leave only the tail of a native message.
                            if (awaitNativeStatus) {
                                if (byte < 0x80 || byte >= 0xf8) continue;
                                awaitNativeStatus = false;
                            }
                            const auto event = decoder.Feed(byte);
                            if (!event) {
                                std::fprintf(stderr, "Native decode error %u; stopping safely.\n", unsigned(event.error()));
                                throw std::runtime_error("native input decode failed");
                            }
                            if (*event) {
                                if (trace && ((**event).kind == D::SurfaceEventKind::Fader ||
                                    ((**event).kind == D::SurfaceEventKind::Switch &&
                                     (**event).row == 3 && (**event).column < 8))) {
                                    std::fprintf(stderr, "003 -> Logic fader=%u %s=%d\n",
                                        (**event).column + 1,
                                        (**event).kind == D::SurfaceEventKind::Fader ? "position" : "touch",
                                        (**event).value);
                                }
                                if (auto message = adapter.Input(**event)) midi.Send(*message);
                                if ((**event).kind == D::SurfaceEventKind::Switch && (**event).row == 3 &&
                                    (**event).column < 8 && !(**event).value) {
                                    if (auto motor = adapter.PendingMotor((**event).column)) enqueue(*motor);
                                }
                            }
                        }
                    }
                    previous = record;
                    cursor = record.sequence;
                    lastProgress = std::chrono::steady_clock::now();
                }
            }
            const auto now = std::chrono::steady_clock::now();
            const auto decayMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastDecay).count();
            if (decayMs >= 20) {
                for (const auto& command : adapter.DecayMeters(static_cast<uint32_t>(
                    std::min<int64_t>(decayMs, 4000)))) enqueue(command);
                lastDecay = now;
            }
            if (now - lastProgress > std::chrono::seconds(5)) throw std::runtime_error("003 stream stopped/disconnected");
            if (now - lastFlush >= std::chrono::milliseconds(20)) {
                for (auto it = pending.begin(); it != pending.end();) {
                    // A touch may have arrived after Logic queued this motor command.
                    if (it->kind == D::SurfaceCommandKind::Motor && !adapter.PendingMotor(it->component)) {
                        it = pending.erase(it);
                    } else if (connection.Send(*it)) {
                        if (trace && it->kind == D::SurfaceCommandKind::Motor) {
                            std::fprintf(stderr, "003 motor accepted fader=%u position=%u\n",
                                it->component + 1, it->value);
                        }
                        it = pending.erase(it);
                    }
                    else { std::fprintf(stderr, "Native TX busy; retaining coalesced feedback for retry.\n"); break; }
                }
                lastFlush = now;
            }
            if (!page.version || !follow.Behind(page.latestSequence)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        for (auto message : adapter.ReleaseAll()) midi.Send(message);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Adapter stopped: %s\n", error.what());
        if (midi.source) {
            try { for (auto message : adapter.ReleaseAll()) midi.Send(message); }
            catch (const std::exception& releaseError) { std::fprintf(stderr, "Release failed: %s\n", releaseError.what()); }
        }
        return 1;
    }
    return 0;
}
