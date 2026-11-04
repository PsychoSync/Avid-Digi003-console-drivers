#!/usr/bin/env swift
import Foundation
import CoreMIDI
import Darwin

struct LoggerError: Error, CustomStringConvertible {
    let description: String
}

func check(_ status: OSStatus, _ operation: String) throws {
    if status != noErr { throw LoggerError(description: "\(operation): OSStatus \(status)") }
}

func diagnostic(_ text: String) {
    FileHandle.standardError.write(Data((text + "\n").utf8))
}

struct Source: Codable {
    let endpoint: MIDIEndpointRef
    let uniqueID: Int32
    let name: String
    let offline: Bool
}

func sources() throws -> [Source] {
    try (0..<MIDIGetNumberOfSources()).map { index in
        let endpoint = MIDIGetSource(index)
        guard endpoint != 0 else {
            throw LoggerError(description: "Source disappeared during enumeration; restart logger.")
        }
        var name: Unmanaged<CFString>?
        try check(MIDIObjectGetStringProperty(endpoint, kMIDIPropertyDisplayName, &name),
                  "Read source display name")
        var uniqueID: Int32 = 0
        try check(MIDIObjectGetIntegerProperty(endpoint, kMIDIPropertyUniqueID, &uniqueID),
                  "Read source unique ID")
        var offline: Int32 = 0
        let status = MIDIObjectGetIntegerProperty(endpoint, kMIDIPropertyOffline, &offline)
        if status != kMIDIUnknownProperty { try check(status, "Read source offline state") }
        return Source(endpoint: endpoint, uniqueID: uniqueID,
                      name: name?.takeRetainedValue() as String? ?? "<unnamed>",
                      offline: offline != 0)
    }
}

struct PacketRecord: Encodable {
    let schemaVersion = 1
    let event = "midi_packet"
    let sequence: UInt64
    let source: Source
    let receivedUTC: String
    let receivedHostTicks: String
    let packetHostTicks: String
    let byteCount: Int
    let hex: String
}

func packetBytes(_ packet: UnsafePointer<MIDIPacket>) -> Data {
    let offset = MemoryLayout<MIDIPacket>.offset(of: \.data)!
    return Data(bytes: UnsafeRawPointer(packet).advanced(by: offset),
                count: Int(packet.pointee.length))
}

func forEachPacket(_ list: UnsafePointer<MIDIPacketList>,
                   _ body: (MIDITimeStamp, Data) -> Void) {
    let offset = MemoryLayout<MIDIPacketList>.offset(of: \.packet)!
    var packet = UnsafeRawPointer(list).advanced(by: offset)
        .assumingMemoryBound(to: MIDIPacket.self)
    for _ in 0..<list.pointee.numPackets {
        body(packet.pointee.timeStamp, packetBytes(packet))
        packet = UnsafePointer(MIDIPacketNext(packet))
    }
}

func record(sequence: UInt64, source: Source, timestamp: MIDITimeStamp,
            receivedTicks: UInt64, receivedUTC: String, bytes: Data) -> PacketRecord {
    PacketRecord(sequence: sequence, source: source, receivedUTC: receivedUTC,
                 receivedHostTicks: String(receivedTicks), packetHostTicks: String(timestamp),
                 byteCount: bytes.count,
                 hex: bytes.map { String(format: "%02X", $0) }.joined(separator: " "))
}

