// SPDX-License-Identifier: Apache-2.0
#include "../../tools/Digi003MackieAdapter.hpp"
#include <gtest/gtest.h>

namespace D = ASFW::Audio::Digi003;
namespace M = D::Mackie;

TEST(Digi003Mackie, CaptureFollowerDrainsBacklogAndResynchronizesAfterOverwrite) {
    M::CaptureFollow follow{100, 0};
    EXPECT_FALSE(follow.Observe(8100, 0, 101));
    follow.cursor = 124;
    EXPECT_TRUE(follow.Behind(8100));
    EXPECT_TRUE(follow.Observe(8100, 0, 4005));
    EXPECT_EQ(follow.cursor, 4004U);
    // Drain all surviving 4096 records in 24-record pages without an idle sleep.
    unsigned pages = 0;
    while (follow.Behind(8100)) {
        EXPECT_FALSE(follow.Observe(8100, 0, follow.cursor + 1));
        follow.cursor = std::min(follow.cursor + 24, uint64_t{8100});
        ++pages;
    }
    EXPECT_EQ(pages, 171U);
    EXPECT_FALSE(follow.Behind(8100));
    EXPECT_TRUE(follow.Observe(8101, 1, 8101));
    EXPECT_EQ(follow.cursor, 8100U);
    EXPECT_TRUE(follow.Observe(0, 0, 0));
    EXPECT_EQ(follow.cursor, 0U);
}

TEST(Digi003Mackie, AllFaderValuesAndChannelsRoundTripWithinNativeResolution) {
    M::Adapter adapter(true);
    for (uint32_t channel = 0; channel < 8; ++channel) {
        for (int32_t value = 0; value <= 1023; ++value) {
            const auto message = adapter.Input({D::SurfaceEventKind::Fader, channel, 3, value});
            ASSERT_TRUE(message);
            EXPECT_EQ((*message)[0], 0xe0 + channel);
            const auto feedback = adapter.Feedback(*message);
            ASSERT_EQ(feedback.size(), 1U);
            EXPECT_EQ(feedback[0].value, uint32_t(value));
            EXPECT_TRUE(D::EncodeSurfaceCommand(feedback[0]));
        }
    }
}

TEST(Digi003Mackie, MotorsRequireExplicitPermissionKnownPositionAndNoTouch) {
    const M::Message target{0xe0, 127, 127};
    M::Adapter disarmed;
    EXPECT_TRUE(disarmed.Feedback(target).empty());
    disarmed.Input({D::SurfaceEventKind::Fader, 0, 3, 300});
    EXPECT_TRUE(disarmed.Feedback(target).empty());
    M::Adapter armed(true);
    EXPECT_TRUE(armed.Feedback(target).empty());
    armed.Input({D::SurfaceEventKind::Switch, 0, 3, 1});
    EXPECT_TRUE(armed.Feedback(target).empty());
    armed.Input({D::SurfaceEventKind::Fader, 0, 3, 300});
    EXPECT_TRUE(armed.Feedback(target).empty());
    const auto release = armed.Input({D::SurfaceEventKind::Switch, 0, 3, 0});
    ASSERT_TRUE(release);
    EXPECT_EQ(*release, (M::Message{0x90, 0x68, 0}));
    ASSERT_TRUE(armed.PendingMotor(0));
    EXPECT_EQ(armed.PendingMotor(0)->value, 1023U);
    armed.ReleaseAll();
    EXPECT_FALSE(armed.PendingMotor(0));
}

TEST(Digi003Mackie, StripButtonsAndTouchSendBothEdgesWithoutZeroNormalization) {
    M::Adapter adapter;
    for (uint32_t channel = 0; channel < 8; ++channel) {
        constexpr uint8_t bases[]{0x18, 0x08, 0x10, 0x68};
        for (uint32_t row = 0; row < 4; ++row) {
            auto on = adapter.Input({D::SurfaceEventKind::Switch, channel, row, 1});
            auto off = adapter.Input({D::SurfaceEventKind::Switch, channel, row, 0});
            ASSERT_TRUE(on); ASSERT_TRUE(off);
            EXPECT_EQ(*on, (M::Message{0x90, uint8_t(bases[row] + channel), 127}));
            EXPECT_EQ(*off, (M::Message{0x90, uint8_t(bases[row] + channel), 0}));
        }
    }
}

