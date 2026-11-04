// SPDX-License-Identifier: Apache-2.0
#include "Audio/Wire/Digi003/Digi003SurfaceFeedback.hpp"
#include "Audio/Wire/Digi003/Digi003ConsoleTransmit.hpp"
#include "Audio/Wire/Digi003/Digi003SurfaceCommand.hpp"
#include <gtest/gtest.h>
#include <memory>

namespace {
namespace D = ASFW::Audio::Digi003;

template <size_t N>
void ExpectSysEx(const std::array<uint8_t, N>& bytes) {
    EXPECT_EQ(bytes.front(), 0xf0);
    EXPECT_EQ(bytes.back(), 0xf7);
    for (size_t i = 1; i + 1 < N; ++i) EXPECT_LT(bytes[i], 0x80);
}

TEST(Digi003SurfaceFeedback, RingKnownVectorsAndEveryBitmapRoundTrip) {
    EXPECT_EQ(*D::EncodeRingBitmap(0, 0),
              (D::SurfaceShortMessage{0xf0, 0x13, 2, 0, 0, 0, 0xf7}));
    EXPECT_EQ(*D::EncodeRingBitmap(3, 0x400),
              (D::SurfaceShortMessage{0xf0, 0x13, 2, 0, 0x43, 0, 0xf7}));
    EXPECT_EQ(*D::EncodeRingBitmap(7, 0x7ff),
              (D::SurfaceShortMessage{0xf0, 0x13, 2, 0, 0x7f, 0x7f, 0xf7}));
    for (uint32_t id = 0; id < 8; ++id) {
        for (uint32_t bits = 0; bits < 2048; ++bits) {
            const auto result = D::EncodeRingBitmap(id, bits);
            ASSERT_TRUE(result);
            ExpectSysEx(*result);
            EXPECT_EQ((*result)[4] & 7, id);
            EXPECT_EQ((((*result)[4] & 0x78) << 4) | (*result)[5], bits);
        }
    }
}

TEST(Digi003SurfaceFeedback, MeterKeepsAllThreeFieldsIndependent) {
    EXPECT_EQ(*D::EncodeMeterBitmap(3, 0x10, 0),
              (D::SurfaceShortMessage{0xf0, 0x13, 2, 0x10, 3, 0x10, 0xf7}));
    for (uint32_t id = 0; id < 16; ++id) {
        for (uint32_t segments = 0; segments < 32; ++segments) {
            for (uint32_t state = 0; state < 32; ++state) {
                const auto result = D::EncodeMeterBitmap(id, segments, state);
                ASSERT_TRUE(result);
                ExpectSysEx(*result);
                EXPECT_EQ((*result)[4] & 15, id);
                EXPECT_EQ((*result)[5] & 31, segments);
                EXPECT_EQ((((*result)[4] & 0x70) >> 2) | ((*result)[5] >> 5), state);
            }
        }
    }
}

TEST(Digi003SurfaceFeedback, DisplayKnownVectorAndAllCharacterBitsRoundTrip) {
    const std::array<uint8_t, 7> text{'T', 'r', 'a', 'c', 'k', ' ', '1'};
    EXPECT_EQ(*D::EncodeDisplayCell(0x13, text),
              (D::SurfaceDisplayMessage{0xf0, 0x13, 2, 0x40, 0x13, 0x7f, 0,
                                        'T', 'r', 'a', 'c', 'k', ' ', '1', 0xf7}));
    for (uint32_t address = 0; address < 32; ++address) {
        for (uint32_t value = 0; value < 256; ++value) {
            std::array<uint8_t, 7> characters{};
            for (uint32_t i = 0; i < 7; ++i) characters[i] = static_cast<uint8_t>(value + i);
            const auto result = D::EncodeDisplayCell(address, characters);
            ASSERT_TRUE(result);
            ExpectSysEx(*result);
            EXPECT_EQ((*result)[4], address);
            for (uint32_t i = 0; i < 7; ++i) {
                EXPECT_EQ((*result)[i + 7] | ((((*result)[6] >> (6 - i)) & 1) << 7),
                          characters[i]);
            }
        }
    }
}

TEST(Digi003SurfaceFeedback, ButtonPreservesBothFlagsAndMatrixAddress) {
    EXPECT_EQ(*D::EncodeButtonLed(7, 2, 1), (std::array<uint8_t, 3>{0x90, 2, 0x27}));
    for (uint32_t col = 0; col < 16; ++col) {
        for (uint32_t row = 0; row < 32; ++row) {
            for (uint32_t flags = 0; flags < 4; ++flags) {
                const auto result = D::EncodeButtonLed(col, row, flags);
                ASSERT_TRUE(result);
                EXPECT_EQ((*result)[1], row);
                EXPECT_EQ((*result)[2] & 15, col);
                EXPECT_EQ((*result)[2] >> 5, flags);
            }
        }
    }
}

TEST(Digi003SurfaceFeedback, RejectsInvalidFieldsInsteadOfTruncating) {
    EXPECT_FALSE(D::EncodeRingBitmap(8, 0));
    EXPECT_FALSE(D::EncodeRingBitmap(0, 2048));
    EXPECT_FALSE(D::EncodeRingBitmap(UINT32_MAX, 0));
    EXPECT_FALSE(D::EncodeMeterBitmap(16, 0, 0));
    EXPECT_FALSE(D::EncodeMeterBitmap(0, 32, 0));
    EXPECT_FALSE(D::EncodeMeterBitmap(0, 0, 32));
    EXPECT_FALSE(D::EncodeDisplayCell(0, {}));
    std::array<uint8_t, 8> text{};
    EXPECT_FALSE(D::EncodeDisplayCell(0, text));
    EXPECT_FALSE(D::EncodeDisplayCell(32, std::span(text).first(7)));
    EXPECT_FALSE(D::EncodeButtonLed(16, 0, 0));
    EXPECT_FALSE(D::EncodeButtonLed(0, 32, 0));
    EXPECT_FALSE(D::EncodeButtonLed(0, 0, 4));
}

TEST(Digi003SurfaceFeedback, NativeClassesHaveDifferentPropertyAndOffRules) {
    for (uint32_t prop = 0; prop < 3; ++prop) {
        for (const bool enabled : {false, true}) {
            const auto sw = D::EncodeLedProperty(10, 19, D::SurfaceLedClass::RedGreenSwitch, prop, enabled);
            const auto led = D::EncodeLedProperty(12, 7, D::SurfaceLedClass::RedGreenLed, prop, enabled);
            ASSERT_TRUE(sw);
            ASSERT_TRUE(led);
            EXPECT_EQ((*sw)[2] >> 5, enabled ? (prop == 0 ? 2 : prop == 1 ? 1 : 3) : 0);
            EXPECT_EQ((*led)[2] >> 5, (enabled ? 1 : 0) | (prop == 1 ? 0 : 2));
        }
    }
    EXPECT_EQ((*D::EncodeLedProperty(0, 2, D::SurfaceLedClass::Plain, 0, true))[2], 0x20);
    EXPECT_FALSE(D::EncodeLedProperty(0, 2, D::SurfaceLedClass::Plain, 1, true));
    EXPECT_FALSE(D::EncodeLedProperty(0, 2, static_cast<D::SurfaceLedClass>(3), 0, true));
}

TEST(Digi003SurfaceFeedback, PatternTablesAndMeterMasksAreHostRendered) {
    for (uint32_t mode = 0; mode < 4; ++mode) {
        const uint32_t steps = mode == 3 ? 6 : 11;
        for (uint32_t step = 0; step < steps; ++step) {
            EXPECT_EQ(D::EncodeRingPattern(7, mode, step),
                      D::EncodeRingBitmap(7, D::kSurfaceRingPatterns[mode][step]));
        }
        EXPECT_FALSE(D::EncodeRingPattern(0, mode, steps));
    }
    EXPECT_FALSE(D::EncodeRingPattern(0, 4, 0));
    for (uint32_t lit = 0; lit < 32; ++lit) {
        for (uint32_t a = 0; a < 32; ++a) {
            for (uint32_t b = 0; b < 32; ++b) {
                EXPECT_EQ(D::EncodeMeterPlanes(0, lit, a, b), D::EncodeMeterBitmap(0, lit & b, lit & a));
            }
        }
    }
    EXPECT_EQ(D::EncodeMeterLevels(0, 4, 0, 1, 0), D::EncodeMeterPlanes(0, 31, 15, 24));
    EXPECT_EQ(D::EncodeMeterLevels(0, 0, 4, 0, 1), D::EncodeMeterPlanes(0, 8, 3, 28));
    EXPECT_FALSE(D::EncodeMeterLevels(0, 5, 0, 0, 0));
    EXPECT_FALSE(D::EncodeMeterLevels(0, 0, 5, 0, 0));
    EXPECT_FALSE(D::EncodeMeterLevels(0, 0, 0, 2, 0));
    EXPECT_FALSE(D::EncodeMeterLevels(0, 0, 0, 0, 2));
}

TEST(Digi003SurfaceFeedback, TextIsExplicitlyAsciiAndSpacePadded) {
    const std::array<uint8_t, 7> expected{'H', 'i', ' ', ' ', ' ', ' ', ' '};
    EXPECT_EQ(D::EncodeDisplayText(0, "Hi"), D::EncodeDisplayCell(0, expected));
    EXPECT_EQ(D::EncodeDisplayText(0, ""), D::EncodeDisplayText(0, "       "));
    EXPECT_FALSE(D::EncodeDisplayText(0, "12345678"));
    EXPECT_FALSE(D::EncodeDisplayText(0, "\n"));
    EXPECT_FALSE(D::EncodeDisplayText(0, "\x80"));
}

TEST(Digi003SurfaceFeedback, SystemDisplayUsesSeparateFamilyAndSixCharacterRowEnds) {
    for (uint32_t row : {0U, 16U}) {
        for (uint32_t cell = 0; cell < 8; ++cell) {
            const auto address = row + cell;
            const bool last = cell == 7;
            const auto message = D::EncodeSystemDisplayText(address, last ? "123456" : "1234567");
            ASSERT_TRUE(message);
            ExpectSysEx(*message);
            EXPECT_EQ((*message)[2], 0);
            EXPECT_EQ((*message)[4], address);
            EXPECT_EQ((*message)[5], last ? 0x7e : 0x7f);
            EXPECT_EQ((*message)[6], 0);
            EXPECT_EQ((*message)[13], last ? ' ' : '7');
            EXPECT_EQ((*D::EncodeDisplayText(address, "1234567"))[2], 2);
            if (last) EXPECT_FALSE(D::EncodeSystemDisplayText(address, "1234567"));
        }
    }
    for (uint32_t address : {8U, 15U, 24U, 31U, 32U, UINT32_MAX}) {
        EXPECT_FALSE(D::EncodeSystemDisplayText(address, "Hi"));
    }
    EXPECT_FALSE(D::EncodeSystemDisplayText(0, "\n"));
    EXPECT_FALSE(D::EncodeSystemDisplayText(0, "\x80"));
    EXPECT_FALSE(D::EncodeSystemDisplayText(0, "12345678"));
    EXPECT_FALSE(D::EncodeSystemDisplayCell(0, {}));
    EXPECT_EQ(D::EncodeSystemDisplayText(0, ""), D::EncodeSystemDisplayText(0, "       "));
}

TEST(Digi003SurfaceFeedback, SystemDisplayAbiRejectsUnusedFieldsAndQueuesWholeMessage) {
    D::SurfaceCommandRequest request{};
    request.kind = D::SurfaceCommandKind::SystemDisplay;
    request.component = 23;
    request.characters = {'T', 'e', 's', 't', ' ', ' ', ' '};
    const auto message = D::EncodeSurfaceCommand(request);
    ASSERT_TRUE(message);
    EXPECT_EQ(message->length, 15U);
    EXPECT_EQ(message->bytes, *D::EncodeSystemDisplayText(23, "Test"));
    auto queue = std::make_unique<D::ConsoleTransmitQueue>();
    ASSERT_TRUE(queue->Enqueue(std::span(message->bytes).first(message->length)));
    D::ConsoleTransmitStatus status{};
    ASSERT_TRUE(queue->Snapshot(status));
    EXPECT_EQ(status.pendingBytes, 15U);
    for (size_t index = 0; index < 15; index += 2) {
        uint8_t port{};
        const auto count = index == 14 ? 1 : 2;
        EXPECT_EQ(queue->TakeWord(port), D::ConsoleTransmitWord(
            message->bytes[index], count == 2 ? message->bytes[index + 1] : 0, count));
        EXPECT_EQ(port, D::kConsoleControlStreamIndex);
    }
    for (auto field : {&request.version, &request.flags, &request.value,
                       &request.auxiliary, &request.extra, &request.property}) {
        const auto prior = *field;
        *field = prior + 1;
        EXPECT_FALSE(D::EncodeSurfaceCommand(request));
        *field = prior;
    }
    request.reserved = 1;
    EXPECT_FALSE(D::EncodeSurfaceCommand(request));
    request.reserved = 0;
    request.characters[6] = 'X';
    EXPECT_FALSE(D::EncodeSurfaceCommand(request));
}

TEST(Digi003SurfaceFeedback, TypedDriverAbiValidatesBeforeQueuingAndRequiresMotorPermission) {
    D::SurfaceCommandRequest request{};
    request.kind = D::SurfaceCommandKind::Motor;
    request.component = 7;
    request.value = 1023;
    EXPECT_EQ(D::EncodeSurfaceCommand(request).error(), D::SurfaceFeedbackError::MotorPermissionRequired);
    request.flags = D::kSurfaceCommandAllowMotor;
    auto message = D::EncodeSurfaceCommand(request);
    ASSERT_TRUE(message);
    EXPECT_EQ(message->length, 3U);
    EXPECT_EQ(message->bytes[0], 0xb0);
    EXPECT_EQ(message->bytes[1], 0x3f);
    EXPECT_EQ(message->bytes[2], 0x7f);
    auto queue = std::make_unique<D::ConsoleTransmitQueue>();
    ASSERT_TRUE(queue->Enqueue(std::span(message->bytes).first(message->length)));
    uint8_t port{};
    EXPECT_EQ(queue->TakeWord(port), 0x82b03fe2U);
    EXPECT_EQ(queue->TakeWord(port), 0x817f00e1U);
    request.value = 1024;
    EXPECT_FALSE(D::EncodeSurfaceCommand(request));
    request.value = 0;
    request.component = 8;
    EXPECT_FALSE(D::EncodeSurfaceCommand(request));
    request.component = 0;
    request.reserved = 1;
    EXPECT_FALSE(D::EncodeSurfaceCommand(request));
    request.reserved = 0;
    request.characters[0] = 1;
    EXPECT_FALSE(D::EncodeSurfaceCommand(request));
    request.characters[0] = 0;
    request.flags = 2;
    EXPECT_FALSE(D::EncodeSurfaceCommand(request));
    request.flags = 0;
    request.kind = static_cast<D::SurfaceCommandKind>(99);
    EXPECT_FALSE(D::EncodeSurfaceCommand(request));
    request.kind = D::SurfaceCommandKind::Ring;
    request.auxiliary = 1;
    EXPECT_FALSE(D::EncodeSurfaceCommand(request));
    request.auxiliary = 0;
    request.version = 2;
    EXPECT_FALSE(D::EncodeSurfaceCommand(request));
}

TEST(Digi003SurfaceFeedback, EveryTypedCommandMatchesItsPureEncoder) {
    const auto check = []<size_t N>(const D::SurfaceCommandRequest& request,
        const std::expected<std::array<uint8_t, N>, D::SurfaceFeedbackError>& expected) {
        ASSERT_TRUE(expected);
        const auto actual = D::EncodeSurfaceCommand(request);
        ASSERT_TRUE(actual);
        EXPECT_EQ(actual->length, N);
        EXPECT_TRUE(std::equal(expected->begin(), expected->end(), actual->bytes.begin()));
    };
    D::SurfaceCommandRequest request{};
    request.component = 7;
    request.kind = D::SurfaceCommandKind::Button;
    request.value = 2;
    request.auxiliary = 3;
    check(request, D::EncodeButtonLed(7, 2, 3));
    request = {};
    request.kind = D::SurfaceCommandKind::Ring;
    request.value = 0x7ff;
    check(request, D::EncodeRingBitmap(0, 0x7ff));
    request = {};
    request.kind = D::SurfaceCommandKind::Meter;
    request.value = 31;
    request.auxiliary = 3;
    check(request, D::EncodeMeterBitmap(0, 31, 3));
    request = {};
    request.kind = D::SurfaceCommandKind::Display;
    request.component = 16;
    request.characters = {'T', 'r', 'a', 'c', 'k', ' ', '1'};
    check(request, D::EncodeDisplayCell(16, request.characters));
    request = {};
    request.kind = D::SurfaceCommandKind::LedProperty;
    request.component = 10;
    request.value = 19;
    request.auxiliary = 1;
    request.extra = static_cast<uint32_t>(D::SurfaceLedClass::RedGreenSwitch);
    request.property = 2;
    check(request, D::EncodeLedProperty(10, 19, D::SurfaceLedClass::RedGreenSwitch, 2, true));
    request = {};
    request.kind = D::SurfaceCommandKind::RingPattern;
    request.value = 3;
    request.auxiliary = 5;
    check(request, D::EncodeRingPattern(0, 3, 5));
    request = {};
    request.kind = D::SurfaceCommandKind::MeterPlanes;
    request.value = 31;
    request.auxiliary = 15;
    request.extra = 24;
    check(request, D::EncodeMeterPlanes(0, 31, 15, 24));
    request = {};
    request.kind = D::SurfaceCommandKind::MeterLevels;
    request.value = 4;
    request.auxiliary = 1;
    request.extra = 1;
    request.property = 1;
    check(request, D::EncodeMeterLevels(0, 4, 1, 1, 1));
}

TEST(Digi003SurfaceFeedback, ExistingQueuePreservesCompleteMessagesAndFinalSingleByte) {
    D::ConsoleTransmitQueue queue;
    const auto ring = D::EncodeRingBitmap(7, 0x7ff);
    const auto meter = D::EncodeMeterBitmap(0, 0x1f, 0);
    const std::array<uint8_t, 7> characters{0xff, 0x80, 0xf7, 0, 1, 2, 3};
    const auto display = D::EncodeDisplayCell(0x1f, characters);
    ASSERT_TRUE(ring);
    ASSERT_TRUE(meter);
    ASSERT_TRUE(display);
    for (const std::span<const uint8_t> message :
         {std::span<const uint8_t>(*ring), std::span<const uint8_t>(*meter),
          std::span<const uint8_t>(*display)}) {
        ASSERT_TRUE(queue.Enqueue(message));
        size_t offset = 0;
        while (offset < message.size()) {
            uint8_t stream{};
            const auto word = queue.TakeWord(stream);
            EXPECT_EQ(stream, D::kConsoleControlStreamIndex);
            const auto count = word & 15;
            ASSERT_TRUE(count == 1 || count == 2);
            EXPECT_EQ((word >> 16) & 255, message[offset++]);
            if (count == 2) {
                ASSERT_LT(offset, message.size());
                EXPECT_EQ((word >> 8) & 255, message[offset++]);
            }
        }
        D::ConsoleTransmitStatus status{};
        ASSERT_TRUE(queue.Snapshot(status));
        EXPECT_EQ(status.pendingBytes, 0U);
    }
}
} // namespace
