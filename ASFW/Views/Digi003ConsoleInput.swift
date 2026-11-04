import Foundation
import IOKit

/// Decoded physical console input relevant to the Surface Lab.
/// Mirrors `ASFWDriver/Audio/Wire/Digi003/Digi003SurfaceInput.hpp`.
nonisolated enum Digi003SurfaceInputEvent: Equatable, Sendable {
    case faderPosition(channel: Int, value: Int)
    case faderTouch(channel: Int, touched: Bool)
    case other
}

/// Byte-stream framing for console input. Native `90 03 00` (fader-1 release)
/// must not be normalized like a MIDI Note Off, so this is a dedicated parser.
nonisolated struct Digi003SurfaceInputDecoder: Sendable {
    private var status: UInt8 = 0
    private var needed = 0
    private var data: [UInt8] = []
    private var inSysEx = false

    mutating func reset() { self = Digi003SurfaceInputDecoder() }

    /// Slot word `0x80 AA BB Ln`: L == 7 (trailer bits 7..5), n valid bytes in order AA, BB.
    static func bytes(fromReceiveWord word: UInt32) -> [UInt8]? {
        let trailer = word & 0xFF
        guard trailer >> 5 == 7 else { return [] }
        let count = Int(trailer & 31)
        guard word >> 24 == 0x80, count <= 2 else { return nil }
        return Array([UInt8(truncatingIfNeeded: word >> 16),
                      UInt8(truncatingIfNeeded: word >> 8)].prefix(count))
    }

    static func decode(_ message: [UInt8]) -> Digi003SurfaceInputEvent? {
        guard message.count == 3, message[1] < 0x80, message[2] < 0x80 else { return nil }
        if message[0] == 0x90 {
            let row = message[1] & 0x1F
            let column = Int(message[2] & 0x1F)
            if row == 3, column < 8 {
                return .faderTouch(channel: column, touched: message[2] & 0x40 != 0)
            }
            return .other
        }
        guard message[0] == 0xB0 else { return nil }
        let cc = message[1]
        if cc < 0x40 {
            return .faderPosition(channel: Int(cc & 7),
                                  value: (Int(message[2]) << 3) | Int((cc >> 3) & 7))
        }
        return cc < 0x60 ? .other : nil
    }

    mutating func feed(_ byte: UInt8) -> Digi003SurfaceInputEvent? {
        if byte >= 0xF8 {
            if byte == 0xFF { reset() }
            return nil
        }
        if inSysEx {
            if byte == 0xF7 { inSysEx = false }
            if byte & 0x80 == 0 || byte == 0xF7 { return nil }
            reset()
        }
        if byte & 0x80 != 0 {
            status = byte
            data.removeAll(keepingCapacity: true)
            inSysEx = byte == 0xF0
            needed = byte < 0xF0 ? ((byte & 0xE0) == 0xC0 ? 1 : 2)
                : (byte == 0xF1 || byte == 0xF3) ? 1 : byte == 0xF2 ? 2 : 0
            return nil
        }
        guard needed > 0 else { return nil }
        data.append(byte)
        guard data.count == needed else { return nil }
        let message = [status] + data
        data.removeAll(keepingCapacity: true)
        if status >= 0xF0 { needed = 0 }
        return message.count == 3 ? Self.decode(message) : nil
    }

    mutating func feed(word: UInt32) -> [Digi003SurfaceInputEvent] {
        guard let bytes = Self.bytes(fromReceiveWord: word) else {
            reset()
            return []
        }
        return bytes.compactMap { feed($0) }
    }
}

/// One selector-1018 page (`Digi003ConsoleCapture.hpp`, version 1, 3120 bytes).
nonisolated struct Digi003ConsoleCapturePage: Sendable {
    struct Record: Sendable {
        let sequence: UInt64
        let streamToken: UInt64
        let bindingGeneration: UInt64
        let timelineEpoch: UInt64
        let sampleRate: UInt32
        let dbc: UInt8
        let words: [UInt32]
    }

    static let version: UInt32 = 1
    static let headerSize = 48
    static let recordSize = 128
    static let maximumRecords = 24
    static let size = headerSize + recordSize * maximumRecords

    let latestSequence: UInt64
    let contentionDrops: UInt64
    let records: [Record]

    init?(_ bytes: UnsafeRawBufferPointer) {
        guard bytes.count == Self.size,
              Self.u32(bytes, 0) == Self.version else { return nil }
        let count = Int(Self.u32(bytes, 4))
        guard count <= Self.maximumRecords else { return nil }
        latestSequence = Self.u64(bytes, 16)
        contentionDrops = Self.u64(bytes, 40)
        records = (0..<count).compactMap { index in
            let base = Self.headerSize + index * Self.recordSize
            let frames = Int(bytes[base + 63])
            guard frames <= 16 else { return nil }
            return Record(sequence: Self.u64(bytes, base),
                          streamToken: Self.u64(bytes, base + 8),
                          bindingGeneration: Self.u64(bytes, base + 16),
                          timelineEpoch: Self.u64(bytes, base + 24),
                          sampleRate: Self.u32(bytes, base + 56),
                          dbc: bytes[base + 62],
                          words: (0..<frames).map { Self.u32(bytes, base + 64 + $0 * 4) })
        }
    }

    static func request(after sequence: UInt64) -> [UInt8] {
        var bytes = [UInt8](repeating: 0, count: 16)
        withUnsafeBytes(of: version.littleEndian) { bytes.replaceSubrange(0..<4, with: $0) }
        withUnsafeBytes(of: sequence.littleEndian) { bytes.replaceSubrange(8..<16, with: $0) }
        return bytes
    }

    private static func u32(_ b: UnsafeRawBufferPointer, _ o: Int) -> UInt32 {
        UInt32(littleEndian: b.loadUnaligned(fromByteOffset: o, as: UInt32.self))
    }

    private static func u64(_ b: UnsafeRawBufferPointer, _ o: Int) -> UInt64 {
        UInt64(littleEndian: b.loadUnaligned(fromByteOffset: o, as: UInt64.self))
    }
}

