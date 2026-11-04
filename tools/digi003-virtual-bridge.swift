#!/usr/bin/env swift
import Foundation
import CoreMIDI
import Darwin

struct BridgeError: Error, CustomStringConvertible {
    let description: String
}
func require(_ condition: Bool, _ message: String) throws {
    if !condition { throw BridgeError(description: message) }
}
func check(_ status: OSStatus, _ operation: String) throws {
    try require(status == noErr, "\(operation): OSStatus \(status)")
}
func log(_ text: String) {
    FileHandle.standardError.write(Data((text + "\n").utf8))
}

enum Control: String, Codable {
    case fader, touch, mute, solo, select, encoder, encoderRing, scribble
}
enum Direction: String, Codable {
    case toLogic, to003, both
}
struct Rule: Codable {
    let control: Control
    let channel: Int
    let direction: Direction
    let digiBytes: [Int]
    let value: Int?

    func mcuTemplate() throws -> [Int] {
        try require((0..<8).contains(channel), "Channel must be 0...7")
        if control == .fader { return [0xe0 + channel, -1, -2] }
        if control == .scribble {
            try require(direction == .to003 && (value == 0 || value == 1),
                        "Scribble rules require to003 and value=row (0 or 1)")
            return [0xf0, 0, 0, 0x66, 0x14, 0x12, channel * 7 + (value ?? 0) * 56]
                + Array((-9 ... -3).reversed()) + [0xf7]
        }
        guard let value, (0...127).contains(value) else {
            throw BridgeError(description: "Non-fader rules require a value in 0...127")
        }
        switch control {
        case .touch: return [0x90, 0x68 + channel, value]
        case .solo: return [0x90, 0x08 + channel, value]
        case .mute: return [0x90, 0x10 + channel, value]
        case .select: return [0x90, 0x18 + channel, value]
        case .encoder:
            try require((1...63).contains(value) || (65...127).contains(value),
                        "Encoder delta must be MCU sign/magnitude: 01...3F or 41...7F")
            try require(direction == .toLogic, "Encoder turns are input only; use encoderRing for feedback")
            return [0xb0, 0x10 + channel, value]
        case .encoderRing:
            try require(direction == .to003, "Encoder-ring feedback is output only")
            return [0xb0, 0x30 + channel, value]
        case .fader, .scribble: preconditionFailure("Handled above")
        }
    }
}
struct Configuration: Codable {
    let schemaVersion: Int
    let hardwareSourceID: Int32
    let hardwareDestinationID: Int32
    let rules: [Rule]
}

// Negative tokens bind variable MIDI data bytes or text cells, never status bytes.
func matches(_ bytes: [Int], _ template: [Int]) -> Bool {
    bytes.count == template.count && zip(bytes, template).allSatisfy {
        $0.1 < 0 ? (0...127).contains($0.0) : $0.0 == $0.1
    }
}
func overlaps(_ a: [Int], _ b: [Int]) -> Bool {
    a.count == b.count && zip(a, b).allSatisfy { $0 == $1 || $0 < 0 || $1 < 0 }
}
func substitute(_ output: [Int], input: [Int], template: [Int]) -> [UInt8] {
    output.map { token in
        UInt8(token >= 0 ? token : input[template.firstIndex(of: token)!])
    }
}

func overlapsInput(_ a: Rule, _ b: Rule) -> Bool {
    if a.control == .fader && b.control == .fader {
        return a.channel == b.channel
    }
    guard a.control == .fader || b.control == .fader else {
        return overlaps(a.digiBytes, b.digiBytes)
    }
    let fader = a.control == .fader ? a : b
    let other = a.control == .fader ? b : a
    guard other.digiBytes.count == 3,
          other.digiBytes[0] == 0xb0,
          other.digiBytes.allSatisfy({ $0 >= 0 }) else { return false }
    let controller = other.digiBytes[1]
    return controller & 7 == fader.channel && controller >> 3 <= 7
}

