import SwiftUI
import Foundation
import Combine
import CoreAudio

struct Digi003SurfaceCommand {
    let request: Data
    let messageLength: UInt32

    static func make(kind: UInt32,
                     flags: UInt32 = 0,
                     component: UInt32 = 0,
                     value: UInt32 = 0,
                     auxiliary: UInt32 = 0,
                     extra: UInt32 = 0,
                     property: UInt32 = 0,
                     characters: [UInt8] = []) -> Digi003SurfaceCommand? {
        let length: UInt32
        switch kind {
        case 0, 4, 5:
            guard characters.isEmpty else { return nil }
            length = 3
        case 1, 2, 6, 7, 8:
            guard characters.isEmpty else { return nil }
            length = 7
        case 3, 9:
            guard characters.count == 7 else { return nil }
            length = 15
        default:
            return nil
        }
        var data = Data()
        for field in [UInt32(1), kind, flags, component, value, auxiliary, extra, property] {
            var littleEndian = field.littleEndian
            withUnsafeBytes(of: &littleEndian) { data.append(contentsOf: $0) }
        }
        data.append(contentsOf: characters.isEmpty ? Array(repeating: UInt8(0), count: 7) : characters)
        data.append(0)
        return Digi003SurfaceCommand(request: data, messageLength: length)
    }

    static func replyAccepted(_ data: Data, messageLength: UInt32) -> Bool {
        guard data.count == 8 else { return false }
        return readUInt32(data, at: 0) == 1 && readUInt32(data, at: 4) == messageLength
    }

    private static func readUInt32(_ data: Data, at offset: Int) -> UInt32 {
        UInt32(data[offset]) |
        (UInt32(data[offset + 1]) << 8) |
        (UInt32(data[offset + 2]) << 16) |
        (UInt32(data[offset + 3]) << 24)
    }
}

struct Digi003SurfaceButton: Identifiable, Hashable {
    let title: String
    let column: UInt32
    let row: UInt32
    var supportedForLiveOutput = true

    var id: String { "\(column)-\(row)" }
}

enum Digi003SurfaceLayout {
    static let mainGroups: [(String, [Digi003SurfaceButton])] = [
        ("Console View · A", buttons(column: 10, names: [
            "Pan", "Send", "Insert", "Position A", "Position B", "Position C", "Position D",
            "Position E", "Shift", "Option", "Control", "Command", "Default", "Input",
            "Write", "Read", "Touch", "Off", "Latch", "Suspend"
        ])),
        ("Channel View · B", buttons(column: 11, names: [
            "EQ", "Dynamics", "Insert", "Pan / Send", "Page Left", "Page Right",
            "Master Bypass", "Escape", "Display Mode"
        ])),
        ("Edit & Meter · C", buttons(column: 12, names: [
            "Enter", "Undo", "Save", "MIDI Map B", "MIDI Map A", "Rec Arm", "Meter",
            "Meter Left", "Meter Right", "Meter Auto"
        ])),
        ("Fader Global · D", buttons(column: 13, names: [
            "Flip", "Master Faders", "Bank", "Nudge", "Zoom", "Left", "Right", "Up",
            "Down", "Utility", "MIDI Edit", "MIDI Recall", "Fader Mute", "Focus"
        ])),
        ("Transport & Windows · E", buttons(column: 14, rows: [
            (0, "Plug-in"), (1, "Mix"), (2, "Edit"), (3, "Loop Play"), (4, "Loop Rec"),
            (5, "QuickPunch"), (6, "Return to Zero"), (7, "Rewind"), (8, "Fast Forward"),
            (9, "Stop"), (10, "Play"), (11, "Record"), (12, "Memory Location")
        ])),
        ("Local Input / Monitor · F", buttons(column: 15, names: [
            "Mic / DI 1", "HPF 1", "Mic / DI 2", "HPF 2", "Mic / DI 3", "HPF 3",
            "Mic / DI 4", "HPF 4", "—", "—", "Monitor Mute", "Mono", "Alt CR",
            "Aux In", "3/4 → HP2", "Aux In → 7/8"
        ], live: false))
    ]

    private static func buttons(column: UInt32,
                                names: [String],
                                live: Bool = true) -> [Digi003SurfaceButton] {
        buttons(column: column, rows: names.enumerated().map { (UInt32($0.offset), $0.element) },
                live: live)
    }

    private static func buttons(column: UInt32,
                                rows: [(UInt32, String)],
                                live: Bool = true) -> [Digi003SurfaceButton] {
        rows.map { row, title in
            Digi003SurfaceButton(title: title, column: column, row: row,
                                 supportedForLiveOutput: live && title != "—")
        }
    }

    static func channelButton(channel: Int, row: UInt32, title: String) -> Digi003SurfaceButton {
        Digi003SurfaceButton(title: title, column: UInt32(channel), row: row)
    }
}

/// Holds a silent CoreAudio IOProc on the ASFW 003 device so its isochronous
/// stream (which carries console feedback) keeps running without another app.
/// This mirrors Avid's CoreMIDI plug-in, which takes a reference on the shared
/// kernel isoch stream (user-client selector 500 → StartIsochStreams) as soon
/// as it discovers the 003, keeping the console out of its "Offline" state.
final class Digi003StreamKeepAlive {
    enum State: Equatable {
        case stopped
        case running(deviceName: String)
        case failed(String)
    }

