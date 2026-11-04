import Foundation
import Testing
@testable import ASFW

struct Digi003SurfaceCommandTests {
    @Test
    func buttonRequestMatchesTheVersionOneDriverABI() {
        let command = Digi003SurfaceCommand.make(
            kind: 0, component: 3, value: 2, auxiliary: 1
        )

        #expect(command?.request.count == 40)
        #expect(Array(command?.request.prefix(16) ?? Data()) ==
                [1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0])
        #expect(Array(command?.request[16..<24] ?? Data()) ==
                [2, 0, 0, 0, 1, 0, 0, 0])
        #expect(command?.messageLength == 3)
    }

    @Test
    func ringAndMotorRequestsUseExpectedKindsAndLengths() {
        let ring = Digi003SurfaceCommand.make(kind: 6, component: 7, auxiliary: 10)
        let motor = Digi003SurfaceCommand.make(kind: 4, flags: 1, component: 2, value: 1023)

        #expect(ring?.request.count == 40)
        #expect(Array(ring?.request[4..<8] ?? Data()) == [6, 0, 0, 0])
        #expect(ring?.messageLength == 7)
        #expect(Array(motor?.request[8..<12] ?? Data()) == [1, 0, 0, 0])
        #expect(motor?.messageLength == 3)
    }

    @Test
    func displayRequestCarriesExactlySevenCharacters() {
        let command = Digi003SurfaceCommand.make(
            kind: 3, component: 16, characters: Array("CH 1   ".utf8)
        )

        #expect(command?.request.count == 40)
        #expect(Array(command?.request[32..<39] ?? Data()) == Array("CH 1   ".utf8))
        #expect(command?.messageLength == 15)
        #expect(Digi003SurfaceCommand.make(kind: 3, characters: [65]) == nil)
    }

    @Test
    func replyMustMatchVersionAndAcceptedMessageLength() {
        let validReply = Data([1, 0, 0, 0, 7, 0, 0, 0])
        let wrongVersion = Data([2, 0, 0, 0, 7, 0, 0, 0])
        let wrongLength = Data([1, 0, 0, 0, 3, 0, 0, 0])

        #expect(Digi003SurfaceCommand.replyAccepted(validReply, messageLength: 7))
        #expect(!Digi003SurfaceCommand.replyAccepted(wrongVersion, messageLength: 7))
        #expect(!Digi003SurfaceCommand.replyAccepted(wrongLength, messageLength: 7))
        #expect(!Digi003SurfaceCommand.replyAccepted(Data([1, 0]), messageLength: 7))
    }

    @Test
    func channelButtonAddressesRemainDistinctAcrossStrips() {
        let channel1 = Digi003SurfaceLayout.channelButton(channel: 0, row: 1, title: "SOLO")
        let channel8 = Digi003SurfaceLayout.channelButton(channel: 7, row: 1, title: "SOLO")

        #expect(channel1.id == "0-1")
        #expect(channel8.id == "7-1")
        #expect(channel1.id != channel8.id)
    }
}

struct Digi003ConsoleInputTests {
    private func decode(_ words: [UInt32]) -> [Digi003SurfaceInputEvent] {
        var decoder = Digi003SurfaceInputDecoder()
        return words.flatMap { decoder.feed(word: $0) }
    }

    @Test
    func recordedFaderTouchAndColumnZeroReleaseDecode() {
        // Hardware-recorded words: fader 1 touch, idle, fader 1 release (`90 03 00`).
        let events = decode([0x8090_03E2, 0x8000_0000, 0x8040_00E1,
                             0x8090_03E2, 0x8000_00E1])
        #expect(events == [.faderTouch(channel: 0, touched: true),
                           .faderTouch(channel: 0, touched: false)])
        #expect(decode([0x8090_03E2, 0x8041_00E1]) == [.faderTouch(channel: 1, touched: true)])
    }

    @Test
    func faderPositionUsesTenBitPacking() {
        // B0 18 7F -> channel 0, (0x7F << 3) | 3 = 1019; B0 3F 00 -> channel 7, 7.
        #expect(decode([0x80B0_18E2, 0x807F_00E1, 0x80B0_3FE2, 0x8000_00E1]) ==
                [.faderPosition(channel: 0, value: 1019), .faderPosition(channel: 7, value: 7)])
    }

    @Test
    func invalidWordResetsPartialMessage() {
        #expect(Digi003SurfaceInputDecoder.bytes(fromReceiveWord: 0x8000_0000) == [])
        #expect(Digi003SurfaceInputDecoder.bytes(fromReceiveWord: 0x8000_00E3) == nil)
        #expect(decode([0x80B0_18E2, 0x8000_00E3, 0x807F_00E1]).isEmpty)
    }

    @Test
    func capturePageParsesVersionOneLayout() {
        var bytes = [UInt8](repeating: 0, count: Digi003ConsoleCapturePage.size)
        func put<T: FixedWidthInteger>(_ value: T, at offset: Int) {
            withUnsafeBytes(of: value.littleEndian) { bytes.replaceSubrange(offset..<offset + $0.count, with: $0) }
        }
        put(UInt32(1), at: 0)
        put(UInt32(1), at: 4)
        put(UInt64(42), at: 16)
        put(UInt64(42), at: 48)
        put(UInt32(96000), at: 48 + 56)
        bytes[48 + 62] = 9
        bytes[48 + 63] = 2
        put(UInt32(0x8090_03E2), at: 48 + 64)
        put(UInt32(0x8040_00E1), at: 48 + 68)
        let page = bytes.withUnsafeBytes { Digi003ConsoleCapturePage($0) }
        #expect(page?.latestSequence == 42)
        #expect(page?.records.first?.sequence == 42)
        #expect(page?.records.first?.dbc == 9)
        #expect(page?.records.first?.words == [0x8090_03E2, 0x8040_00E1])
        #expect(Digi003ConsoleCapturePage.request(after: 5) ==
                [1, 0, 0, 0, 0, 0, 0, 0, 5, 0, 0, 0, 0, 0, 0, 0])
    }
}