final class Translator {
    let rules: [(rule: Rule, mcu: [Int])]
    init(_ configuration: Configuration) throws {
        try require(configuration.schemaVersion == 1, "Unsupported mapping schema")
        try require(!configuration.rules.isEmpty && configuration.rules.count <= 4096,
                    "Mapping rules must contain 1...4096 entries")
        rules = try configuration.rules.map { rule in
            let mcu = try rule.mcuTemplate()
            try require(!rule.digiBytes.isEmpty && rule.digiBytes.count <= 4096,
                        "003 message length must be 1...4096")
            try require(rule.digiBytes.allSatisfy { (-9...255).contains($0) },
                        "003 bytes must be 0...255 or a supported placeholder")
            let tokens = rule.digiBytes.filter { $0 < 0 }.sorted()
            let expected = rule.control == .fader ? [-2, -1]
                : rule.control == .scribble ? Array(-9 ... -3) : []
            try require(tokens == expected,
                        "Fader fields require -1/-2; scribbles require -3...-9 once each; others are exact")
            if rule.control == .fader {
                try require(rule.digiBytes == [0xb0, -1, -2],
                            "Digi003 fader rules require B0 cc vv")
            }
            if [.touch, .solo, .mute, .select].contains(rule.control),
               rule.direction != .to003 {
                try require(rule.value == 0 || rule.value == 127,
                            "Input buttons/touch require release=0 or press=127")
            }
            // Validate one complete MIDI message, not concatenated messages or fragments.
            let sample = rule.digiBytes.map { UInt8(max(0, $0)) }
            var parser = Framer()
            let messages = try parser.feed(sample)
            try require(messages == [sample] && parser.pending.isEmpty,
                        "Each 003 template must describe exactly one complete MIDI message")
            return (rule, mcu)
        }
        for (rule, _) in rules where rule.control == .fader && rule.direction != .toLogic {
            for value in [0, 127] {
                try require(rules.contains {
                    $0.rule.control == .touch && $0.rule.channel == rule.channel
                        && $0.rule.direction != .to003 && $0.rule.value == value
                }, "Motor feedback requires verified touch and release input rules for channel \(rule.channel)")
            }
        }
        for i in rules.indices {
            for j in rules.indices where j > i {
                let a = rules[i], b = rules[j]
                if a.rule.direction != .to003 && b.rule.direction != .to003 {
                    try require(!overlapsInput(a.rule, b.rule),
                                "Ambiguous 003 input rules \(i) and \(j)")
                }
                if a.rule.direction != .toLogic && b.rule.direction != .toLogic {
                    try require(!overlaps(a.mcu, b.mcu), "Ambiguous MCU feedback rules \(i) and \(j)")
                }
            }
        }
    }
    func translate(_ message: [UInt8], toLogic: Bool) -> [UInt8]? {
        var input = message.map(Int.init)
        // Normalize note-off and note-on velocity zero to the same MCU release.
        if !toLogic, input.count == 3, input[0] == 0x80 {
            input = [0x90, input[1], 0]
        }
        for (rule, mcu) in rules {
            if toLogic && rule.direction == .to003 { continue }
            if !toLogic && rule.direction == .toLogic { continue }
            if rule.control == .fader {
                if toLogic {
                    guard input.count == 3, input[0] == 0xb0,
                          input[1] & 7 == rule.channel, input[1] >> 3 <= 7,
                          (0...127).contains(input[2]) else { continue }
                    let position10 = (input[2] << 3) | (input[1] >> 3)
                    let position14 = (position10 * 16383 + 511) / 1023
                    return [UInt8(0xe0 + rule.channel), UInt8(position14 & 0x7f),
                            UInt8(position14 >> 7)]
                }
                guard input.count == 3, input[0] == 0xe0 + rule.channel,
                      (0...127).contains(input[1]), (0...127).contains(input[2]) else {
                    continue
                }
                let position14 = (input[2] << 7) | input[1]
                let position10 = (position14 * 1023 + 8191) / 16383
                return [0xb0, ((position10 & 7) << 3) | rule.channel, position10 >> 3]
                    .map(UInt8.init)
            }
            let from = toLogic ? rule.digiBytes : mcu
            if matches(input, from) {
                return substitute(toLogic ? mcu : rule.digiBytes, input: input, template: from)
            }
        }
        return nil
    }
}

struct Framer {
    var pending: [UInt8] = []
    var running: UInt8?
    func length(_ status: UInt8) -> Int {
        if status < 0xf0 { return status & 0xe0 == 0xc0 ? 2 : 3 }
        switch status {
        case 0xf1, 0xf3: return 2
        case 0xf2: return 3
        default: return 1
        }
    }
    mutating func feed(_ bytes: [UInt8]) throws -> [[UInt8]] {
        var messages: [[UInt8]] = []
        for byte in bytes {
            if byte >= 0xf8 { messages.append([byte]); continue }
            if pending.first == 0xf0 {
                if byte == 0xf7 {
                    pending.append(byte); messages.append(pending); pending = []
                } else {
                    try require(byte < 0x80, "Unexpected status inside SysEx")
                    try require(pending.count < 4095, "SysEx exceeds 4096-byte bound")
                    pending.append(byte)
                }
                continue
            }
            if byte >= 0x80 {
                try require(pending.isEmpty, "Status interrupted incomplete MIDI message")
                running = byte < 0xf0 ? byte : nil
                pending = [byte]
                if byte == 0xf0 { continue }
            } else {
                if pending.isEmpty {
                    guard let running else {
                        throw BridgeError(description: "Data byte without running status")
                    }
                    pending = [running]
                }
                pending.append(byte)
            }
            if let status = pending.first, pending.count == length(status) {
                messages.append(pending); pending = []
            }
        }
        return messages
    }
}

