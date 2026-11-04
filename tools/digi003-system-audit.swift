#!/usr/bin/env swift
import Foundation
import IOKit
import CoreMIDI

struct RegistryDevice: Codable {
    let name: String
    let registryClass: String
    let path: String
    let vendorID: String?
    let deviceID: String?
    let pciClass: String?
    let isFireWireController: Bool
    let userClass: String?
    let userServer: String?
    let userClientClass: String?
    var userClientProbe: String?
}

struct MIDIEndpoint: Codable {
    let direction: String
    let name: String?
    let displayName: String?
    let manufacturer: String?
    let uniqueID: Int32?
    let offline: Bool?
    let propertyErrors: [String]
}

struct Audit: Codable {
    let schemaVersion: Int
    let timestamp: String
    let operatingSystem: String
    let processArchitecture: String
    let userClientProbeRequested: Bool
    let pciDevices: [RegistryDevice]
    let thunderboltAndCustomServices: [RegistryDevice]
    let midiEndpoints: [MIDIEndpoint]
    let findings: [String]
    let limitations: [String]
    let errors: [String]
}

func hex(_ value: UInt32, width: Int = 8) -> String {
    String(format: "0x%0*x", width, value)
}

func littleEndianInteger(_ bytes: Data) -> UInt32? {
    guard bytes.count == 4 else { return nil }
    return bytes.enumerated().reduce(UInt32(0)) { value, byte in
        value | (UInt32(byte.element) << (byte.offset * 8))
    }
}

func isFireWireController(_ pciClass: UInt32?) -> Bool {
    guard let pciClass else { return false }
    return (pciClass >> 8) & 0xffff == 0x0c00
}

func property(_ entry: io_registry_entry_t, _ key: String) -> Any? {
    IORegistryEntryCreateCFProperty(entry, key as CFString, kCFAllocatorDefault, 0)?
        .takeRetainedValue()
}

func integerProperty(_ entry: io_registry_entry_t, _ key: String) -> UInt32? {
    if let data = property(entry, key) as? Data {
        return littleEndianInteger(data)
    }
    return (property(entry, key) as? NSNumber)?.uint32Value
}

func registryInventory(probe: Bool, errors: inout [String])
    -> (pci: [RegistryDevice], services: [RegistryDevice]) {
    var iterator: io_iterator_t = 0
    let result = IORegistryCreateIterator(kIOMainPortDefault, kIOServicePlane,
                                         IOOptionBits(kIORegistryIterateRecursively), &iterator)
    guard result == KERN_SUCCESS else {
        errors.append("IORegistryCreateIterator: \(hex(UInt32(bitPattern: result)))")
        return ([], [])
    }
    defer { IOObjectRelease(iterator) }
    var pci: [RegistryDevice] = []
    var services: [RegistryDevice] = []
    while true {
        let entry = IOIteratorNext(iterator)
        if entry == 0 { break }
        defer { IOObjectRelease(entry) }
        var nameBuffer = [CChar](repeating: 0, count: 128)
        var classBuffer = [CChar](repeating: 0, count: 128)
        var pathBuffer = [CChar](repeating: 0, count: 512)
        let nameStatus = IORegistryEntryGetName(entry, &nameBuffer)
        let classStatus = IOObjectGetClass(entry, &classBuffer)
        guard nameStatus == KERN_SUCCESS, classStatus == KERN_SUCCESS else {
            errors.append("Cannot read registry entry name/class: \(nameStatus)/\(classStatus)")
            continue
        }
        let name = String(cString: nameBuffer)
        let registryClass = String(cString: classBuffer)
        let isPCI = IOObjectConformsTo(entry, "IOPCIDevice") != 0
        let userClass = property(entry, "IOUserClass") as? String
        let userServer = property(entry, "IOUserServerName") as? String
        let identity = [name, registryClass, userClass ?? "", userServer ?? ""]
            .joined(separator: " ").lowercased()
        let isCustom = identity.contains("asfw")
        guard isPCI || identity.contains("thunderbolt") || isCustom else { continue }
        let pathStatus = IORegistryEntryGetPath(entry, kIOServicePlane, &pathBuffer)
        if pathStatus != KERN_SUCCESS {
            errors.append("Cannot read registry path for \(name): \(pathStatus)")
        }
        let pciClass = integerProperty(entry, "class-code")
        let device = RegistryDevice(
            name: name, registryClass: registryClass,
            path: pathStatus == KERN_SUCCESS ? String(cString: pathBuffer) : "<unavailable>",
            vendorID: integerProperty(entry, "vendor-id").map { hex($0, width: 4) },
            deviceID: integerProperty(entry, "device-id").map { hex($0, width: 4) },
            pciClass: pciClass.map { hex($0, width: 6) },
            isFireWireController: isFireWireController(pciClass),
            userClass: userClass, userServer: userServer,
            userClientClass: property(entry, "IOUserClientClass") as? String,
            userClientProbe: nil)
        if isPCI { pci.append(device) }
        if identity.contains("thunderbolt") || isCustom { services.append(device) }
    }
    if IOIteratorIsValid(iterator) == 0 {
        errors.append("Registry changed during enumeration; rerun for a consistent snapshot.")
    }
    // Opening a user client can add registry entries, invalidating a live iterator.
    for index in services.indices where services[index].name == "ASFWDriver" {
        guard probe else {
            services[index].userClientProbe = "not tested; use --probe-user-client to open/close without sending selectors"
            continue
        }
        let service = IORegistryEntryFromPath(kIOMainPortDefault, services[index].path)
        guard service != 0 else {
            services[index].userClientProbe = "service disappeared before probe"
            errors.append("ASFWDriver disappeared before user-client probe.")
            continue
        }
        defer { IOObjectRelease(service) }
        var connection: io_connect_t = 0
        let status = IOServiceOpen(service, mach_task_self_, 0, &connection)
        if status == KERN_SUCCESS {
            let closeStatus = IOServiceClose(connection)
            services[index].userClientProbe = "open succeeded; close status \(hex(UInt32(bitPattern: closeStatus)))"
            if closeStatus != KERN_SUCCESS {
                errors.append("ASFW user-client close failed: \(closeStatus)")
            }
        } else {
            services[index].userClientProbe = "open denied/failed: \(hex(UInt32(bitPattern: status))); permissions or entitlements may be required"
        }
    }
    return (pci, services)
}