    private(set) var state: State = .stopped
    private var deviceID: AudioDeviceID = 0
    private var procID: AudioDeviceIOProcID?

    static func findDevice() -> AudioWrapperDevice? {
        AudioSystem.shared.devices.first { device in
            device.uid.hasPrefix("ASFW-") && device.name.contains("003")
        }
    }

    static func isStreamRunning() -> Bool {
        findDevice()?.isRunning ?? false
    }

    @discardableResult
    func start() -> State {
        if case .running = state { return state }
        guard let device = Self.findDevice() else {
            state = .failed("No ASFW 003 CoreAudio device was found.")
            return state
        }
        var newProc: AudioDeviceIOProcID?
        var status = AudioDeviceCreateIOProcIDWithBlock(&newProc, device.id, nil, Self.silenceBlock())
        guard status == noErr, let newProc else {
            state = .failed("AudioDeviceCreateIOProcID failed (\(status)).")
            return state
        }
        Self.disableInputStreams(device: device.id, proc: newProc)
        status = AudioDeviceStart(device.id, newProc)
        guard status == noErr else {
            AudioDeviceDestroyIOProcID(device.id, newProc)
            state = .failed("AudioDeviceStart failed (\(status)).")
            return state
        }
        deviceID = device.id
        procID = newProc
        state = .running(deviceName: device.name)
        return state
    }

    // Runs on the CoreAudio realtime thread; must not inherit main-actor isolation.
    nonisolated private static func silenceBlock() -> AudioDeviceIOBlock {
        return { _, _, _, outOutputData, _ in
            for buffer in UnsafeMutableAudioBufferListPointer(outOutputData) {
                if let data = buffer.mData {
                    memset(data, 0, Int(buffer.mDataByteSize))
                }
            }
        }
    }

    /// Output-only client: no capture is requested from the 003.
    private static func disableInputStreams(device: AudioDeviceID, proc: AudioDeviceIOProcID) {
        var address = AudioObjectPropertyAddress(mSelector: kAudioDevicePropertyIOProcStreamUsage,
                                                 mScope: kAudioObjectPropertyScopeInput,
                                                 mElement: kAudioObjectPropertyElementMain)
        var size: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(device, &address, 0, nil, &size) == noErr,
              size >= UInt32(MemoryLayout<AudioHardwareIOProcStreamUsage>.size) else { return }
        let raw = UnsafeMutableRawPointer.allocate(byteCount: Int(size),
                                                   alignment: MemoryLayout<AudioHardwareIOProcStreamUsage>.alignment)
        defer { raw.deallocate() }
        let usage = raw.bindMemory(to: AudioHardwareIOProcStreamUsage.self, capacity: 1)
        usage.pointee.mIOProc = unsafeBitCast(proc, to: UnsafeMutableRawPointer.self)
        guard AudioObjectGetPropertyData(device, &address, 0, nil, &size, raw) == noErr else { return }
        let count = Int(usage.pointee.mNumberStreams)
        let flags = raw.advanced(by: MemoryLayout<AudioHardwareIOProcStreamUsage>.offset(of: \.mStreamIsOn)!)
            .bindMemory(to: UInt32.self, capacity: count)
        for index in 0..<count { flags[index] = 0 }
        _ = AudioObjectSetPropertyData(device, &address, 0, nil, size, raw)
    }

    func stop() {
        if let procID {
            AudioDeviceStop(deviceID, procID)
            AudioDeviceDestroyIOProcID(deviceID, procID)
        }
        procID = nil
        deviceID = 0
        state = .stopped
    }
}

@MainActor
final class Digi003SurfaceViewModel: ObservableObject {
    private let connector: ASFWDriverConnector
    private let verificationKey = "Digi003SurfaceVerification.v1"
    private var cancellables = Set<AnyCancellable>()