// Owned exclusively by Bridge.queue: callbacks never mutate control state.
struct FeedbackState {
    struct Fader {
        var touchKnown = false
        var touched = false
        var unlockAt = 0.0
        var physical: [UInt8]?
        var motor: [UInt8]?
        var motorAt = -Double.infinity
    }
    var faders = Array(repeating: Fader(), count: 8)
    var pending: [String: [UInt8]] = [:]
    var order: [String] = []
    var sent: [String: [UInt8]] = [:]
    var screen = Array(repeating: UInt8(0x20), count: 112)
    var nextSend = 0.0

    func key(_ message: [UInt8]) -> String {
        if message[0] & 0xf0 == 0xe0 { return "f\(message[0] & 7)" }
        if message[0] == 0xf0 { return "lcd\(message[6])" }
        return "\(message[0]):\(message[1])"
    }
    mutating func physical(_ message: [UInt8], now: Double) -> Bool {
        if message.count == 3, message[0] == 0x90, (0x68...0x6f).contains(message[1]) {
            let channel = Int(message[1] - 0x68)
            let down = message[2] != 0
            let changed = !faders[channel].touchKnown || faders[channel].touched != down
            faders[channel].touchKnown = true
            faders[channel].touched = down
            if down {
                // Touch wins immediately; never replay automation received under the hand.
                if changed { faders[channel].physical = nil }
                pending.removeValue(forKey: "f\(channel)")
                order.removeAll { $0 == "f\(channel)" }
                sent.removeValue(forKey: "f\(channel)")
            } else if changed {
                faders[channel].unlockAt = now + 0.150
            }
            return changed
        }
        if message.count == 3, (0xe0...0xe7).contains(message[0]) {
            let channel = Int(message[0] & 7)
            // Suppress only matching recent motor echoes, never relative encoder deltas.
            if !faders[channel].touched, faders[channel].motor == message,
               now - faders[channel].motorAt < 0.250 { return false }
            if faders[channel].physical == message { return false }
            faders[channel].physical = message
            sent.removeValue(forKey: "f\(channel)")
            pending.removeValue(forKey: "f\(channel)")
            order.removeAll { $0 == "f\(channel)" }
        }
        return true
    }
    mutating func enqueue(_ message: [UInt8], now: Double) {
        if message.count == 3, (0xe0...0xe7).contains(message[0]) {
            let channel = Int(message[0] & 7)
            guard faders[channel].touchKnown, !faders[channel].touched,
                  now >= faders[channel].unlockAt else { return }
            if faders[channel].physical == message {
                let id = key(message)
                pending.removeValue(forKey: id)
                order.removeAll { $0 == id }
                return
            }
        }
        let id = key(message)
        if sent[id] == message {
            pending.removeValue(forKey: id)
            order.removeAll { $0 == id }
            return
        }
        if pending[id] == nil { order.append(id) }
        pending[id] = message
    }
    mutating func display(_ message: [UInt8]) throws -> [[UInt8]] {
        try require(message.count >= 9 && Array(message.prefix(6)) == [0xf0, 0, 0, 0x66, 0x14, 0x12]
                    && message.last == 0xf7, "Malformed MCU LCD message")
        let start = Int(message[6])
        let text = Array(message[7..<(message.count - 1)])
        try require(start < 112 && start + text.count <= 112 && text.allSatisfy { $0 < 128 },
                    "MCU LCD write exceeds 112 cells")
        screen.replaceSubrange(start..<(start + text.count), with: text)
        let cells = Set((start..<(start + text.count)).map { $0 / 7 }).sorted()
        return cells.map { cell in
            [0xf0, 0, 0, 0x66, 0x14, 0x12, UInt8(cell * 7)]
                + Array(screen[(cell * 7)..<(cell * 7 + 7)]) + [0xf7]
        }
    }
    mutating func take(now: Double) -> [UInt8]? {
        guard now >= nextSend else { return nil }
        while !order.isEmpty {
            let id = order.removeFirst()
            guard let message = pending.removeValue(forKey: id) else { continue }
            if message[0] & 0xf0 == 0xe0 {
                let channel = Int(message[0] & 7)
                if !faders[channel].touchKnown || faders[channel].touched
                    || now < faders[channel].unlockAt { continue }
            }
            return message
        }
        return nil
    }
    mutating func delivered(_ mcu: [UInt8], byteCount: Int, now: Double) {
        sent[key(mcu)] = mcu
        // One message per timer tick, also limited to a DIN-MIDI-sized byte budget.
        nextSend = now + max(0.010, Double(byteCount) / 3125.0)
        if mcu[0] & 0xf0 == 0xe0 {
            let channel = Int(mcu[0] & 7)
            faders[channel].motor = mcu
            faders[channel].motorAt = now
            faders[channel].physical = nil
        }
    }
}