func midiInventory(errors: inout [String]) -> [MIDIEndpoint] {
    var client: MIDIClientRef = 0
    let status = MIDIClientCreateWithBlock("Digi003 read-only audit" as CFString, &client, nil)
    guard status == noErr else {
        errors.append("MIDIClientCreateWithBlock failed: \(status); endpoint inventory unavailable.")
        return []
    }
    defer {
        let disposeStatus = MIDIClientDispose(client)
        if disposeStatus != noErr { errors.append("MIDIClientDispose failed: \(disposeStatus)") }
    }
    var endpoints: [MIDIEndpoint] = []
    for direction in ["source", "destination"] {
        let count = direction == "source" ? MIDIGetNumberOfSources() : MIDIGetNumberOfDestinations()
        for index in 0..<count {
            let endpoint = direction == "source" ? MIDIGetSource(index) : MIDIGetDestination(index)
            guard endpoint != 0 else {
                errors.append("CoreMIDI \(direction) \(index) disappeared during enumeration.")
                continue
            }
            var propertyErrors: [String] = []
            func string(_ key: CFString) -> String? {
                var value: Unmanaged<CFString>?
                let result = MIDIObjectGetStringProperty(endpoint, key, &value)
                if result == noErr { return value?.takeRetainedValue() as String? }
                if result != kMIDIUnknownProperty { propertyErrors.append("\(key): \(result)") }
                return nil
            }
            func integer(_ key: CFString) -> Int32? {
                var value: Int32 = 0
                let result = MIDIObjectGetIntegerProperty(endpoint, key, &value)
                if result == noErr { return value }
                if result != kMIDIUnknownProperty { propertyErrors.append("\(key): \(result)") }
                return nil
            }
            let name = string(kMIDIPropertyName)
            let displayName = string(kMIDIPropertyDisplayName)
            let manufacturer = string(kMIDIPropertyManufacturer)
            let uniqueID = integer(kMIDIPropertyUniqueID)
            let offline = integer(kMIDIPropertyOffline).map { $0 != 0 }
            endpoints.append(MIDIEndpoint(
                direction: direction, name: name, displayName: displayName,
                manufacturer: manufacturer, uniqueID: uniqueID, offline: offline,
                propertyErrors: propertyErrors))
        }
    }
    return endpoints
}

