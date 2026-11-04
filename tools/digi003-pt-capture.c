// SPDX-License-Identifier: Apache-2.0
// Legacy CoreMIDI APIs for the Pro Tools 10 host; no MIDI output port is created.
#include <CoreMIDI/CoreMIDI.h>
#include <mach/mach_time.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    uint64_t sequence, timestamp, received;
    uint32_t numer, denom;
    int32_t source;
    uint16_t length;
    unsigned char bytes[256];
} Record;

static int channel[2];
static uint64_t sequence, dropped;
static volatile sig_atomic_t stopped;
static int32_t sourceID;
static mach_timebase_info_data_t timebase;

static void interrupt_capture(int signal_number) {
    (void)signal_number;
    stopped = 1;
}

static void receive(const MIDIPacketList *list, void *context, void *connection) {
    (void)context;
    (void)connection;
    const MIDIPacket *packet = &list->packet[0];
    for (UInt32 i = 0; i < list->numPackets; ++i) {
        for (uint32_t offset = 0; offset < packet->length; offset += 256) {
            Record record;
            memset(&record, 0, sizeof(record));
            record.sequence = __sync_add_and_fetch(&sequence, 1);
            record.timestamp = packet->timeStamp;
            record.received = mach_absolute_time();
            record.source = sourceID;
            record.numer = timebase.numer;
            record.denom = timebase.denom;
            record.length = packet->length - offset > 256 ? 256 : packet->length - offset;
            memcpy(record.bytes, packet->data + offset, record.length);
            // One nonblocking atomic pipe write: a full pipe drops this chunk,
            // and the sequence gap remains observable by the offline parser.
            if (write(channel[1], &record, sizeof(record)) != sizeof(record)) {
                __sync_add_and_fetch(&dropped, 1);
            }
        }
        packet = MIDIPacketNext(packet);
    }
}

static int emit(const Record *record) {
    if (printf("{\"event\":\"midi_packet\",\"sequence\":%llu,"
               "\"source\":{\"uniqueID\":%d},\"packetHostTicks\":\"%llu\","
               "\"receivedHostTicks\":\"%llu\",\"timebaseNumer\":%u,"
               "\"timebaseDenom\":%u,\"byteCount\":%u,\"hex\":\"",
               (unsigned long long)record->sequence, record->source,
               (unsigned long long)record->timestamp,
               (unsigned long long)record->received, record->numer, record->denom,
               record->length) < 0) return -1;
    for (unsigned i = 0; i < record->length; ++i) {
        if (printf("%s%02X", i ? " " : "", record->bytes[i]) < 0) return -1;
    }
    return puts("\"}");
}

static int check(OSStatus status, const char *operation) {
    if (status == noErr) return 0;
    fprintf(stderr, "%s failed: OSStatus %ld\n", operation, (long)status);
    return -1;
}