func endpoint(id: Int32, source: Bool) throws -> MIDIEndpointRef {
    let count = source ? MIDIGetNumberOfSources() : MIDIGetNumberOfDestinations()
    for index in 0..<count {
        let item = source ? MIDIGetSource(index) : MIDIGetDestination(index)
        var candidate: Int32 = 0
        try check(MIDIObjectGetIntegerProperty(item, kMIDIPropertyUniqueID, &candidate), "Read endpoint ID")
        if candidate == id {
            var offline: Int32 = 0
            let status = MIDIObjectGetIntegerProperty(item, kMIDIPropertyOffline, &offline)
            if status != kMIDIUnknownProperty { try check(status, "Read endpoint online state") }
            try require(offline == 0, "Configured endpoint is offline")
            return item
        }
    }
    throw BridgeError(description: "Configured \(source ? "source" : "destination") ID \(id) is unavailable; expose the ASFW MIDI handoff first")
}

func send(_ bytes: [UInt8], source: MIDIEndpointRef?, port: MIDIPortRef,
          destination: MIDIEndpointRef, timestamp: MIDITimeStamp) throws {
    let size = bytes.count + 128
    let storage = UnsafeMutableRawPointer.allocate(byteCount: size, alignment: 16)
    defer { storage.deallocate() }
    let list = storage.bindMemory(to: MIDIPacketList.self, capacity: 1)
    let packet = MIDIPacketListInit(list)
    let added: UnsafeMutablePointer<MIDIPacket>? = bytes.withUnsafeBufferPointer {
        MIDIPacketListAdd(list, size, packet, timestamp, bytes.count, $0.baseAddress!)
    }
    try require(added != nil, "Output packet buffer exhausted")
    try check(source.map { MIDIReceived($0, list) } ?? MIDISend(port, destination, list),
              "Deliver translated MIDI")
}

final class Bridge {
    let translator: Translator
    let queue = DispatchQueue(label: "net.asfw.control-bridge")
    let capacity = DispatchSemaphore(value: 1024)
    var from003 = Framer()
    var fromLogic = Framer()
    var virtualSource: MIDIEndpointRef = 0
    var virtualDestination: MIDIEndpointRef = 0
    var client: MIDIClientRef = 0
    var input: MIDIPortRef = 0
    var output: MIDIPortRef = 0
    var hardwareDestination: MIDIEndpointRef = 0
    var feedback = FeedbackState()
    var timer: DispatchSourceTimer?