TEST(Digi003Mackie, TransportAndModeChangedBankReleaseUseCorrectNotes) {
    M::Adapter adapter;
    for (const auto pair : {std::pair{9U, 0x5d}, {10U, 0x5e}, {11U, 0x5f}}) {
        const auto message = adapter.Input({D::SurfaceEventKind::Switch, 14, pair.first, 1});
        ASSERT_TRUE(message);
        EXPECT_EQ((*message)[1], pair.second);
    }
    EXPECT_EQ(adapter.Input({D::SurfaceEventKind::Switch, 13, 5, 1})->at(1), 0x2e);
    adapter.Input({D::SurfaceEventKind::Switch, 13, 3, 1});
    EXPECT_EQ(adapter.Input({D::SurfaceEventKind::Switch, 13, 5, 0})->at(1), 0x2e);
    EXPECT_EQ(adapter.Input({D::SurfaceEventKind::Switch, 13, 5, 1})->at(1), 0x30);
    const auto releases = adapter.ReleaseAll();
    EXPECT_EQ(releases.size(), 4U);
    for (const auto& message : releases) EXPECT_EQ(message[2], 0);
}

TEST(Digi003Mackie, EncoderAndJogPreserveDirectionAndBoundMagnitude) {
    M::Adapter adapter;
    EXPECT_EQ(*adapter.Input({D::SurfaceEventKind::Encoder, 7, 4, 63}), (M::Message{0xb0, 0x17, 63}));
    EXPECT_EQ(*adapter.Input({D::SurfaceEventKind::Encoder, 0, 4, -64}), (M::Message{0xb0, 0x10, 127}));
    EXPECT_EQ(*adapter.Input({D::SurfaceEventKind::Jog, 14, 14, -2}), (M::Message{0xb0, 0x3c, 0x42}));
    EXPECT_FALSE(adapter.Input({D::SurfaceEventKind::Encoder, 8, 4, 1}));
    EXPECT_FALSE(adapter.Input({D::SurfaceEventKind::Encoder, 0, 4, 0}));
    EXPECT_FALSE(adapter.Input({D::SurfaceEventKind::Shuttle, 14, 13, 1}));
}

TEST(Digi003Mackie, FeedbackLedStatesAndEveryRingModeEncodeValidNativeCommands) {
    M::Adapter adapter;
    for (uint8_t note = 8; note < 32; ++note) {
        for (uint8_t state : {0, 1, 127}) {
            const auto commands = adapter.Feedback(M::Message{0x90, note, state});
            ASSERT_EQ(commands.size(), 1U);
            EXPECT_EQ(commands[0].component, uint32_t(note & 7));
            EXPECT_EQ(commands[0].auxiliary, state == 1 ? 3U : state == 127 ? 1U : 0U);
            EXPECT_TRUE(D::EncodeSurfaceCommand(commands[0]));
        }
        const auto off = adapter.Feedback(M::Message{0x80, note, 64});
        ASSERT_EQ(off.size(), 1U);
        EXPECT_EQ(off[0].auxiliary, 0U);
    }
    for (uint8_t mode = 0; mode < 4; ++mode) for (uint8_t position = 0; position <= 11; ++position) {
        const auto commands = adapter.Feedback(M::Message{0xb0, 0x30, uint8_t(mode << 4 | position)});
        ASSERT_EQ(commands.size(), 1U);
        EXPECT_TRUE(D::EncodeSurfaceCommand(commands[0]));
        if (!position) EXPECT_EQ(commands[0].value, 0U);
    }
}

TEST(Digi003Mackie, PartialLcdUpdatesPreserveCellsAndPadSixCharacterEndCells) {
    M::Adapter adapter;
    M::Message initial{0xf0, 0, 0, 0x66, 0x14, 0x12, 0};
    initial.insert(initial.end(), 112, 'A');
    initial.push_back(0xf7);
    const auto commands = adapter.Feedback(initial);
    ASSERT_EQ(commands.size(), 16U);
    for (size_t cell = 0; cell < 16; ++cell) {
        EXPECT_EQ(commands[cell].component, (cell / 8) * 16 + cell % 8);
        EXPECT_EQ(commands[cell].characters[6], cell % 8 == 7 ? ' ' : 'A');
        EXPECT_TRUE(D::EncodeSurfaceCommand(commands[cell]));
    }
    auto update = adapter.Feedback(M::Message{0xf0, 0, 0, 0x66, 0x14, 0x12, 6, 'B', 'C', 0xf7});
    ASSERT_EQ(update.size(), 2U);
    EXPECT_EQ(update[0].characters[6], 'B');
    EXPECT_EQ(update[1].characters[0], 'C');
    EXPECT_EQ(update[1].characters[1], 'A');
    EXPECT_TRUE(adapter.Feedback(M::Message{0xf0, 0, 0, 0x66, 0x14, 0x12, 112, 'B', 0xf7}).empty());
}