/// Read-only follower of the driver's console-input capture ring (selector 1018).
/// It sends nothing to the 003; it only decodes what the console already reports
/// while its stream runs. The 003 has no recovered "report fader positions"
/// request, so a fader's position is learned the first time it is touched or moved.
nonisolated final class Digi003ConsoleInputMonitor: @unchecked Sendable {
    enum Status: Equatable, Sendable {
        case waiting
        case receiving
        case failed(String)
    }

    typealias Handler = @Sendable ([Digi003SurfaceInputEvent], Status) -> Void

    private let connection: io_connect_t
    private let handler: Handler
    private let lock = NSLock()
    private var running = false

    init(connection: io_connect_t, handler: @escaping Handler) {
        self.connection = connection
        self.handler = handler
    }

    func start() {
        lock.lock()
        defer { lock.unlock() }
        guard !running else { return }
        running = true
        let thread = Thread { [self] in run() }
        thread.name = "Digi003ConsoleInputMonitor"
        thread.qualityOfService = .userInitiated
        thread.start()
    }

    func stop() {
        lock.lock()
        running = false
        lock.unlock()
    }

    private var isRunning: Bool {
        lock.lock()
        defer { lock.unlock() }
        return running
    }

    private func run() {
        var decoder = Digi003SurfaceInputDecoder()
        var cursor: UInt64 = 0
        var drops: UInt64?
        var previous: Digi003ConsoleCapturePage.Record?
        var status = Status.waiting
        var lastProgress = Date.distantPast
        var output = [UInt8](repeating: 0, count: Digi003ConsoleCapturePage.size)

        while isRunning {
            let request = Digi003ConsoleCapturePage.request(after: cursor)
            var outputSize = output.count
            let kr = output.withUnsafeMutableBytes { out in
                request.withUnsafeBytes { input in
                    IOConnectCallStructMethod(connection, 1018, input.baseAddress, input.count,
                                              out.baseAddress, &outputSize)
                }
            }
            if kr == kIOReturnBusy {
                usleep(1_000)
                continue
            }
            guard kr == KERN_SUCCESS else {
                handler([], .failed(String(format: "console input query failed (0x%08X)", kr)))
                stop()
                return
            }
            let page = output.withUnsafeBytes { raw in
                Digi003ConsoleCapturePage(UnsafeRawBufferPointer(rebasing: raw[0..<outputSize]))
            }
            guard let page else {
                handler([], .failed("unexpected console capture reply"))
                stop()
                return
            }
            if page.latestSequence < cursor {
                cursor = 0
                previous = nil
                decoder.reset()
                continue
            }
            if let known = drops, known != page.contentionDrops {
                decoder.reset()
                previous = nil
            }
            drops = page.contentionDrops

            var events: [Digi003SurfaceInputEvent] = []
            for record in page.records {
                if let last = previous,
                   record.sequence != cursor + 1 ||
                   record.streamToken != last.streamToken ||
                   record.bindingGeneration != last.bindingGeneration ||
                   record.timelineEpoch != last.timelineEpoch ||
                   record.sampleRate != last.sampleRate ||
                   record.dbc != last.dbc &+ UInt8(truncatingIfNeeded: last.words.count) {
                    decoder.reset()
                }
                for word in record.words {
                    events.append(contentsOf: decoder.feed(word: word).filter { $0 != .other })
                }
                previous = record
                cursor = record.sequence
            }

            if !page.records.isEmpty { lastProgress = Date() }
            let nextStatus: Status = Date().timeIntervalSince(lastProgress) < 0.5 ? .receiving : .waiting
            if !events.isEmpty || nextStatus != status {
                status = nextStatus
                handler(events, status)
            }
            if cursor < page.latestSequence { continue }
            // ~8000 packets/s while streaming; the 4096-record ring covers ~0.5 s.
            usleep(page.records.isEmpty ? 20_000 : 4_000)
        }
    }
}