    init(_ configuration: Configuration) throws { translator = try Translator(configuration) }
    func start(_ configuration: Configuration) throws {
        let hardwareSource = try endpoint(id: configuration.hardwareSourceID, source: true)
        hardwareDestination = try endpoint(id: configuration.hardwareDestinationID, source: false)
        try check(MIDIClientCreateWithBlock("Digi003 Virtual Bridge" as CFString, &client) { _ in
            log("CoreMIDI setup changed; restart bridge after hardware reconnect.")
        }, "Create client")
        try check(MIDIOutputPortCreate(client, "003 feedback" as CFString, &output), "Create output port")
        try check(MIDISourceCreate(client, "Digi003 Virtual Bridge" as CFString, &virtualSource),
                  "Create virtual source")
        try check(MIDIDestinationCreateWithBlock(client, "Digi003 Virtual Bridge" as CFString,
                                                 &virtualDestination) { [weak self] list, _ in
            self?.receive(list, toLogic: false)
        }, "Create virtual destination")
        try check(MIDIInputPortCreateWithBlock(client, "003 controls" as CFString, &input) { [weak self] list, _ in
            self?.receive(list, toLogic: true)
        }, "Create input port")
        try check(MIDIPortConnectSource(input, hardwareSource, nil), "Connect hardware source")
        let timer = DispatchSource.makeTimerSource(queue: queue)
        timer.schedule(deadline: .now(), repeating: .milliseconds(10))
        timer.setEventHandler { [weak self] in self?.flushFeedback() }
        self.timer = timer
        timer.resume()
    }
    func flushFeedback() {
        let now = ProcessInfo.processInfo.systemUptime
        guard let mcu = feedback.take(now: now) else { return }
        do {
            guard let translated = translator.translate(mcu, toLogic: false) else {
                throw BridgeError(description: "Queued feedback lost its mapping")
            }
            // Send now, not at a future DAW timestamp which could outlive a touch lock.
            try send(translated, source: nil, port: output, destination: hardwareDestination, timestamp: 0)
            feedback.delivered(mcu, byteCount: translated.count, now: now)
        } catch {
            log("FATAL: \(error)")
            exit(1)
        }
    }
    func receive(_ list: UnsafePointer<MIDIPacketList>, toLogic: Bool) {
        let offset = MemoryLayout<MIDIPacketList>.offset(of: \.packet)!
        var packet = UnsafeRawPointer(list).advanced(by: offset).assumingMemoryBound(to: MIDIPacket.self)
        for _ in 0..<list.pointee.numPackets {
            let dataOffset = MemoryLayout<MIDIPacket>.offset(of: \.data)!
            let bytes = Array(UnsafeBufferPointer(
                start: UnsafeRawPointer(packet).advanced(by: dataOffset).assumingMemoryBound(to: UInt8.self),
                count: Int(packet.pointee.length)))
            let timestamp = packet.pointee.timeStamp
            guard capacity.wait(timeout: .now()) == .success else {
                log("FATAL: Bridge queue exhausted; stopping rather than dropping control events.")
                exit(1)
            }
            queue.async { [self] in
                defer { capacity.signal() }
                do {
                    let messages = try toLogic ? from003.feed(bytes) : fromLogic.feed(bytes)
                    for message in messages {
                        let now = ProcessInfo.processInfo.systemUptime
                        if !toLogic {
                            let candidates = message.starts(with: [0xf0, 0, 0, 0x66, 0x14, 0x12])
                                ? try feedback.display(message) : [message]
                            for candidate in candidates {
                                if translator.translate(candidate, toLogic: false) == nil {
                                    log("UNMAPPED MCU feedback: \(candidate)")
                                } else {
                                    let normalized = candidate.count == 3 && candidate[0] == 0x80
                                        ? [0x90, candidate[1], 0] : candidate
                                    feedback.enqueue(normalized, now: now)
                                }
                            }
                            continue
                        }
                        guard let translated = translator.translate(message, toLogic: toLogic) else {
                            log("UNMAPPED \(toLogic ? "003" : "MCU"): "
                                + message.map { String(format: "%02X", $0) }.joined(separator: " "))
                            continue
                        }
                        if !feedback.physical(translated, now: now) { continue }
                        try send(translated, source: toLogic ? virtualSource : nil,
                                 port: output, destination: hardwareDestination, timestamp: timestamp)
                    }
                } catch {
                    log("FATAL: \(error)")
                    exit(1)
                }
            }
            packet = UnsafePointer(MIDIPacketNext(packet))
        }
    }
    func stop() {
        if input != 0 {
            let status = MIDIPortDispose(input)
            if status != noErr { log("Port disposal failed: \(status)") }
        }
        if virtualDestination != 0 {
            let status = MIDIEndpointDispose(virtualDestination)
            if status != noErr { log("Destination disposal failed: \(status)") }
        }
        queue.sync {
            timer?.cancel()
            timer = nil
            // Do not replay pending motor targets during shutdown.
            feedback.pending.removeAll()
            feedback.order.removeAll()
        }
        if output != 0 {
            let status = MIDIPortDispose(output)
            if status != noErr { log("Output port disposal failed: \(status)") }
        }
        if virtualSource != 0 {
            let status = MIDIEndpointDispose(virtualSource)
            if status != noErr { log("Source disposal failed: \(status)") }
        }
        if client != 0 {
            let status = MIDIClientDispose(client)
            if status != noErr { log("Client disposal failed: \(status)") }
        }
    }
}