    @Published var liveOutputEnabled = false {
        didSet {
            guard liveOutputEnabled != oldValue else { return }
            if liveOutputEnabled {
                if keepOnlineEnabled { startKeepAlive() }
            } else {
                motorOutputArmed = false
                stopKeepAlive()
            }
        }
    }
    @Published var motorOutputArmed = false
    @Published var keepOnlineEnabled = true {
        didSet {
            guard keepOnlineEnabled != oldValue, liveOutputEnabled else { return }
            keepOnlineEnabled ? startKeepAlive() : stopKeepAlive()
        }
    }
    @Published private(set) var keepAliveState: Digi003StreamKeepAlive.State = .stopped
    private let keepAlive = Digi003StreamKeepAlive()
    private var streamReadyAfter: Date?
    private var lastFaderSend = Array(repeating: Date.distantPast, count: 8)
    private var lastFaderSentValue = Array(repeating: UInt32.max, count: 8)
    private static let faderSendInterval: TimeInterval = 0.02
    private static let streamSettleDelay: TimeInterval = 0.5
    @Published private(set) var driverConnected = false
    @Published private(set) var lastStatus = "Preview mode — no hardware commands are sent."
    @Published private(set) var controlStates: [String: Bool] = [:]
    @Published private(set) var pendingControls: Set<String> = []
    @Published private(set) var verification: [String: String]
    @Published var faderPositions = Array(repeating: 512.0, count: 8)
    /// True once the physical fader has reported its position (or was driven by us).
    @Published private(set) var faderKnown = Array(repeating: false, count: 8)
    @Published private(set) var faderTouched = Array(repeating: false, count: 8)
    @Published var requireKnownFaderPosition = true
    @Published private(set) var consoleInputStatus: Digi003ConsoleInputMonitor.Status = .waiting
    private var consoleInput: Digi003ConsoleInputMonitor?
    private var consoleInputWanted = false
    private var draggingFaders = Set<Int>()
    @Published var encoderSteps = Array(repeating: 5.0, count: 8)
    @Published var meterBits = Array(repeating: UInt32(0), count: 8)
    @Published var scribbles = Array(repeating: "CHANNEL", count: 24)
    @Published var jogOffset = 0
    @Published var shuttlePosition = 8.0

    init(connector: ASFWDriverConnector) {
        self.connector = connector
        verification = UserDefaults.standard.dictionary(forKey: verificationKey) as? [String: String] ?? [:]
        driverConnected = connector.isConnected && connector.connection != 0
        connector.$isConnected
            .receive(on: DispatchQueue.main)
            .sink { [weak self] connected in
                guard let self else { return }
                driverConnected = connected
                if consoleInputWanted { restartConsoleInput() }
            }
            .store(in: &cancellables)
    }

    var isDriverConnected: Bool { driverConnected && connector.connection != 0 }

    func toggle(_ control: Digi003SurfaceButton) {
        guard control.supportedForLiveOutput || !liveOutputEnabled else {
            lastStatus = "\(control.title): no validated typed output is available for this indicator."
            return
        }
        let next = !(controlStates[control.id] ?? false)
        guard liveOutputEnabled else {
            controlStates[control.id] = next
            lastStatus = "Preview only — \(control.title) \(next ? "on" : "off"); nothing sent."
            return
        }
        let command = Digi003SurfaceCommand.make(
            kind: 0, component: control.column, value: control.row, auxiliary: next ? 1 : 0
        )
        submit(command, id: control.id, label: control.title) { [weak self] in
            self?.controlStates[control.id] = next
        }
    }

    func setEncoder(_ channel: Int, to value: Double) {
        encoderSteps[channel] = value
    }

    func commitEncoder(_ channel: Int) {
        let value = Int(encoderSteps[channel])
        guard liveOutputEnabled else {
            lastStatus = "Preview only — encoder \(channel + 1) ring set to step \(value)."
            return
        }
        let command = Digi003SurfaceCommand.make(kind: 6, component: UInt32(channel),
                                                 value: 0, auxiliary: UInt32(value))
        submit(command, id: "ring-\(channel)", label: "Encoder \(channel + 1) ring")
    }

    func setMeterBit(channel: Int, bit: Int) {
        meterBits[channel] ^= UInt32(1 << bit)
    }

    func commitMeter(_ channel: Int) {
        let bits = meterBits[channel]
        guard liveOutputEnabled else {
            lastStatus = "Preview only — meter \(channel + 1) set to 0x\(String(bits, radix: 16).uppercased())."
            return
        }
        let command = Digi003SurfaceCommand.make(kind: 2, component: UInt32(channel), value: bits)
        submit(command, id: "meter-\(channel)", label: "Meter \(channel + 1)")
    }

    /// Called continuously while dragging; motor targets follow the mouse at up
    /// to 50 Hz so the physical fader tracks the slider like it did in Pro Tools.
    func dragFader(_ channel: Int, to position: Double) {
        draggingFaders.insert(channel)
        guard motorMayMove(channel) else { return }
        faderPositions[channel] = min(1023, max(0, position))
        guard liveOutputEnabled, motorOutputArmed else { return }
        let now = Date()
        guard now.timeIntervalSince(lastFaderSend[channel]) >= Self.faderSendInterval else { return }
        sendFader(channel, at: now)
    }

    func commitFader(_ channel: Int) {
        draggingFaders.remove(channel)
        guard motorMayMove(channel) else { return }
        guard liveOutputEnabled, motorOutputArmed else {
            lastStatus = liveOutputEnabled
                ? "Preview only — arm fader motor output before sending a position."
                : "Preview only — fader \(channel + 1) position changed locally."
            return
        }
        sendFader(channel, at: Date())
    }

    /// The 003 has no recovered position query; it reports a fader only when it is
    /// touched or moved. Until then, a motor target could make the fader jump.
    private func motorMayMove(_ channel: Int) -> Bool {
        guard liveOutputEnabled, motorOutputArmed, requireKnownFaderPosition,
              !faderKnown[channel] else { return true }
        lastStatus = "Fader \(channel + 1): position not yet known — touch or nudge the physical fader once so the console reports it."
        return false
    }