static int self_test(void) {
    unsigned char bytes[603], storage[2048];
    for (unsigned i = 0; i < sizeof(bytes); ++i) bytes[i] = i % 128;
    bytes[0] = 0xf0;
    bytes[602] = 0xf7;
    MIDIPacketList *list = (MIDIPacketList *)storage;
    MIDIPacket *packet = MIDIPacketListInit(list);
    if (!MIDIPacketListAdd(list, sizeof(storage), packet, 123, sizeof(bytes), bytes)) return 1;
    if (pipe(channel) || fcntl(channel[1], F_SETFL, O_NONBLOCK) < 0) return 1;
    timebase.numer = timebase.denom = 1;
    sourceID = 123;
    receive(list, NULL, NULL);
    for (unsigned i = 0; i < 3; ++i) {
        Record record;
        if (read(channel[0], &record, sizeof(record)) != sizeof(record)) return 1;
        if (record.sequence != i + 1 || record.timestamp != 123 ||
            record.length != (i < 2 ? 256 : 91) ||
            memcmp(record.bytes, bytes + i * 256, record.length)) return 1;
        if (emit(&record) < 0) return 1;
    }
    // Overflow the pipe without consuming: drops must be counted explicitly.
    for (unsigned i = 0; i < 100; ++i) receive(list, NULL, NULL);
    if (!dropped) return 1;
    close(channel[0]);
    close(channel[1]);
    fprintf(stderr, "Long-packet traversal, chunking, and pipe overflow checks passed; no CoreMIDI client created.\n");
    return fflush(stdout) || ferror(stdout) ? 1 : 0;
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--self-test")) return self_test();
    int listOnly = argc == 1 || (argc == 2 && !strcmp(argv[1], "--list"));
    long duration = 0;
    if (!listOnly) {
        char *end;
        if (argc != 4 || strcmp(argv[1], "--source")) {
            fprintf(stderr, "Usage: %s --list | --source UNIQUE_ID SECONDS | --self-test\n", argv[0]);
            return 2;
        }
        errno = 0;
        long value = strtol(argv[2], &end, 10);
        if (errno || *end || !*argv[2] || value < INT32_MIN || value > INT32_MAX) return 2;
        sourceID = (int32_t)value;
        errno = 0;
        duration = strtol(argv[3], &end, 10);
        if (errno || *end || !*argv[3] || duration < 1 || duration > 3600) {
            fprintf(stderr, "Capture duration must be 1..3600 seconds\n");
            return 2;
        }
    }
    MIDIClientRef client = 0;
    MIDIPortRef port = 0;
    MIDIEndpointRef selected = 0;
    int result = 1;
    if (check(MIDIClientCreate(CFSTR("003 PT passive capture"), NULL, NULL, &client),
              "Create MIDI client")) return 1;
    for (ItemCount i = 0; i < MIDIGetNumberOfSources(); ++i) {
        MIDIEndpointRef endpoint = MIDIGetSource(i);
        SInt32 id = 0, offline = 0;
        CFStringRef name = NULL;
        if (check(MIDIObjectGetIntegerProperty(endpoint, kMIDIPropertyUniqueID, &id),
                  "Read source ID")) goto done;
        if (check(MIDIObjectGetStringProperty(endpoint, kMIDIPropertyName, &name),
                  "Read source name")) goto done;
        char text[1024];
        Boolean converted = CFStringGetCString(name, text, sizeof(text), kCFStringEncodingUTF8);
        CFRelease(name);
        if (!converted) {
            fprintf(stderr, "Source name exceeds buffer or cannot be represented\n");
            goto done;
        }
        OSStatus status = MIDIObjectGetIntegerProperty(endpoint, kMIDIPropertyOffline, &offline);
        if (status != kMIDIUnknownProperty && check(status, "Read offline state")) goto done;
        if (listOnly) printf("source_id=%d offline=%d name=%s\n", (int)id, (int)offline, text);
        if (!listOnly && id == sourceID && !offline) {
            if (selected) {
                fprintf(stderr, "Duplicate source IDs; refusing ambiguous capture\n");
                goto done;
            }
            selected = endpoint;
            fprintf(stderr, "Selected source %d: %s\n", (int)id, text);
        }
    }
    if (listOnly) { result = ferror(stdout) ? 1 : 0; goto done; }
    if (!selected) { fprintf(stderr, "Requested source is missing or offline\n"); goto done; }
    if (sizeof(Record) > PIPE_BUF || pipe(channel) ||
        fcntl(channel[1], F_SETFL, O_NONBLOCK) < 0 ||
        mach_timebase_info(&timebase) != KERN_SUCCESS) {
        perror("Initialize nonblocking capture");
        goto done;
    }
    if (check(MIDIInputPortCreate(client, CFSTR("003 passive input"), receive, NULL, &port),
              "Create input port")) goto close_pipe;
    if (check(MIDIPortConnectSource(port, selected, NULL), "Connect source")) goto close_pipe;
    signal(SIGINT, interrupt_capture);
    signal(SIGTERM, interrupt_capture);
    const uint64_t started = mach_absolute_time();
    unsigned char storage[sizeof(Record)];
    size_t used = 0;
    uint64_t lastSequence = 0, observedDrops = 0;
    result = 0;
    while (!stopped) {
        const double elapsed = (double)(mach_absolute_time() - started) *
            timebase.numer / timebase.denom / 1e9;
        if (elapsed >= duration) break;
        struct pollfd p = {channel[0], POLLIN, 0};
        int ready = poll(&p, 1, 100);
        if (ready < 0) {
            if (errno == EINTR) continue;
            perror("poll"); result = 1; break;
        }
        if (!ready) continue;
        ssize_t count = read(channel[0], storage + used, sizeof(storage) - used);
        if (count <= 0) { perror("read"); result = 1; break; }
        used += (size_t)count;
        if (used == sizeof(storage)) {
            Record record;
            memcpy(&record, storage, sizeof(record));
            observedDrops += record.sequence - lastSequence - 1;
            lastSequence = record.sequence;
            if (emit(&record) < 0) { perror("Capture output"); result = 1; break; }
            used = 0;
        }
    }
    if (check(MIDIPortDisconnectSource(port, selected), "Disconnect source")) result = 1;
    if (check(MIDIPortDispose(port), "Dispose input port")) result = 1;
    port = 0;
    // Dispose joins the input port before draining records already captured.
    for (;;) {
        struct pollfd p = {channel[0], POLLIN, 0};
        int ready = poll(&p, 1, 0);
        if (ready < 0) { perror("Drain poll"); result = 1; break; }
        if (!ready) break;
        ssize_t count = read(channel[0], storage + used, sizeof(storage) - used);
        if (count <= 0) { perror("Drain read"); result = 1; break; }
        used += (size_t)count;
        if (used == sizeof(storage)) {
            Record record;
            memcpy(&record, storage, sizeof(record));
            observedDrops += record.sequence - lastSequence - 1;
            lastSequence = record.sequence;
            if (emit(&record) < 0) { perror("Drain output"); result = 1; break; }
            used = 0;
        }
    }
    if (used) { fprintf(stderr, "Partial internal record at shutdown\n"); result = 1; }
    if (printf("{\"event\":\"capture_end\",\"attemptedChunks\":%llu,\"droppedChunks\":%llu}\n",
               (unsigned long long)sequence, (unsigned long long)dropped) < 0) result = 1;
    fprintf(stderr, "Capture ended; dropped chunks=%llu, gaps observed=%llu. "
            "RX only; PT output is not captured.\n",
            (unsigned long long)dropped, (unsigned long long)observedDrops);
    if (dropped) result = 1;
close_pipe:
    if (port && check(MIDIPortDispose(port), "Dispose input port")) result = 1;
    close(channel[0]);
    close(channel[1]);
done:
    if (check(MIDIClientDispose(client), "Dispose MIDI client")) result = 1;
    if (fflush(stdout) || ferror(stdout)) result = 1;
    return result;
}