TEST(Digi003Mackie, FramerHandlesRunningStatusRealtimeFragmentationAndRejectsOverflow) {
    M::Framer parser;
    std::vector<M::Message> messages;
    for (uint8_t byte : M::Message{0x90, 0x10, 127, 0xf8, 0x11, 0,
                                   0xf0, 0, 0, 0x66, 0x14, 0x12, 0, 'A', 0xf7}) {
        const auto result = parser.Feed(byte);
        ASSERT_TRUE(result);
        if (*result) messages.push_back(**result);
    }

    ASSERT_EQ(messages.size(), 3U);
    EXPECT_EQ(messages[1], (M::Message{0x90, 0x11, 0}));
    EXPECT_EQ(messages[2].back(), 0xf7);
    parser.Feed(0xf0);
    for (unsigned i = 0; i < 255; ++i) ASSERT_TRUE(parser.Feed(1));
    EXPECT_FALSE(parser.Feed(1));
    EXPECT_FALSE(parser.Feed(1));
}

TEST(Digi003Mackie, MackieQueryAndChallengeReplyConfirmOwnEmulatedIdentity) {
    M::Handshake handshake;
    const auto query = handshake.Receive(M::Message{0xf0, 0, 0, 0x66, 0x14, 0, 0xf7});
    ASSERT_TRUE(query);
    ASSERT_TRUE(*query);
    EXPECT_EQ(**query, M::Handshake::Query());
    M::Message reply{0xf0, 0, 0, 0x66, 0x14, 2};
    reply.insert(reply.end(), M::Handshake::serial.begin(), M::Handshake::serial.end());
    reply.insert(reply.end(), M::Handshake::response.begin(), M::Handshake::response.end());
    reply.push_back(0xf7);
    const auto confirmation = handshake.Receive(reply);
    ASSERT_TRUE(confirmation);
    ASSERT_TRUE(*confirmation);
    EXPECT_EQ((**confirmation)[5], 3);
    EXPECT_EQ((**confirmation).size(), 14U);
    reply[13] ^= 1;
    EXPECT_FALSE(handshake.Receive(reply));
    EXPECT_TRUE(handshake.Receive(M::Message{0xf0, 0x13, 2, 0, 0xf7}));
}

TEST(Digi003Mackie, MeterFeedbackMapsAllChannelsAndPreservesClipOnLevelUpdates) {
    M::Adapter adapter;
    for (uint8_t channel = 0; channel < 8; ++channel) {
        auto level = adapter.Feedback(M::Message{0xd0, uint8_t(channel << 4 | 12)});
        ASSERT_EQ(level.size(), 1U);
        EXPECT_EQ(level[0].component, channel);
        EXPECT_EQ(level[0].value, 4U);
        EXPECT_TRUE(D::EncodeSurfaceCommand(level[0]));
        EXPECT_EQ(adapter.Feedback(M::Message{0xd0, uint8_t(channel << 4 | 14)})[0].extra, 1U);
        EXPECT_EQ(adapter.Feedback(M::Message{0xd0, uint8_t(channel << 4 | 0)})[0].extra, 1U);
        EXPECT_EQ(adapter.Feedback(M::Message{0xd0, uint8_t(channel << 4 | 15)})[0].extra, 0U);
    }
}

TEST(Digi003Mackie, MeterDecayEventuallyClearsLevelWithoutClearingClip) {
    M::Adapter adapter;
    adapter.Feedback(M::Message{0xd0, 0x0c});
    adapter.Feedback(M::Message{0xd0, 0x0e});
    EXPECT_TRUE(adapter.DecayMeters(299).empty());
    EXPECT_TRUE(adapter.DecayMeters(1).empty());
    auto commands = adapter.DecayMeters(300);
    ASSERT_EQ(commands.size(), 1U);
    EXPECT_EQ(commands[0].value, 3U);
    commands = adapter.DecayMeters(3000);
    ASSERT_EQ(commands.size(), 1U);
    EXPECT_EQ(commands[0].value, 0U);
    EXPECT_EQ(commands[0].extra, 1U);
}

TEST(Digi003Mackie, NativeReceiveBytesDecodeIntoMackieWithoutNoteOffNormalization) {
    D::SurfaceInputDecoder decoder;
    M::Adapter adapter;
    std::vector<M::Message> messages;
    // Touch, full-scale fader, touch release, play press, play release.
    for (uint8_t byte : M::Message{0x90, 3, 0x40, 0xb0, 0x38, 127, 0x90, 3, 0,
                                  0x90, 10, 0x4e, 0x90, 10, 0x0e}) {
        const auto event = decoder.Feed(byte);
        ASSERT_TRUE(event);
        if (*event) if (auto message = adapter.Input(**event)) messages.push_back(*message);
    }
    ASSERT_EQ(messages.size(), 5U);
    EXPECT_EQ(messages[0], (M::Message{0x90, 0x68, 127}));
    EXPECT_EQ(messages[1], (M::Message{0xe0, 127, 127}));
    EXPECT_EQ(messages[2], (M::Message{0x90, 0x68, 0}));
    EXPECT_EQ(messages[3], (M::Message{0x90, 0x5e, 127}));
    EXPECT_EQ(messages[4], (M::Message{0x90, 0x5e, 0}));
}