func selfTest() throws {
    var state = FeedbackState()
    let target: [UInt8] = [0xe0, 1, 2]
    state.enqueue(target, now: 0)
    try require(state.pending.isEmpty, "Unknown startup touch state locks motor")
    try require(state.physical([0x90, 0x68, 0], now: 0), "Initial release establishes touch state")
    state.enqueue(target, now: 1)
    try require(state.physical([0x90, 0x68, 127], now: 1), "Touch edge")
    try require(state.pending.isEmpty && state.take(now: 1) == nil, "Touch cancels queued motor")
    for i in 0..<10000 {
        state.enqueue([0xe0, UInt8(i & 127), 3], now: 1.1)
    }
    try require(state.pending.isEmpty, "No automation buffered while touched")
    try require(!state.physical([0x90, 0x68, 127], now: 1.2), "Touch duplicate")
    try require(state.physical([0xe0, 7, 8], now: 1.2), "Movement under touch")
    try require(!state.physical([0xe0, 7, 8], now: 1.2), "Movement duplicate")
    try require(state.physical([0x90, 0x68, 0], now: 2), "Release edge")
    state.enqueue(target, now: 2.149)
    try require(state.pending.isEmpty, "Release debounce blocks motors")
    state.enqueue(target, now: 2.150)
    try require(state.pending.count == 1, "Release debounce unlocks exactly at 150 ms")
    state.enqueue(target, now: 2.151)
    try require(state.take(now: 2.151) == target, "Fresh post-debounce motor")
    state.delivered(target, byteCount: 10, now: 2.151)
    try require(!state.physical(target, now: 2.2), "Motor echo suppression")
    try require(state.physical(target, now: 2.5), "Echo window expires")
    try require(state.physical([0x90, 0x68, 127], now: 3), "New touch")
    try require(state.physical(target, now: 3), "Real movement during touch must not be suppressed")
    var displayState = FeedbackState()
    for i in 0..<10000 {
        displayState.enqueue([0xb0, 0x30, UInt8(i & 127)], now: 1)
    }
    try require(displayState.pending.count == 1 && displayState.order.count == 1,
                "Ring flood must coalesce to one pending value")
    let ring = displayState.take(now: 1)!
    try require(ring == [0xb0, 0x30, 15], "Newest ring wins")
    displayState.delivered(ring, byteCount: 100, now: 1)
    displayState.enqueue([0xb0, 0x31, 1], now: 1)
    try require(displayState.take(now: 1.031) == nil, "Byte budget throttles")
    try require(displayState.take(now: 1.033) == [0xb0, 0x31, 1], "Byte budget resumes")
    displayState.enqueue(ring, now: 2)
    try require(displayState.pending.isEmpty, "Delivered ring value is cached")
    var echoBoundary = FeedbackState()
    _ = echoBoundary.physical([0x90, 0x68, 0], now: 0)
    echoBoundary.delivered(target, byteCount: 5, now: 1)
    try require(!echoBoundary.physical(target, now: 1.249), "Echo window before boundary")
    try require(echoBoundary.physical(target, now: 1.250), "Echo window ends at 250 ms")
    let lcd = try displayState.display([0xf0, 0, 0, 0x66, 0x14, 0x12, 6, 65, 66, 0xf7])
    try require(lcd.count == 2 && lcd[0][13] == 65 && lcd[1][7] == 66,
                "LCD partial write crosses strip boundary")
    let row2 = try displayState.display([0xf0, 0, 0, 0x66, 0x14, 0x12, 111, 67, 0xf7])
    try require(row2[0][6] == 105 && row2[0][13] == 67, "Second LCD row")
    let scribble = Rule(control: .scribble, channel: 0, direction: .to003,
                        digiBytes: [0xf0, 0x7d, -3, -4, -5, -6, -7, -8, -9, 0xf7], value: 0)
    let displayTranslator = try Translator(Configuration(
        schemaVersion: 1, hardwareSourceID: 0, hardwareDestinationID: 0, rules: [scribble]))
    try require(displayTranslator.translate(lcd[0], toLogic: false)
                == [0xf0, 0x7d, 32, 32, 32, 32, 32, 32, 65, 0xf7], "LCD verified-template substitution")
    var flood = FeedbackState()
    for i in 0..<10000 {
        let text = [UInt8](repeating: UInt8(i & 127), count: 112)
        for update in try flood.display([0xf0, 0, 0, 0x66, 0x14, 0x12, 0] + text + [0xf7]) {
            flood.enqueue(update, now: 0)
        }
        for strip in 0..<8 { flood.enqueue([0xb0, UInt8(0x30 + strip), UInt8(i & 127)], now: 0) }
    }
    try require(flood.pending.count == 24 && flood.order.count == 24,
                "Full LCD/ring flood remains bounded at 24 targets")
    try require(flood.pending["lcd0"]?[7] == 15 && flood.pending["lcd105"]?[13] == 15,
                "Full display flood retains latest text")
    do {
        _ = try flood.display([0xf0, 0, 0, 0x66, 0x14, 0x12, 111, 1, 2, 0xf7])
        throw BridgeError(description: "LCD overflow accepted")
    } catch let error as BridgeError {
        try require(error.description.contains("112"), "LCD bound rejection")
    }
    // Captured Digi003 fader and touch messages.
    let fader = Rule(control: .fader, channel: 0, direction: .both,
                     digiBytes: [0xb0, -1, -2], value: nil)
    let encoder = Rule(control: .encoder, channel: 7, direction: .toLogic,
                       digiBytes: [0xb0, 0x01, 0x01], value: 0x41)
    let touchRules = [0, 127].map {
        Rule(control: .touch, channel: 0, direction: .toLogic,
             digiBytes: [0x90, 0x03, $0 == 0 ? 0 : 0x40], value: $0)
    }
    let config = Configuration(schemaVersion: 1, hardwareSourceID: 0, hardwareDestinationID: 0,
                               rules: [fader, encoder] + touchRules)
    do {
        _ = try Translator(Configuration(schemaVersion: 1, hardwareSourceID: 0,
                                         hardwareDestinationID: 0, rules: [fader]))
        throw BridgeError(description: "Motor mapping without touch rules accepted")
    } catch let error as BridgeError {
        try require(error.description.contains("touch"), "Motor mapping requires touch protection")
    }
    let translator = try Translator(config)
    for position10 in 0...1023 {
        let digi: [UInt8] = [0xb0, UInt8((position10 & 7) << 3),
                             UInt8(position10 >> 3)]
        let position14 = (position10 * 16383 + 511) / 1023
        let mcu: [UInt8] = [0xe0, UInt8(position14 & 0x7f), UInt8(position14 >> 7)]
        try require(translator.translate(digi, toLogic: true) == mcu, "003 10-bit fader to MCU")
        try require(translator.translate(mcu, toLogic: false) == digi, "MCU fader to 003 10-bit")
    }
    for position14 in 0..<16384 {
        let mcu: [UInt8] = [0xe0, UInt8(position14 & 0x7f), UInt8(position14 >> 7)]
        guard let digi = translator.translate(mcu, toLogic: false),
              let roundTrip = translator.translate(digi, toLogic: true) else {
            throw BridgeError(description: "Fader scale conversion rejected a valid MCU position")
        }
        let returned = Int(roundTrip[1]) | (Int(roundTrip[2]) << 7)
        try require(abs(returned - position14) <= 8, "14-bit fader quantization error")
    }
    var eightFaderRules: [Rule] = []
    for channel in 0..<8 {
        eightFaderRules.append(Rule(control: .fader, channel: channel, direction: .both,
                                    digiBytes: [0xb0, -1, -2], value: nil))
        for touched in [false, true] {
            eightFaderRules.append(Rule(
                control: .touch, channel: channel, direction: .toLogic,
                digiBytes: [0x90, 0x03, (touched ? 0x40 : 0) | channel],
                value: touched ? 127 : 0))
        }
    }
    let eightFaderTranslator = try Translator(Configuration(
        schemaVersion: 1, hardwareSourceID: 0, hardwareDestinationID: 0,
        rules: eightFaderRules))
    for channel in 0..<8 {
        for position10 in 0...1023 {
            let digi: [UInt8] = [0xb0, UInt8(((position10 & 7) << 3) | channel),
                                 UInt8(position10 >> 3)]
            let position14 = (position10 * 16383 + 511) / 1023
            let mcu: [UInt8] = [UInt8(0xe0 + channel), UInt8(position14 & 0x7f),
                                UInt8(position14 >> 7)]
            try require(eightFaderTranslator.translate(digi, toLogic: true) == mcu,
                        "Per-channel Digi003 fader mapping")
            try require(eightFaderTranslator.translate(mcu, toLogic: false) == digi,
                        "Per-channel MCU motor mapping")
        }
    }
    for channel in 0..<8 {
        for (control, base) in [(Control.touch, 0x68), (.solo, 0x08), (.mute, 0x10), (.select, 0x18)] {
            for value in [0, 127] {
                let rule = Rule(control: control, channel: channel, direction: .both,
                                digiBytes: [0x90, channel, value], value: value)
                try require(try rule.mcuTemplate() == [0x90, base + channel, value], "MCU note table")
                let buttonTranslator = try Translator(Configuration(
                    schemaVersion: 1, hardwareSourceID: 0, hardwareDestinationID: 0, rules: [rule]))
                let digi = rule.digiBytes.map { UInt8($0) }
                let mcu: [UInt8] = [0x90, UInt8(base + channel), UInt8(value)]
                try require(buttonTranslator.translate(digi, toLogic: true) == mcu, "Button forward")
                try require(buttonTranslator.translate(mcu, toLogic: false) == digi, "Button reverse")
                if value == 0 {
                    try require(buttonTranslator.translate([0x80, UInt8(base + channel), 64],
                                                           toLogic: false) == digi, "Note-off release")
                }
            }
        }
    }
    try require(translator.translate([0xb0, 1, 1], toLogic: true) == [0xb0, 0x17, 0x41], "Encoder sign")
    try require(translator.translate([0xb0, 0x17, 0x41], toLogic: false) == nil, "No turn feedback")
    try require(translator.translate([0x90, 0, 127], toLogic: true) == nil, "Reject unmapped")
    var parser = Framer()
    try require(try parser.feed([0x90, 1]) == [], "Split message")
    try require(try parser.feed([127, 2, 0, 0xf0, 0x7d]) == [[0x90, 1, 127], [0x90, 2, 0]], "Running status")
    try require(try parser.feed([0xf8, 1, 0xf7]) == [[0xf8], [0xf0, 0x7d, 1, 0xf7]], "Fragmented SysEx/realtime")
    do {
        var invalid = Framer()
        _ = try invalid.feed([0xf0, 0x7d] + Array(repeating: 1, count: 4096))
        throw BridgeError(description: "Oversized SysEx was accepted")
    } catch let error as BridgeError {
        try require(error.description.contains("bound"), "Expected SysEx bound rejection")
    }
    do {
        _ = try Translator(Configuration(schemaVersion: 1, hardwareSourceID: 0,
                                         hardwareDestinationID: 0, rules: [fader, fader] + touchRules))
        throw BridgeError(description: "Duplicate rule was accepted")
    } catch let error as BridgeError {
        try require(error.description.contains("Ambiguous"), "Expected ambiguity rejection")
    }
    var client: MIDIClientRef = 0
    try check(MIDIClientCreateWithBlock("Bridge local test" as CFString, &client, nil), "Test client")
    defer { MIDIClientDispose(client) }
    var fakeHardware: MIDIEndpointRef = 0
    try check(MIDISourceCreate(client, "Synthetic hardware" as CFString, &fakeHardware), "Test source")
    defer { MIDIEndpointDispose(fakeHardware) }
    let gotFeedback = DispatchSemaphore(value: 0)
    var fakeFeedback: MIDIEndpointRef = 0
    try check(MIDIDestinationCreateWithBlock(client, "Synthetic feedback" as CFString, &fakeFeedback) { list, _ in
        let packet = list.pointee.packet
        if packet.length == 3 {
            let bytes = withUnsafeBytes(of: packet.data) { Array($0.prefix(3)) }
            if bytes == [0xb0, 0, 4] { gotFeedback.signal() }
        }
    }, "Test feedback destination")
    defer { MIDIEndpointDispose(fakeFeedback) }
    var sourceID: Int32 = 0, destinationID: Int32 = 0
    try check(MIDIObjectGetIntegerProperty(fakeHardware, kMIDIPropertyUniqueID, &sourceID), "Test source ID")
    try check(MIDIObjectGetIntegerProperty(fakeFeedback, kMIDIPropertyUniqueID, &destinationID), "Test destination ID")
    let localConfig = Configuration(schemaVersion: 1, hardwareSourceID: sourceID,
                                    hardwareDestinationID: destinationID, rules: [fader] + touchRules)
    let bridge = try Bridge(localConfig)
    defer { bridge.stop() }
    try bridge.start(localConfig)
    let gotControl = DispatchSemaphore(value: 0)
    let gotRelease = DispatchSemaphore(value: 0)
    var hostInput: MIDIPortRef = 0
    try check(MIDIInputPortCreateWithBlock(client, "Synthetic Logic input" as CFString, &hostInput) { list, _ in
        let packet = list.pointee.packet
        if packet.length == 3 {
            let bytes = withUnsafeBytes(of: packet.data) { Array($0.prefix(3)) }
            if bytes == [0xe0, 127, 127] { gotControl.signal() }
            if bytes == [0x90, 0x68, 0] { gotRelease.signal() }
        }
    }, "Test host input")
    defer { MIDIPortDispose(hostInput) }
    try check(MIDIPortConnectSource(hostInput, bridge.virtualSource, nil), "Connect test host")
    var hostOutput: MIDIPortRef = 0
    try check(MIDIOutputPortCreate(client, "Synthetic Logic output" as CFString, &hostOutput), "Test host output")
    defer { MIDIPortDispose(hostOutput) }
    try send([0xb0, 0x38, 0x7f], source: fakeHardware, port: 0, destination: 0, timestamp: 0)
    try require(gotControl.wait(timeout: .now() + 3) == .success, "Virtual 003-to-Logic receive timeout")
    try send([0x90, 0x03, 0], source: fakeHardware, port: 0, destination: 0, timestamp: 0)
    try require(gotRelease.wait(timeout: .now() + 3) == .success, "Initial release delivery")
    Thread.sleep(forTimeInterval: 0.170)
    try send([0xe0, 3, 4], source: nil, port: hostOutput,
             destination: bridge.virtualDestination, timestamp: 0)
    try require(gotFeedback.wait(timeout: .now() + 3) == .success, "Virtual Logic-to-003 receive timeout")
    print("Touch/debounce/echo locks, 10,000-update coalescing, pacing, LCD templates, all 1,024 Digi003 positions per strip, all 16,384 MCU positions, MCU framing and virtual CoreMIDI round-trip passed.")
}