    private func sendFader(_ channel: Int, at time: Date) {
        let position = UInt32(faderPositions[channel].rounded())
        guard position != lastFaderSentValue[channel] else { return }
        let command = Digi003SurfaceCommand.make(kind: 4, flags: 1,
                                                 component: UInt32(channel), value: position)
        lastFaderSend[channel] = time
        submit(command, id: "fader-\(channel)", label: "Fader \(channel + 1) motor") { [weak self] in
            self?.lastFaderSentValue[channel] = position
            self?.faderKnown[channel] = true
        }
    }

    // MARK: Physical console input (read-only)

    func startConsoleInput() {
        consoleInputWanted = true
        restartConsoleInput()
    }

    func stopConsoleInput() {
        consoleInputWanted = false
        consoleInput?.stop()
        consoleInput = nil
    }

    private func restartConsoleInput() {
        consoleInput?.stop()
        consoleInput = nil
        guard isDriverConnected else {
            consoleInputStatus = .failed("ASFW driver is not connected")
            return
        }
        let monitor = Digi003ConsoleInputMonitor(connection: connector.connection) { [weak self] events, status in
            DispatchQueue.main.async {
                self?.applyConsoleInput(events, status: status)
            }
        }
        consoleInput = monitor
        consoleInputStatus = .waiting
        monitor.start()
    }

    func applyConsoleInput(_ events: [Digi003SurfaceInputEvent],
                           status: Digi003ConsoleInputMonitor.Status) {
        consoleInputStatus = status
        if case .failed = status { consoleInput = nil }
        for event in events {
            switch event {
            case .faderPosition(let channel, let value):
                // While the mouse owns a fader, motor echoes must not fight the drag.
                guard !draggingFaders.contains(channel) else { continue }
                faderPositions[channel] = Double(value)
                faderKnown[channel] = true
                lastFaderSentValue[channel] = UInt32(value)
            case .faderTouch(let channel, let touched):
                faderTouched[channel] = touched
            case .other:
                break
            }
        }
    }

    private func startKeepAlive() {
        let wasRunning = Digi003StreamKeepAlive.isStreamRunning()
        keepAliveState = keepAlive.start()
        if case .running = keepAliveState {
            streamReadyAfter = wasRunning ? nil : Date().addingTimeInterval(Self.streamSettleDelay)
            lastFaderSentValue = Array(repeating: UInt32.max, count: 8)
            if consoleInputWanted, consoleInput == nil { restartConsoleInput() }
            lastStatus = wasRunning
                ? "003 stream already running; keep-online client attached."
                : "Starting silent 003 stream to bring the console online…"
        } else if case .failed(let reason) = keepAliveState {
            lastStatus = "Keep-online failed: \(reason)"
        }
    }

    private func stopKeepAlive() {
        keepAlive.stop()
        keepAliveState = .stopped
        streamReadyAfter = nil
    }

    func nudgeJog(_ amount: Int) {
        guard !liveOutputEnabled else {
            lastStatus = "Jog is input-only; no live output command is available."
            return
        }
        jogOffset += amount
        lastStatus = "Preview only — jog offset \(jogOffset)."
    }

    func setShuttle(_ position: Double) {
        guard !liveOutputEnabled else {
            lastStatus = "Shuttle is input-only; no live output command is available."
            return
        }
        shuttlePosition = position
    }

    func setScribble(_ value: String, address: Int) {
        scribbles[address] = value
    }

    func commitScribble(address: Int) {
        let text = scribbles[address]
        guard text.unicodeScalars.count <= 7,
              text.unicodeScalars.allSatisfy({ (0x20...0x7e).contains(Int($0.value)) }) else {
            lastStatus = "Display text must contain at most seven printable ASCII characters."
            return
        }
        let chars = Array(text.utf8) + Array(repeating: UInt8(0x20), count: 7 - text.utf8.count)
        guard liveOutputEnabled else {
            lastStatus = "Preview only — display cell \(address) edited; nothing sent."
            return
        }
        let command = Digi003SurfaceCommand.make(kind: 3, component: UInt32(address), characters: chars)
        submit(command, id: "display-\(address)", label: "Display cell \(address)")
    }

    func mark(_ id: String, working: Bool?) {
        if let working {
            verification[id] = working ? "working" : "notWorking"
        } else {
            verification.removeValue(forKey: id)
        }
        UserDefaults.standard.set(verification, forKey: verificationKey)
    }

    func verificationLabel(_ id: String) -> String {
        switch verification[id] {
        case "working": "Owner marked working"
        case "notWorking": "Owner marked not working"
        default: "Not yet checked"
        }
    }

