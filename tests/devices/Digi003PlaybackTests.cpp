// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2012,2015 Robin Gareus <robin@gareus.org>
// Copyright (C) 2012 Damien Zammit <damien@zamaudio.com>
// Copyright (c) 2026 ASFireWire Project
//
// Known-answer byte vectors from x42/003amdtp digiselftest.c at
// aed4d8ab187d2a4ea63d9d3486852a6e1cea8ddc; new ASFW framing/lifecycle tests.

#include "Audio/Wire/Digi003/Digi003PlaybackCodec.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <limits>
#include <vector>

namespace {
namespace Digi = ASFW::Audio::Digi003;
using Error = Digi::PlaybackEncodeError;

struct KnownAnswer {
    uint8_t input;
    uint32_t secondChannel;
    std::array<uint8_t, 18> output;
};
constexpr std::array<KnownAnswer, 5> kAnswers{{
    {0x14, 4, {0x14, 0x2c, 0xb3, 0xad, 0x16, 0x2a, 0xb5, 0xab, 0x04, 0x6c, 0xf3, 0x8d, 0x72, 0x5e, 0x31, 0x4f, 0, 0}},
    {0x49, 6, {0x49, 0xc6, 0xda, 0xe5, 0x1b, 0x24, 0xf5, 0x8b, 0x74, 0x5c, 0x33, 0x4d, 0xc2, 0xde, 0xe1, 0x1f, 0, 0}},
    {0xfd, 6, {0xfd, 0x82, 0x7e, 0x51, 0x3f, 0, 0xfd, 0x82, 0x7e, 0x51, 0x3f, 0, 0, 0, 0, 0, 0, 0}},
    {0x05, 6, {0x05, 0x6b, 0xf4, 0x8c, 0x73, 0x5d, 0x37, 0x49, 0xc6, 0xda, 0xe5, 0x1b, 0x24, 0xbc, 0xa3, 0x0d, 0x62, 0xfe}},
    {0x85, 4, {0x85, 0x7b, 0x54, 0x3c, 0xc6, 0xda, 0xe5, 0x1b, 0x24, 0xbc, 0xa3, 0x0d, 0x62, 0xfe, 0x81, 0x7f, 0, 0}},
}};

TEST(Digi003Dot, UpstreamKnownAnswers) {
    for (const auto& answer : kAnswers) {
        Digi::DotTransform transform;
        for (uint32_t channel = 0; channel < 18; ++channel) {
            const uint8_t input = channel == 0 || channel == answer.secondChannel ? answer.input : 0;
            EXPECT_EQ(transform.Encode(input), answer.output[channel]) << unsigned(answer.input) << ":" << channel;
        }
    }
}

TEST(Digi003Dot, EveryImpulseTerminatesWithinFourteenTrailingBytesAndResetRestoresIt) {
    for (uint32_t byte = 0; byte < 256; ++byte) {
        Digi::DotTransform transform;
        EXPECT_EQ(transform.Encode(static_cast<uint8_t>(byte)), byte);
        std::array<uint8_t, 40> first{};
        for (auto& value : first) value = transform.Encode(0);
        EXPECT_TRUE(std::all_of(first.begin() + 14, first.end(), [](auto value) { return value == 0; }));
        transform.Reset();
        EXPECT_EQ(transform.Encode(static_cast<uint8_t>(byte)), byte);
        for (auto expected : first) EXPECT_EQ(transform.Encode(0), expected);
    }
}

TEST(Digi003Dot, LongZeroRunCannotWrapTailAndRestartOldSalt) {
    Digi::DotTransform transform;
    EXPECT_EQ(transform.Encode(0x08), 0x08);
    for (uint32_t i = 0; i < 14; ++i) (void)transform.Encode(0);
    for (uint32_t i = 0; i < 2'000'000; ++i) ASSERT_EQ(transform.Encode(0), 0);
    EXPECT_EQ(transform.Encode(0x85), 0x85);
    EXPECT_EQ(transform.Encode(0), 0x7b);
}

TEST(Digi003Dot, ExhaustivePairsAndContinuousStreamMatchPinnedUpstreamFingerprints) {
    // FNV-1a over actual output from separately compiled upstream digimagic.c.
    // Every ordered byte pair + 32 zeros, then a seeded million-byte stream.
    uint64_t fingerprint = 14695981039346656037ULL;
    auto append = [&](Digi::DotTransform& transform, uint8_t input) {
        fingerprint = (fingerprint ^ transform.Encode(input)) * 1099511628211ULL;
    };
    for (uint32_t first = 0; first < 256; ++first) {
        for (uint32_t second = 0; second < 256; ++second) {
            Digi::DotTransform transform;
            append(transform, static_cast<uint8_t>(first));
            append(transform, static_cast<uint8_t>(second));
            for (uint32_t i = 0; i < 32; ++i) append(transform, 0);
        }
    }
    EXPECT_EQ(fingerprint, 0xb5a506c92c8ce725ULL);
    Digi::DotTransform transform;
    uint32_t random = 0x0030a07e;
    for (uint32_t i = 0; i < 1'000'000; ++i) {
        random = random * 1664525U + 1013904223U;
        uint8_t input = static_cast<uint8_t>(random >> 24U);
        if (i % 100U < 40U) input = 0;
        if (i % 9991U == 0) transform.Reset();
        append(transform, input);
    }
    EXPECT_EQ(fingerprint, 0x0ec819ff0cbc80e5ULL);
}

TEST(Digi003Playback, UpstreamKnownAnswersSurviveMidiSlotAndAM824Framing) {
    for (const auto& answer : kAnswers) {
        Digi::Digi003PlaybackCodec codec;
        ASSERT_TRUE(codec.Configure(48000));
        std::vector<int32_t> samples(18);
        samples[0] = samples[answer.secondChannel] = int32_t{answer.input} << 8;
        std::array<uint8_t, 76> bytes{};
        ASSERT_TRUE(codec.EncodeFrames(samples, 1, bytes));
        EXPECT_EQ(ASFW::FW::ReadBE32(bytes.data()), 0x80000000U);
        for (uint32_t channel = 0; channel < 18; ++channel) {
            EXPECT_EQ(bytes[4 + 4 * channel], 0x40);
            EXPECT_EQ(bytes[5 + 4 * channel], 0);
            EXPECT_EQ(bytes[6 + 4 * channel], answer.output[channel]);
            EXPECT_EQ(bytes[7 + 4 * channel], 0);
        }
    }
}

TEST(Digi003Playback, Signed24ExtremesAndLabelBytesAreNotScrambled) {
    Digi::Digi003PlaybackCodec codec;
    ASSERT_TRUE(codec.Configure(96000));
    const std::array<int32_t, 10> samples{
        0, 1, -1, 8388607, -8388608, 0x123456, 0xff, 0x100, -256, 0xabcdef};
    std::array<uint8_t, 44> bytes{};
    ASSERT_TRUE(codec.EncodeFrames(samples, 1, bytes));
    Digi::DotTransform transform;
    for (uint32_t i = 0; i < samples.size(); ++i) {
        const uint32_t pcm = static_cast<uint32_t>(samples[i]) & 0xffffffU;
        EXPECT_EQ(bytes[4 + i * 4], 0x40);
        EXPECT_EQ(bytes[5 + i * 4], (pcm >> 16U) & 0xffU);
        EXPECT_EQ(bytes[6 + i * 4], transform.Encode(static_cast<uint8_t>(pcm >> 8U)));
        EXPECT_EQ(bytes[7 + i * 4], pcm & 0xffU);
    }
}

TEST(Digi003Playback, StateCrossesLastChannelIntoNextFrameAndDoesNotTouchMidi) {
    for (uint32_t rate : {44100U, 48000U, 88200U, 96000U}) {
        Digi::Digi003PlaybackCodec codec;
        ASSERT_TRUE(codec.Configure(rate));
        const auto channels = *Digi::PcmChannels(rate);
        const auto stride = 4U * (channels + 1U);
        std::vector<int32_t> samples(channels * 3U);
        samples[channels - 1] = 0x8500;
        std::vector<uint8_t> bytes(*codec.PayloadBytes(3), 0xa5);
        ASSERT_TRUE(codec.EncodeFrames(samples, 3, bytes));
        EXPECT_EQ(bytes[(channels - 1) * 4U + 6U], 0x85);
        EXPECT_EQ(bytes[stride + 6U], 0x7b);
        EXPECT_EQ(bytes[stride + 10U], 0x54);
        for (uint32_t frame = 0; frame < 3; ++frame) {
            EXPECT_EQ(ASFW::FW::ReadBE32(bytes.data() + frame * stride), 0x80000000U);
        }
    }
}

TEST(Digi003Playback, PacketChunkingDoesNotResetStreamState) {
    for (uint32_t rate : {44100U, 48000U, 88200U, 96000U}) {
        Digi::Digi003PlaybackCodec whole;
        ASSERT_TRUE(whole.Configure(rate));
        auto chunked = whole;
        const auto channels = *Digi::PcmChannels(rate);
        constexpr std::size_t frames = 67;
        std::vector<int32_t> samples(frames * channels);
        uint32_t random = 0x0030a07e;
        for (auto& sample : samples) {
            random = random * 1664525U + 1013904223U;
            sample = static_cast<int32_t>(random & 0xffffffU);
        }
        std::vector<uint8_t> expected(*whole.PayloadBytes(frames));
        ASSERT_TRUE(whole.EncodeFrames(samples, frames, expected));
        std::vector<uint8_t> actual(expected.size(), 0xa5);
        std::size_t consumed = 0;
        for (std::size_t count : {1U, 6U, 0U, 5U, 10U, 32U, 13U}) {
            const auto bytesPerFrame = *whole.PayloadBytes(1);
            ASSERT_TRUE(chunked.EncodeFrames(std::span(samples).subspan(consumed * channels, count * channels),
                count, std::span(actual).subspan(consumed * bytesPerFrame, count * bytesPerFrame)));
            consumed += count;
        }
        ASSERT_EQ(consumed, frames);
        EXPECT_EQ(actual, expected);
    }
}

TEST(Digi003Playback, LiteralSilenceIsNotEncodedZeroAndDoesNotAdvanceOrResetState) {
    Digi::Digi003PlaybackCodec codec;
    ASSERT_TRUE(codec.Configure(48000));
    std::vector<int32_t> samples(18);
    samples.back() = 0x8500;
    std::array<uint8_t, 76> bytes{};
    ASSERT_TRUE(codec.EncodeFrames(samples, 1, bytes));
    auto baseline = codec;
    auto encodedZero = codec;
    std::fill(samples.begin(), samples.end(), 0);
    std::vector<uint8_t> silence(*codec.PayloadBytes(5));
    ASSERT_TRUE(codec.EncodeSilence(5, silence));
    for (std::size_t word = 0; word < silence.size() / 4U; ++word) {
        EXPECT_EQ(ASFW::FW::ReadBE32(silence.data() + word * 4U),
                  word % 19U == 0 ? 0x80000000U : 0x40000000U);
    }
    std::array<uint8_t, 76> expected{}, actual{}, zero{};
    ASSERT_TRUE(baseline.EncodeFrames(samples, 1, expected));
    ASSERT_TRUE(codec.EncodeFrames(samples, 1, actual));
    ASSERT_TRUE(encodedZero.EncodeFrames(samples, 1, zero));
    EXPECT_EQ(actual, expected);
    EXPECT_EQ(actual, zero);
    EXPECT_EQ(actual[6], 0x7b);
    EXPECT_EQ(silence[6], 0);
}

TEST(Digi003Playback, ResetAndSuccessfulReconfigureAreExplicitStreamBoundaries) {
    Digi::Digi003PlaybackCodec codec;
    ASSERT_TRUE(codec.Configure(48000));
    std::vector<int32_t> samples(18);
    samples.back() = 0x8500;
    std::array<uint8_t, 76> bytes{};
    ASSERT_TRUE(codec.EncodeFrames(samples, 1, bytes));
    codec.Reset();
    std::fill(samples.begin(), samples.end(), 0);
    ASSERT_TRUE(codec.EncodeFrames(samples, 1, bytes));
    EXPECT_EQ(bytes[6], 0);
    samples.back() = 0x8500;
    ASSERT_TRUE(codec.EncodeFrames(samples, 1, bytes));
    ASSERT_TRUE(codec.Configure(96000));
    EXPECT_EQ(codec.PayloadBytes(1), 44U);
    std::array<int32_t, 10> zeros{};
    std::array<uint8_t, 44> small{};
    ASSERT_TRUE(codec.EncodeFrames(zeros, 1, small));
    EXPECT_EQ(small[6], 0);
}

TEST(Digi003Playback, InvalidCallsCannotPartiallyWriteOrAdvanceState) {
    Digi::Digi003PlaybackCodec codec;
    ASSERT_TRUE(codec.Configure(48000));
    std::vector<int32_t> samples(18);
    samples.back() = 0x8500;
    std::array<uint8_t, 76> frame{};
    ASSERT_TRUE(codec.EncodeFrames(samples, 1, frame));
    auto baseline = codec;
    frame.fill(0xa5);
    EXPECT_EQ(codec.EncodeFrames(std::span(samples).first(17), 1, frame),
              std::unexpected(Error::InvalidSampleCount));
    EXPECT_EQ(codec.EncodeFrames(samples, 1, std::span(frame).first(75)),
              std::unexpected(Error::InvalidOutputSize));
    std::array<uint8_t, 77> oversized{};
    oversized.fill(0xa5);
    EXPECT_EQ(codec.EncodeFrames(samples, 1, oversized), std::unexpected(Error::InvalidOutputSize));
    EXPECT_EQ(codec.EncodeSilence(1, oversized), std::unexpected(Error::InvalidOutputSize));
    EXPECT_EQ(codec.Configure(32000), std::unexpected(Error::UnsupportedRate));
    EXPECT_EQ(codec.PayloadBytes(std::numeric_limits<std::size_t>::max()),
              std::unexpected(Error::SizeOverflow));
    EXPECT_EQ(codec.EncodeFrames({}, std::numeric_limits<std::size_t>::max(), frame),
              std::unexpected(Error::SizeOverflow));
    EXPECT_EQ(codec.EncodeSilence(std::numeric_limits<std::size_t>::max(), frame),
              std::unexpected(Error::SizeOverflow));
    EXPECT_TRUE(std::all_of(frame.begin(), frame.end(), [](auto byte) { return byte == 0xa5; }));
    EXPECT_TRUE(std::all_of(oversized.begin(), oversized.end(), [](auto byte) { return byte == 0xa5; }));
    std::fill(samples.begin(), samples.end(), 0);
    std::array<uint8_t, 76> expected{};
    ASSERT_TRUE(codec.EncodeFrames(samples, 1, frame));
    ASSERT_TRUE(baseline.EncodeFrames(samples, 1, expected));
    EXPECT_EQ(frame, expected);
}

TEST(Digi003Playback, UnconfiguredAndEmptyPayloadsAreDistinct) {
    Digi::Digi003PlaybackCodec codec;
    EXPECT_EQ(codec.PayloadBytes(0), std::unexpected(Error::NotConfigured));
    EXPECT_EQ(codec.EncodeFrames({}, 0, {}), std::unexpected(Error::NotConfigured));
    EXPECT_EQ(codec.EncodeSilence(0, {}), std::unexpected(Error::NotConfigured));
    ASSERT_TRUE(codec.Configure(44100));
    EXPECT_EQ(codec.PayloadBytes(0), 0U);
    EXPECT_TRUE(codec.EncodeFrames({}, 0, {}));
    EXPECT_TRUE(codec.EncodeSilence(0, {}));
    std::array<uint8_t, 1> extra{0xa5};
    EXPECT_EQ(codec.EncodeFrames({}, 0, extra), std::unexpected(Error::InvalidOutputSize));
    EXPECT_EQ(extra[0], 0xa5);
}

TEST(Digi003Playback, WireOutputSupportsUnalignedStorageAndRetainsCanaries) {
    Digi::Digi003PlaybackCodec codec;
    ASSERT_TRUE(codec.Configure(48000));
    std::array<int32_t, 18> samples{};
    std::array<uint8_t, 78> bytes{};
    bytes.fill(0xa5);
    ASSERT_TRUE(codec.EncodeFrames(samples, 1, std::span(bytes).subspan(1, 76)));
    EXPECT_EQ(bytes.front(), 0xa5);
    EXPECT_EQ(bytes.back(), 0xa5);
    EXPECT_EQ(bytes[1], 0x80);
    EXPECT_EQ(bytes[5], 0x40);
}

TEST(Digi003Playback, SilenceAndPayloadGeometryMatchAllReferenceRates) {
    for (uint32_t rate : {44100U, 48000U, 88200U, 96000U}) {
        Digi::Digi003PlaybackCodec codec;
        ASSERT_TRUE(codec.Configure(rate));
        const auto channels = *Digi::PcmChannels(rate);
        EXPECT_EQ(codec.PayloadBytes(7), 7U * (channels + 1U) * 4U);
        std::vector<uint8_t> bytes(*codec.PayloadBytes(7), 0xa5);
        ASSERT_TRUE(codec.EncodeSilence(7, bytes));
        for (uint32_t frame = 0; frame < 7; ++frame) {
            const auto offset = frame * (channels + 1U) * 4U;
            EXPECT_EQ(ASFW::FW::ReadBE32(bytes.data() + offset), 0x80000000U);
            for (uint32_t channel = 0; channel < channels; ++channel) {
                EXPECT_EQ(ASFW::FW::ReadBE32(bytes.data() + offset + 4U * (channel + 1U)), 0x40000000U);
            }
        }
    }
}

} // namespace