let arguments = Array(CommandLine.arguments.dropFirst())
if arguments == ["--help"] {
    print("Usage: swift tools/digi003-system-audit.swift [--probe-user-client]\n"
        + "Prints JSON. Reads IOKit/CoreMIDI; never loads drivers or sends device/MIDI commands.\n"
        + "--probe-user-client opens/closes ASFW's user client without calling selectors.\n"
        + "--self-test checks PCI decoding without accessing hardware.")
    exit(0)
}
if arguments == ["--self-test"] {
    precondition(littleEndianInteger(Data([0x10, 0x00, 0x0c, 0])) == 0x0c0010)
    precondition(littleEndianInteger(Data([0, 0, 6, 0])) == 0x060000)
    precondition(littleEndianInteger(Data([0x10])) == nil)
    precondition(isFireWireController(0x0c0010))
    precondition(isFireWireController(0x0c0000))
    precondition(!isFireWireController(0x0c0330))
    precondition(!isFireWireController(nil))
    print("PCI decoding/classification tests passed.")
    exit(0)
}
guard arguments.isEmpty || arguments == ["--probe-user-client"] else {
    FileHandle.standardError.write(Data("Unknown arguments; use --help.\n".utf8))
    exit(2)
}

var errors: [String] = []
let inventory = registryInventory(probe: !arguments.isEmpty, errors: &errors)
let midi = midiInventory(errors: &errors)
let controllers = inventory.pci.filter(\.isFireWireController)
let custom = inventory.services.filter { $0.name == "ASFWDriver" }
let candidates = midi.filter {
    [$0.name, $0.displayName, $0.manufacturer].compactMap { $0 }.joined(separator: " ")
        .range(of: "003|digidesign|avid", options: [.regularExpression, .caseInsensitive]) != nil
}
#if arch(x86_64)
let architecture = "x86_64"
#elseif arch(arm64)
let architecture = "arm64"
#else
let architecture = "other"
#endif
let report = Audit(
    schemaVersion: 1, timestamp: ISO8601DateFormatter().string(from: Date()),
    operatingSystem: ProcessInfo.processInfo.operatingSystemVersionString,
    processArchitecture: architecture, userClientProbeRequested: !arguments.isEmpty,
    pciDevices: inventory.pci, thunderboltAndCustomServices: inventory.services,
    midiEndpoints: midi,
    findings: [
        "Visible PCI FireWire controllers: \(controllers.count). Inspect registry paths for Thunderbolt ancestry.",
        "Visible ASFWDriver services: \(custom.count). Visibility is not proof of user-client access; see probe results.",
        "CoreMIDI sources: \(midi.filter { $0.direction == "source" }.count); destinations: \(midi.filter { $0.direction == "destination" }.count).",
        "003/Avid/Digidesign name-matched MIDI candidates: \(candidates.count). Names alone do not establish hardware identity.",
        "Audit completeness: \(errors.isEmpty ? "no inventory-level errors" : "partial; inspect errors")."
    ],
    limitations: [
        "PCI controller enumeration does not prove a downstream 003 is connected or discovered by ASFW.",
        "Thunderbolt registry paths are evidence of PCIe tunneling, not a certified inventory of every cable/adapter.",
        "A successful user-client open only proves this process can open that interface, not raw FireWire or console-control access.",
        "A failed open may indicate caller entitlements or permissions, not absent hardware.",
        "No user-client selectors, MIDI messages, bus resets, stream changes, or driver installation are performed.",
        "CoreMIDI names may refer to virtual or offline devices; inspect offline and propertyErrors.",
        "No native IOFireWireFamily or kernel FireWire driver is assumed, searched for, or loaded."
    ], errors: errors)
do {
    let encoder = JSONEncoder()
    encoder.outputFormatting = [.prettyPrinted, .sortedKeys, .withoutEscapingSlashes]
    let data = try encoder.encode(report)
    FileHandle.standardOutput.write(data)
    FileHandle.standardOutput.write(Data("\n".utf8))
} catch {
    FileHandle.standardError.write(Data("Audit JSON encoding failed: \(error)\n".utf8))
    exit(1)
}
exit(errors.isEmpty ? 0 : 1)