do {
    let args = Array(CommandLine.arguments.dropFirst())
    if args == ["--self-test"] {
        try selfTest()
    } else if args == ["--help"] {
        print("Usage: digi003-virtual-bridge --mapping verified-mapping.json | --self-test\n"
            + "Foreground user-space daemon; Ctrl-C/SIGTERM stops. No mapping is supplied for the unverified 003 protocol.")
    } else {
        try require(args.count == 2 && args[0] == "--mapping", "Use --mapping PATH, --self-test, or --help")
        let configuration = try JSONDecoder().decode(Configuration.self, from: Data(contentsOf: URL(fileURLWithPath: args[1])))
        let bridge = try Bridge(configuration)
        defer { bridge.stop() }
        try bridge.start(configuration)
        signal(SIGINT, SIG_IGN); signal(SIGTERM, SIG_IGN)
        let signals = [SIGINT, SIGTERM].map { number -> DispatchSourceSignal in
            let source = DispatchSource.makeSignalSource(signal: number, queue: .main)
            source.setEventHandler { CFRunLoopStop(CFRunLoopGetMain()) }
            source.resume()
            return source
        }
        log("Digi003 Virtual Bridge ready. Configure Logic's Mackie Control input/output to this pair.")
        CFRunLoopRun()
        signals.forEach { $0.cancel() }
    }
} catch {
    log("ERROR: \(error)")
    exit(1)
}