func selfTest() throws {
    let encoder = JSONEncoder()
    let testSource = Source(endpoint: 0, uniqueID: 123, name: "test", offline: false)
    let testBytes = Data([0xf0, 0x7d, 0x01, 0xf8, 0xf7])
    let encoded = try encoder.encode(record(sequence: 1, source: testSource, timestamp: 0,
                                           receivedTicks: 42, receivedUTC: "test", bytes: testBytes))
    guard let json = try JSONSerialization.jsonObject(with: encoded) as? [String: Any],
          json["hex"] as? String == "F0 7D 01 F8 F7",
          json["byteCount"] as? Int == 5,
          json["packetHostTicks"] as? String == "0" else {
        throw LoggerError(description: "Packet schema test failed")
    }
    var client: MIDIClientRef = 0
    try check(MIDIClientCreateWithBlock("003 logger self-test" as CFString, &client, nil),
              "Create self-test client")
    defer { MIDIClientDispose(client) }
    var virtualSource: MIDIEndpointRef = 0
    try check(MIDISourceCreate(client, "003 logger test source" as CFString, &virtualSource),
              "Create virtual test source")
    defer { MIDIEndpointDispose(virtualSource) }
    let received = DispatchSemaphore(value: 0)
    let lock = NSLock()
    var captured = Data()
    var port: MIDIPortRef = 0
    try check(MIDIInputPortCreateWithBlock(client, "test input" as CFString, &port) { list, _ in
        forEachPacket(list) { _, bytes in
            lock.lock()
            captured.append(bytes)
            lock.unlock()
            received.signal()
        }
    }, "Create self-test input")
    defer { MIDIPortDispose(port) }
    try check(MIDIPortConnectSource(port, virtualSource, nil), "Connect virtual test source")
    // Exercise pointer traversal with two packets and a SysEx larger than the tuple's 256 bytes.
    let note: [UInt8] = [0x90, 0x01, 0x7f]
    let sysex: [UInt8] = [0xf0, 0x7d] + Array(repeating: 0x01, count: 300) + [0xf7]
    let storage = UnsafeMutableRawPointer.allocate(byteCount: 1024, alignment: 16)
    defer { storage.deallocate() }
    let list = storage.bindMemory(to: MIDIPacketList.self, capacity: 1)
    var packet = MIDIPacketListInit(list)
    for bytes in [note, sysex] {
        let added: UnsafeMutablePointer<MIDIPacket>? = bytes.withUnsafeBufferPointer {
            MIDIPacketListAdd(list, 1024, packet, 0, bytes.count, $0.baseAddress!)
        }
        guard let added else { throw LoggerError(description: "Test packet buffer exhausted") }
        packet = added
    }
    var direct = Data()
    forEachPacket(UnsafePointer(list)) { _, bytes in direct.append(bytes) }
    guard direct == Data(note + sysex) else {
        throw LoggerError(description: "Variable-length packet traversal failed")
    }
    try check(MIDIReceived(virtualSource, list), "Send virtual test packets")
    let deadline = Date().addingTimeInterval(3)
    while Date() < deadline {
        lock.lock()
        let complete = captured == Data(note + sysex)
        lock.unlock()
        if complete {
            print("Schema, long SysEx, multi-packet traversal, and virtual CoreMIDI receive tests passed.")
            return
        }
        _ = received.wait(timeout: .now() + 0.05)
    }
    throw LoggerError(description: "Virtual CoreMIDI receive test timed out or bytes differed")
}

