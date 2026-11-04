// SPDX-License-Identifier: Apache-2.0
#include "Audio/Wire/Digi003/Digi003SurfaceInput.hpp"
#include "Audio/Wire/Digi003/Digi003SurfaceFeedback.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <vector>

namespace {
namespace D = ASFW::Audio::Digi003;

TEST(Digi003SurfaceInput, AllSwitchCoordinatesAndColumnZeroRelease) {
    for (uint32_t col = 0; col < 32; ++col) {
        for (uint32_t row = 0; row < 32; ++row) {
            for (uint32_t press = 0; press < 2; ++press) {
                const std::array<uint8_t, 3> message{0x90, static_cast<uint8_t>(row),
                    static_cast<uint8_t>(col | (press << 6))};
                const auto event = D::DecodeSurfaceMessage(message);
                ASSERT_TRUE(event);
                EXPECT_EQ(event->kind, D::SurfaceEventKind::Switch);
                EXPECT_EQ(event->column, col);
                EXPECT_EQ(event->row, row);
                EXPECT_EQ(event->value, press);
            }
        }
    }
}

TEST(Digi003SurfaceInput, AllMotorPositionsDecodeWithoutQuantizationLoss) {
    for (uint32_t ch = 0; ch < 8; ++ch) {
        for (uint32_t position = 0; position < 1024; ++position) {
            const auto message = D::EncodeMotorFader(ch, position);
            ASSERT_TRUE(message);
            const auto event = D::DecodeSurfaceMessage(*message);
            ASSERT_TRUE(event);
            EXPECT_EQ(event->kind, D::SurfaceEventKind::Fader);
            EXPECT_EQ(event->column, ch);
            EXPECT_EQ(event->value, position);
        }
    }
}

TEST(Digi003SurfaceInput, EncoderJogAndShuttleExtremesAndCenter) {
    for (uint32_t cc = 0x40; cc < 0x60; ++cc) {
        for (uint32_t value = 0; value < 128; ++value) {
            const std::array<uint8_t, 3> message{0xb0, static_cast<uint8_t>(cc), static_cast<uint8_t>(value)};
            const auto event = D::DecodeSurfaceMessage(message);
            ASSERT_TRUE(event);
            EXPECT_EQ(event->column, cc & 15);
            if (cc == 0x5e) {
                EXPECT_EQ(event->kind, D::SurfaceEventKind::Shuttle);
                EXPECT_EQ(event->value, std::clamp(static_cast<int>(value) - 8, -7, 7));
            } else {
                EXPECT_EQ(event->kind, cc == 0x4e ? D::SurfaceEventKind::Jog : D::SurfaceEventKind::Encoder);
                EXPECT_EQ(event->value, static_cast<int>(value) - 64);
            }
        }
    }
}

TEST(Digi003SurfaceInput, FragmentationRunningStatusAndRealtimePreserveNativeRelease) {
    D::SurfaceInputDecoder decoder;
    const std::array<uint8_t, 9> bytes{0x90, 3, 0xf8, 0x40, 3, 0, 0xb0, 0x4e, 0x3f};
    std::vector<D::SurfaceEvent> events;
    for (const auto byte : bytes) {
        const auto result = decoder.Feed(byte);
        ASSERT_TRUE(result);
        if (*result) events.push_back(**result);
    }
    ASSERT_EQ(events.size(), 3U);
    EXPECT_EQ(events[0].value, 1);
    EXPECT_EQ(events[1].column, 0U);
    EXPECT_EQ(events[1].row, 3U);
    EXPECT_EQ(events[1].value, 0);
    EXPECT_EQ(events[2].kind, D::SurfaceEventKind::Jog);
    EXPECT_EQ(events[2].value, -1);
}

TEST(Digi003SurfaceInput, MalformedInputIsExplicitAndResynchronizes) {
    D::SurfaceInputDecoder decoder;
    EXPECT_EQ(decoder.Feed(3).error(), D::SurfaceInputError::UnexpectedData);
    ASSERT_TRUE(decoder.Feed(0x90));
    ASSERT_TRUE(decoder.Feed(3));
    EXPECT_EQ(decoder.Feed(0xb0).error(), D::SurfaceInputError::InterruptedMessage);
    ASSERT_TRUE(decoder.Feed(0));
    const auto event = decoder.Feed(0);
    ASSERT_TRUE(event);
    ASSERT_TRUE(*event);
    EXPECT_EQ((**event).kind, D::SurfaceEventKind::Fader);
    decoder.Reset();
    EXPECT_FALSE(decoder.Feed(0));
    EXPECT_FALSE(D::DecodeSurfaceMessage(std::array<uint8_t, 2>{0x90, 0}));
    EXPECT_FALSE(D::DecodeSurfaceMessage(std::array<uint8_t, 3>{0x90, 0x80, 0}));
    EXPECT_FALSE(D::DecodeSurfaceMessage(std::array<uint8_t, 3>{0xb0, 0x60, 0}));
}

TEST(Digi003SurfaceInput, BoundedSysexAndSystemCommonDoNotLeakRunningStatus) {
    D::SurfaceInputDecoder decoder;
    ASSERT_TRUE(decoder.Feed(0xf0));
    for (uint32_t i = 0; i < 256; ++i) ASSERT_TRUE(decoder.Feed(1));
    EXPECT_EQ(decoder.Feed(1).error(), D::SurfaceInputError::SysExTooLong);
    ASSERT_TRUE(decoder.Feed(1));
    ASSERT_TRUE(decoder.Feed(0xf7));
    EXPECT_EQ(decoder.Feed(0).error(), D::SurfaceInputError::UnexpectedData);
    ASSERT_TRUE(decoder.Feed(0xf2));
    ASSERT_TRUE(decoder.Feed(1));
    EXPECT_EQ(decoder.Feed(2).error(), D::SurfaceInputError::UnsupportedMessage);
    EXPECT_FALSE(decoder.Feed(3));
    ASSERT_TRUE(decoder.Feed(0x90));
    ASSERT_TRUE(decoder.Feed(3));
    ASSERT_TRUE(decoder.Feed(0xff));
    EXPECT_FALSE(decoder.Feed(0));
}

TEST(Digi003SurfaceInput, ReceiveTrailerRoutingAndTwoWordTouchRelease) {
    D::SurfaceInputDecoder decoder;
    uint32_t events{};
    for (const auto word : {0x809003e2U, 0x800000e1U}) {
        const auto bytes = D::DecodeSurfaceReceiveWord(word);
        ASSERT_TRUE(bytes);
        for (uint32_t i = 0; i < bytes->count; ++i) {
            const auto result = decoder.Feed(bytes->bytes[i]);
            ASSERT_TRUE(result);
            if (*result) {
                ++events;
                EXPECT_EQ((**result).kind, D::SurfaceEventKind::Switch);
                EXPECT_EQ((**result).column, 0U);
                EXPECT_EQ((**result).row, 3U);
                EXPECT_EQ((**result).value, 0);
            }
        }
    }
    EXPECT_EQ(events, 1U);
    EXPECT_EQ(D::DecodeSurfaceReceiveWord(0x80000000)->count, 0U);
    EXPECT_EQ(D::DecodeSurfaceReceiveWord(0x80900302)->count, 0U);
    EXPECT_FALSE(D::DecodeSurfaceReceiveWord(0x809003e3));
    EXPECT_FALSE(D::DecodeSurfaceReceiveWord(0x829003e2));
}
} // namespace