    private func submit(_ command: Digi003SurfaceCommand?,
                        id: String,
                        label: String,
                        onAccepted: (() -> Void)? = nil) {
        guard let command else {
            lastStatus = "\(label): could not encode a valid surface command."
            return
        }
        guard isDriverConnected else {
            lastStatus = "\(label): ASFW driver is not connected; no command sent."
            return
        }
        // The driver only delivers console feedback inside a running 003 stream
        // and discards queued feedback when a stream starts, so never queue
        // into a stopped or just-starting stream.
        guard Digi003StreamKeepAlive.isStreamRunning() else {
            lastStatus = "\(label): 003 audio stream is not running (console Offline); nothing sent. Enable “Keep 003 Online” or play audio."
            return
        }
        if let readyAfter = streamReadyAfter {
            guard Date() >= readyAfter else {
                lastStatus = "\(label): 003 stream is still starting; try again in a moment."
                return
            }
            streamReadyAfter = nil
        }
        guard !pendingControls.contains(id) else { return }
        pendingControls.insert(id)
        let reply = connector.connectionQueue.sync {
            connector.transport.callStruct(
                selector: ASFWDriverConnector.Method.sendDigi003SurfaceCommand.rawValue,
                input: command.request,
                initialCap: 8,
                traceCalls: false
            )
        }
        pendingControls.remove(id)
        guard let reply else {
            lastStatus = "\(label): driver call failed — \(connector.lastError ?? "see ASFW diagnostics")."
            return
        }
        guard Digi003SurfaceCommand.replyAccepted(reply, messageLength: command.messageLength) else {
            lastStatus = "\(label): driver returned an invalid or incomplete queue-acceptance reply."
            return
        }
        onAccepted?()
        lastStatus = "\(label): queued by driver; physical device response is not acknowledged."
    }
}

struct Digi003SurfaceView: View {
    @ObservedObject var model: Digi003SurfaceViewModel
    @State private var showLiveConfirmation = false
    @State private var showMotorConfirmation = false
    @State private var faderDragStart: [Int: Double] = [:]