func run() throws {
    let args = Array(CommandLine.arguments.dropFirst())
    if args == ["--help"] {
        print("""
        Usage: swift tools/digi003-midi-logger.swift [--list | --source ID ... | --self-test]
        Default: listen to every online source whose display name contains 003 or Digidesign.
        --source ID selects an exact CoreMIDI unique ID; repeat for multiple sources.
        JSONL packets go to stdout; diagnostics go to stderr. Ctrl-C stops capture.
        Does not create a 003 endpoint, access raw FireWire, or send hardware MIDI messages.
        Endpoints are selected at startup; restart after reconnecting or adding endpoints.
        """)
        return
    }
    if args == ["--self-test"] { try selfTest(); return }
    var ids = Set<Int32>()
    if args != ["--list"] {
        var index = 0
        while index < args.count {
            guard args[index] == "--source", index + 1 < args.count,
                  let id = Int32(args[index + 1]) else {
                throw LoggerError(description: "Invalid arguments; use --help.")
            }
            ids.insert(id)
            index += 2
        }
    }
    var client: MIDIClientRef = 0
    try check(MIDIClientCreateWithBlock("Digi003 MIDI logger" as CFString, &client) { _ in
        diagnostic("CoreMIDI setup notification: endpoints may have changed; restart capture if needed.")
    }, "Create MIDI client")
    defer {
        let status = MIDIClientDispose(client)
        if status != noErr { diagnostic("Dispose MIDI client: OSStatus \(status)") }
    }
    let available = try sources()
    if args == ["--list"] {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        FileHandle.standardOutput.write(try encoder.encode(available))
        print()
        return
    }
    let selected = available.filter {
        !$0.offline && (ids.isEmpty
            ? $0.name.range(of: "003|digidesign", options: [.regularExpression, .caseInsensitive]) != nil
            : ids.contains($0.uniqueID))
    }
    let missing = ids.subtracting(selected.map(\.uniqueID))
    guard !selected.isEmpty, missing.isEmpty else {
        throw LoggerError(description:
            "No matching online 003 source, or requested IDs unavailable: \(missing.sorted()). "
            + "Run --list. The ASFW console-MIDI handoff must expose a CoreMIDI source first; "
            + "no unrelated endpoint was selected.")
    }
    let output = DispatchQueue(label: "net.asfw.digi003-midi-log")
    let capacity = DispatchSemaphore(value: 4096)
    let formatter = ISO8601DateFormatter()
    formatter.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
    let encoder = JSONEncoder()
    encoder.outputFormatting = [.sortedKeys, .withoutEscapingSlashes]
    var sequence: UInt64 = 0
    var ports: [MIDIPortRef] = []
    defer {
        for port in ports {
            let status = MIDIPortDispose(port)
            if status != noErr { diagnostic("Dispose input port: OSStatus \(status)") }
        }
        output.sync {}
    }
    for source in selected {
        var port: MIDIPortRef = 0
        try check(MIDIInputPortCreateWithBlock(client, source.name as CFString, &port) { list, _ in
            let ticks = mach_absolute_time()
            let date = Date()
            forEachPacket(list) { timestamp, bytes in
                guard capacity.wait(timeout: .now()) == .success else {
                    diagnostic("FATAL: 4096-packet output backlog exhausted; capture incomplete. Stopping.")
                    Darwin.exit(1)
                }
                output.async {
                    defer { capacity.signal() }
                    sequence += 1
                    let item = record(sequence: sequence, source: source, timestamp: timestamp,
                                      receivedTicks: ticks, receivedUTC: formatter.string(from: date),
                                      bytes: bytes)
                    do {
                        var data = try encoder.encode(item)
                        data.append(0x0a)
                        try FileHandle.standardOutput.write(contentsOf: data)
                    } catch {
                        diagnostic("FATAL: Cannot write capture: \(error)")
                        Darwin.exit(1)
                    }
                }
            }
        }, "Create input port for \(source.name)")
        ports.append(port)
        try check(MIDIPortConnectSource(port, source.endpoint, nil), "Connect \(source.name)")
        diagnostic("Listening: \(source.name), unique ID \(source.uniqueID)")
    }
    signal(SIGINT, SIG_IGN)
    signal(SIGTERM, SIG_IGN)
    let interrupt = DispatchSource.makeSignalSource(signal: SIGINT, queue: .main)
    let terminate = DispatchSource.makeSignalSource(signal: SIGTERM, queue: .main)
    for signalSource in [interrupt, terminate] {
        signalSource.setEventHandler { CFRunLoopStop(CFRunLoopGetMain()) }
        signalSource.resume()
    }
    diagnostic("Move one control at a time; stdout contains raw CoreMIDI packets, not decoded events.")
    CFRunLoopRun()
    interrupt.cancel()
    terminate.cancel()
}

do {
    try run()
} catch {
    diagnostic("ERROR: \(error)")
    exit(1)
}