    private let channels = Array(0..<8)

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 18) {
                header
                channelBank
                mainControls
                outputStatus
            }
            .padding(22)
            .frame(maxWidth: 1500, alignment: .leading)
        }
        .background(Color(nsColor: .windowBackgroundColor))
        .navigationTitle("Digi 003 Surface Lab")
        .onAppear { model.startConsoleInput() }
        .onDisappear { model.stopConsoleInput() }
        .confirmationDialog("Enable live surface output?",
                            isPresented: $showLiveConfirmation,
                            titleVisibility: .visible) {
            Button("Enable Live Output") { model.liveOutputEnabled = true }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("Mouse actions will send typed LED, encoder-ring, meter, and display feedback to the connected 003. They do not press buttons in Pro Tools. With “Keep 003 Online” on, the app also runs a silent audio stream to the 003 so the console stays online, like Avid’s driver did. Fader motors remain separately locked.")
        }
        .confirmationDialog("Arm fader motor output?",
                            isPresented: $showMotorConfirmation,
                            titleVisibility: .visible) {
            Button("Arm Fader Motors", role: .destructive) { model.motorOutputArmed = true }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("Dragging a fader slider will continuously command that physical motor to follow the mouse. Confirm the console is ready and hands are clear. No motor command is sent merely by arming.")
        }
    }

    private var header: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack(alignment: .top) {
                VStack(alignment: .leading, spacing: 5) {
                    Text("Digi 003 Console")
                        .font(.largeTitle.bold())
                    Text("Interactive surface map · preview first · manual hardware verification")
                        .foregroundStyle(.secondary)
                }
                Spacer()
                Label(model.liveOutputEnabled ? "LIVE OUTPUT" : "PREVIEW",
                      systemImage: model.liveOutputEnabled ? "dot.radiowaves.left.and.right" : "cursorarrow")
                    .font(.headline.monospaced())
                    .padding(.horizontal, 12)
                    .padding(.vertical, 8)
                    .background(model.liveOutputEnabled ? Color.orange.opacity(0.18) : Color.secondary.opacity(0.12),
                                in: Capsule())
            }

            HStack(spacing: 12) {
                Label(model.isDriverConnected ? "ASFW connected" : "ASFW not connected",
                      systemImage: model.isDriverConnected ? "cable.connector" : "cable.connector.slash")
                    .foregroundStyle(model.isDriverConnected ? .green : .secondary)
                Toggle("Keep 003 Online", isOn: $model.keepOnlineEnabled)
                    .toggleStyle(.switch)
                    .help("While live output is on, run a silent CoreAudio stream so the console leaves its Offline state and receives feedback.")
                keepAliveLabel
                Spacer()
                if model.liveOutputEnabled {
                    Button("Disable Live Output") { model.liveOutputEnabled = false }
                        .buttonStyle(.bordered)
                } else {
                    Button("Enable Live Output") { showLiveConfirmation = true }
                        .buttonStyle(.borderedProminent)
                        .disabled(!model.isDriverConnected)
                }
                Button {
                    if model.motorOutputArmed {
                        model.motorOutputArmed = false
                    } else {
                        showMotorConfirmation = true
                    }
                } label: {
                    Label(model.motorOutputArmed ? "Disarm Faders" : "Arm Fader Motors",
                          systemImage: model.motorOutputArmed ? "lock.open" : "lock")
                }
                .buttonStyle(.bordered)
                .disabled(!model.liveOutputEnabled || !model.isDriverConnected)
                .tint(model.motorOutputArmed ? .red : nil)
            }

            Label("LED/output feedback only: clicking a button indicator does not send a button press or trigger a DAW action. “Queued” means accepted by ASFW, not confirmed by the console. Mark observed results from each control’s context menu.",
                  systemImage: "info.circle")
                .font(.callout)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)

            HStack(spacing: 14) {
                consoleInputLabel
                Toggle("Move motors only after a fader reports its position",
                       isOn: $model.requireKnownFaderPosition)
                    .toggleStyle(.checkbox)
                    .help("The 003 reports a fader only when it is touched or moved; there is no known position request. Unknown faders show “----”.")
            }
            .font(.callout)
        }
        .padding(18)
        .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 16))
    }

    @ViewBuilder
    private var consoleInputLabel: some View {
        switch model.consoleInputStatus {
        case .receiving:
            Label("Reading physical faders", systemImage: "hand.point.up.left")
                .foregroundStyle(.green)
        case .waiting:
            Label("Console input idle (needs a running 003 stream)", systemImage: "hand.point.up.left")
                .foregroundStyle(.secondary)
        case .failed(let reason):
            Label("Console input unavailable: \(reason)", systemImage: "exclamationmark.triangle")
                .foregroundStyle(.orange)
        }
    }

    @ViewBuilder
    private var keepAliveLabel: some View {
        switch model.keepAliveState {
        case .running:
            Label("Silent stream holding 003 online", systemImage: "waveform")
                .foregroundStyle(.green)
        case .failed(let reason):
            Label(reason, systemImage: "exclamationmark.triangle")
                .foregroundStyle(.orange)
        case .stopped:
            Text(model.liveOutputEnabled
                 ? "Live output needs a running 003 stream (another app playing audio)."
                 : "Live output needs a running 003 audio stream.")
                .foregroundStyle(.secondary)
        }
    }

    private var channelBank: some View {
        VStack(alignment: .leading, spacing: 12) {
            sectionTitle("CHANNEL STRIPS", subtitle: "Eight channels · motor output is independently locked")
            ScrollView(.horizontal) {
                HStack(alignment: .top, spacing: 8) {
                    ForEach(channels, id: \.self) { channel in
                        channelStrip(channel)
                    }
                }
                .padding(.bottom, 4)
            }
        }
        .padding(16)
        .background(Color.black.opacity(0.78), in: RoundedRectangle(cornerRadius: 14))
    }

    private func channelStrip(_ channel: Int) -> some View {
        let select = Digi003SurfaceLayout.channelButton(channel: channel, row: 0, title: "SEL")
        let solo = Digi003SurfaceLayout.channelButton(channel: channel, row: 1, title: "SOLO")
        let mute = Digi003SurfaceLayout.channelButton(channel: channel, row: 2, title: "MUTE")
        return VStack(spacing: 8) {
            TextField("CH \(channel + 1)", text: Binding(
                get: { model.scribbles[channel] },
                set: { model.setScribble($0, address: channel) }
            ), onCommit: { model.commitScribble(address: channel) })
                .textFieldStyle(.roundedBorder)
                .font(.system(size: 10, weight: .semibold, design: .monospaced))
                .frame(width: 112)
                .help("Top scribble cell \(channel). Submit to send in live mode.")
                .contextMenu { verificationMenu("display-\(channel)") }
                .overlay(alignment: .trailing) {
                    verificationIcon("display-\(channel)").padding(.trailing, 4)
                }
            TextField("CH \(channel + 1)", text: Binding(
                get: { model.scribbles[channel + 16] },
                set: { model.setScribble($0, address: channel + 16) }
            ), onCommit: { model.commitScribble(address: channel + 16) })
                .textFieldStyle(.roundedBorder)
                .font(.system(size: 10, weight: .semibold, design: .monospaced))
                .frame(width: 112)
                .help("Lower scribble cell \(channel + 16). Submit to send in live mode.")
                .contextMenu { verificationMenu("display-\(channel + 16)") }
                .overlay(alignment: .trailing) {
                    verificationIcon("display-\(channel + 16)").padding(.trailing, 4)
                }

            VStack(spacing: 5) {
                surfaceButton(select, tint: .green)
                surfaceButton(solo, tint: .green)
                surfaceButton(mute, tint: .red)
            }

            encoderControl(channel)
            meterControl(channel)
            surfaceButton(.init(title: "TOUCH", column: UInt32(channel), row: 3,
                                supportedForLiveOutput: false), tint: .purple)
            faderControl(channel)
            HStack(spacing: 4) {
                Text(model.faderKnown[channel]
                     ? String(format: "%04.0f", model.faderPositions[channel]) : "----")
                    .help(model.faderKnown[channel]
                          ? "Last position reported by or sent to the console."
                          : "Not yet reported — touch or nudge this physical fader once.")
                verificationIcon("fader-\(channel)")
            }
            .font(.system(size: 10, weight: .medium, design: .monospaced))
            .foregroundStyle(.white.opacity(0.75))
            Text("CH \(channel + 1)")
                .font(.caption2.bold())
                .foregroundStyle(.white)
        }
        .padding(8)
        .frame(width: 132)
        .background(Color.white.opacity(0.07), in: RoundedRectangle(cornerRadius: 10))
    }

    private func encoderControl(_ channel: Int) -> some View {
        VStack(spacing: 4) {
            HStack(spacing: 2) {
                ForEach(0..<11, id: \.self) { step in
                    Capsule()
                        .fill(Double(step) <= model.encoderSteps[channel]
                              ? Color.cyan : Color.white.opacity(0.12))
                        .frame(width: 6, height: 13)
                }
            }
            Slider(value: Binding(
                get: { model.encoderSteps[channel] },
                set: { model.setEncoder(channel, to: $0) }
            ), in: 0...10, step: 1) { editing in
                if !editing { model.commitEncoder(channel) }
            }
            .controlSize(.mini)
            .tint(.cyan)
            HStack(spacing: 3) {
                Text("ENC \(channel + 1)")
                verificationIcon("ring-\(channel)")
            }
            .font(.system(size: 8, weight: .bold, design: .monospaced))
            .foregroundStyle(.white.opacity(0.7))
        }
        .padding(.vertical, 4)
        .contextMenu { verificationMenu("ring-\(channel)") }
    }

    private func meterControl(_ channel: Int) -> some View {
        VStack(spacing: 2) {
            HStack(spacing: 2) {
                Text("MTR")
                verificationIcon("meter-\(channel)")
            }
            .font(.system(size: 7, weight: .bold, design: .monospaced))
            ForEach((0..<5).reversed(), id: \.self) { bit in
                RoundedRectangle(cornerRadius: 2)
                    .fill(model.meterBits[channel] & (1 << bit) != 0
                          ? (bit > 3 ? Color.red : bit > 2 ? Color.yellow : Color.green)
                          : Color.white.opacity(0.09))
                    .frame(width: 12, height: 7)
                    .contentShape(Rectangle())
                    .onTapGesture {
                        model.setMeterBit(channel: channel, bit: bit)
                        model.commitMeter(channel)
                    }
                    .help("Toggle meter segment \(bit + 1); tap sends only in live mode.")
            }
        }
        .contextMenu { verificationMenu("meter-\(channel)") }
    }

    private func faderControl(_ channel: Int) -> some View {
        VStack(spacing: 5) {
            GeometryReader { geometry in
                let height = max(1, geometry.size.height - 18)
                let fraction = model.faderPositions[channel] / 1023
                ZStack {
                    Capsule()
                        .fill(Color.white.opacity(0.14))
                        .frame(width: 4, height: height)
                        .position(x: geometry.size.width / 2, y: geometry.size.height / 2)
                    Capsule()
                        .fill(Color.white.opacity(0.45))
                        .frame(width: 4, height: max(1, height * fraction))
                        .position(x: geometry.size.width / 2,
                                  y: geometry.size.height - 9 - (height * fraction / 2))
                    RoundedRectangle(cornerRadius: 4)
                        .fill(LinearGradient(colors: [.white, .gray], startPoint: .top, endPoint: .bottom))
                        .frame(width: 34, height: 15)
                        .opacity(model.faderKnown[channel] ? 1 : 0.35)
                        .overlay(RoundedRectangle(cornerRadius: 4)
                            .stroke(model.faderTouched[channel] ? Color.orange : .black.opacity(0.7),
                                    lineWidth: model.faderTouched[channel] ? 2 : 1))
                        .position(x: geometry.size.width / 2,
                                  y: geometry.size.height - 9 - height * fraction)
                }
                .contentShape(Rectangle())
                // Relative drag: the cap moves from where it is, never jumps to the click point.
                .gesture(DragGesture(minimumDistance: 0)
                    .onChanged { gesture in
                        let start = faderDragStart[channel] ?? model.faderPositions[channel]
                        if faderDragStart[channel] == nil { faderDragStart[channel] = start }
                        model.dragFader(channel, to: start - gesture.translation.height / height * 1023)
                    }
                    .onEnded { _ in
                        faderDragStart[channel] = nil
                        model.commitFader(channel)
                    })
            }
            .frame(height: 126)
            .help(model.motorOutputArmed
                  ? "Drag: the physical fader follows the mouse."
                  : "Drag to preview. Arm motor output to send a physical target.")
            .contextMenu { verificationMenu("fader-\(channel)") }
        }
    }

    private var mainControls: some View {
        VStack(alignment: .leading, spacing: 12) {
            sectionTitle("GLOBAL CONTROLS", subtitle: "Indicator feedback is reversible; it does not execute the labeled function")
            jogAndShuttle
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 210), alignment: .top)], alignment: .leading, spacing: 12) {
                ForEach(Array(Digi003SurfaceLayout.mainGroups.enumerated()), id: \.offset) { item in
                    let group = item.element
                    VStack(alignment: .leading, spacing: 8) {
                        Text(group.0)
                            .font(.caption.bold())
                            .foregroundStyle(.secondary)
                        LazyVGrid(columns: [GridItem(.adaptive(minimum: 86), alignment: .leading)],
                                  alignment: .leading, spacing: 6) {
                            ForEach(group.1.filter { $0.title != "—" }) { control in
                                surfaceButton(control, tint: .blue)
                            }
                        }
                    }
                    .padding(12)
                    .background(.quaternary.opacity(0.45), in: RoundedRectangle(cornerRadius: 10))
                }
            }
        }
        .padding(16)
        .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 14))
    }

    private var jogAndShuttle: some View {
        HStack(spacing: 18) {
            VStack(alignment: .leading, spacing: 8) {
                HStack {
                    Text("JOG · INPUT ONLY").font(.caption.bold()).foregroundStyle(.secondary)
                    verificationIcon("jog")
                }
                HStack {
                    Button("−") { model.nudgeJog(-1) }.disabled(model.liveOutputEnabled)
                    Text("\(model.jogOffset)")
                        .font(.system(.body, design: .monospaced))
                        .frame(minWidth: 42)
                    Button("+") { model.nudgeJog(1) }.disabled(model.liveOutputEnabled)
                }
                .contextMenu { verificationMenu("jog") }
            }
            Divider().frame(height: 54)
            VStack(alignment: .leading, spacing: 8) {
                HStack {
                    Text("SHUTTLE · INPUT ONLY").font(.caption.bold()).foregroundStyle(.secondary)
                    verificationIcon("shuttle")
                }
                Slider(value: Binding(
                    get: { model.shuttlePosition },
                    set: { model.setShuttle($0) }
                ), in: 0...15, step: 1)
                .disabled(model.liveOutputEnabled)
                .frame(width: 220)
                .overlay(alignment: .trailing) {
                    Text("\(Int(model.shuttlePosition))")
                        .font(.caption.monospaced())
                        .offset(x: 28)
                }
                .contextMenu { verificationMenu("shuttle") }
            }
            Spacer()
            Text("Preview controls only — no verified live input injection.")
                .font(.caption)
                .foregroundStyle(.secondary)
        }
        .padding(12)
        .background(.quaternary.opacity(0.45), in: RoundedRectangle(cornerRadius: 10))
    }

    private var outputStatus: some View {
        HStack(alignment: .top, spacing: 12) {
            Image(systemName: "waveform.path")
                .foregroundStyle(model.lastStatus.contains("failed") || model.lastStatus.contains("invalid")
                                 ? .red : .accentColor)
            VStack(alignment: .leading, spacing: 4) {
                Text(model.lastStatus)
                    .font(.callout)
                Text("Owner check marks are saved on this Mac. They are manual observations, not automatic hardware readback.")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
            Spacer()
            Text("\(model.verification.values.filter { $0 == "working" }.count) marked working · \(model.verification.values.filter { $0 == "notWorking" }.count) marked not working")
                .font(.caption.monospaced())
                .foregroundStyle(.secondary)
        }
        .padding(14)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 12))
    }

    private func sectionTitle(_ title: String, subtitle: String) -> some View {
        VStack(alignment: .leading, spacing: 3) {
            Text(title).font(.caption.bold()).tracking(1.2)
            Text(subtitle).font(.caption).foregroundStyle(.secondary)
        }
    }

    private func surfaceButton(_ control: Digi003SurfaceButton, tint: Color) -> some View {
        let isOn = model.controlStates[control.id] ?? false
        return Button {
            model.toggle(control)
        } label: {
            HStack(spacing: 5) {
                Circle()
                    .fill(isOn ? tint : Color.gray.opacity(0.35))
                    .frame(width: 7, height: 7)
                Text(control.title)
                    .lineLimit(1)
                    .minimumScaleFactor(0.8)
                Spacer(minLength: 0)
                verificationIcon(control.id)
            }
            .font(.system(size: 10, weight: .semibold))
            .padding(.horizontal, 7)
            .frame(minHeight: 25)
            .background(isOn ? tint.opacity(0.2) : Color.black.opacity(0.08),
                        in: RoundedRectangle(cornerRadius: 5))
            .overlay(RoundedRectangle(cornerRadius: 5)
                .stroke(isOn ? tint.opacity(0.65) : Color.secondary.opacity(0.15), lineWidth: 1))
        }
        .buttonStyle(.plain)
        .disabled(model.liveOutputEnabled && !control.supportedForLiveOutput)
        .opacity(model.liveOutputEnabled && !control.supportedForLiveOutput ? 0.45 : 1)
        .help(control.supportedForLiveOutput
              ? "Toggle indicator feedback only. Does not send a button press. \(model.verificationLabel(control.id))"
              : "Preview only: no validated typed output for this local indicator.")
        .contextMenu {
            verificationMenu(control.id)
        }
    }

    @ViewBuilder
    private func verificationMenu(_ id: String) -> some View {
        Text(model.verificationLabel(id))
        Divider()
        Button("Mark observed working") { model.mark(id, working: true) }
        Button("Mark observed not working") { model.mark(id, working: false) }
        Button("Clear observation") { model.mark(id, working: nil) }
    }

    @ViewBuilder
    private func verificationIcon(_ id: String) -> some View {
        switch model.verification[id] {
        case "working":
            Image(systemName: "checkmark.circle.fill").foregroundStyle(.green)
        case "notWorking":
            Image(systemName: "xmark.circle.fill").foregroundStyle(.red)
        default:
            Image(systemName: "circle.dashed").foregroundStyle(.secondary.opacity(0.6))
        }
    }
}
