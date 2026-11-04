// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (c) 2026 ASFireWire Project
// Private integration tests using the GPL playback codec. See NOTICE.

#include "Audio/Wire/Digi003/Digi003TxPacketProducer.hpp"
#include "Audio/Wire/Digi003/Digi003ProductionTx.hpp"
#include "Audio/Wire/Digi003/Digi003RxPayloadCodec.hpp"
#include "Audio/Wire/Digi003/Digi003SurfaceFeedback.hpp"
#include "Audio/Engine/Direct/Rx/RxAudioPacketProcessor.hpp"
#include "Audio/Engine/Direct/DirectInputWriter.hpp"

#include <gtest/gtest.h>
#include <cmath>
#include <limits>
#include <thread>
#include <vector>

namespace {
namespace Digi = ASFW::Audio::Digi003;
namespace Amdtp = ASFW::Protocols::Audio::AMDTP;
namespace Rx = ASFW::AudioEngine::Direct::Rx;
using Error = Digi::PacketProduceError;
namespace Runtime = ASFW::Audio::Runtime;

void PublishCadence(Runtime::RxSequenceReplayState& replay,
                    std::span<const uint16_t> counts, uint64_t firstFrame = 0) {
    for (auto count : counts) {
        replay.Publish({.firstAudioFrame = firstFrame, .dataBlocks = count});
        firstFrame += count;
    }
}

struct SlotProvider : Amdtp::IAmdtpTxSlotProvider {
    std::array<uint8_t, Digi::Digi003TxPacketProducer::kMaximumPacketBytes + 2> memory{};
    std::vector<std::vector<uint8_t>> packets;
    std::vector<Amdtp::PreparedTxPacket> metadata;
    bool acquire{true}, publish{true}, wrongIndex{false}, nullBytes{false};
    uint32_t capacity{Digi::Digi003TxPacketProducer::kMaximumPacketBytes};
    uint32_t acquisitions{0}, publications{0};

    SlotProvider() { memory.fill(0xa5); }
    bool AcquireWritableSlot(uint64_t index, Amdtp::TxPacketSlotView& out) noexcept override {
        ++acquisitions;
        if (!acquire) return false;
        out = {index + (wrongIndex ? 1U : 0U), nullBytes ? nullptr : memory.data() + 1U, capacity};
        return true;
    }
    bool PublishSlot(const Amdtp::PreparedTxPacket& packet) noexcept override {
        ++publications;
        packets.emplace_back(memory.begin() + 1, memory.begin() + 1 + packet.byteCount);
        metadata.push_back(packet);
        return publish;
    }
    uint32_t SlotCount() const noexcept override { return 1; }
};

TEST(Digi003Packets, PublishedPacketsAlreadyContainFullFramingAndPcm) {
    Digi::Digi003TxPacketProducer producer;
    ASSERT_TRUE(producer.Configure(48000, 4));
    SlotProvider slots;
    std::array<float, 6 * 18> samples{};
    samples[0] = 1.0f;
    samples[1] = -1.0f;
    Amdtp::HostAudioBufferView host{samples.data(), 0, 6, 0, 18};
    const auto packet = producer.Produce(slots, 0, &host);
    ASSERT_TRUE(packet);
    ASSERT_EQ(slots.packets.size(), 1U);
    EXPECT_EQ(packet->framesInPacket, 6U);
    EXPECT_EQ(packet->firstAudioFrame, 0U);
    EXPECT_EQ(packet->byteCount, 464U);
    EXPECT_EQ(packet->syt, 0xffff);
    EXPECT_EQ(packet->dbc, 0);
    EXPECT_EQ(packet->isochTag, 1);
    EXPECT_EQ(packet->isochSync, 0);
    EXPECT_EQ(producer.NextFrame(), 6U);
    EXPECT_EQ(producer.NextPacket(), 1U);
    EXPECT_EQ(producer.PublishedPackets(), 1U);
    const auto& bytes = slots.packets[0];
    EXPECT_EQ(ASFW::FW::ReadBE32(bytes.data()), 0x04130000U);
    EXPECT_EQ(ASFW::FW::ReadBE32(bytes.data() + 4), 0x9002ffffU);
    Digi::Digi003PlaybackCodec oracle;
    ASSERT_TRUE(oracle.Configure(48000));
    std::array<int32_t, 6 * 18> pcm{};
    pcm[0] = 8388607;
    pcm[1] = -8388607;
    std::array<uint8_t, 456> expected{};
    ASSERT_TRUE(oracle.EncodeFrames(pcm, 6, expected));
    EXPECT_TRUE(std::equal(expected.begin(), expected.end(), bytes.begin() + 8));
    EXPECT_EQ(slots.memory.front(), 0xa5);
    EXPECT_EQ(slots.memory.back(), 0xa5);
}

TEST(Digi003ConsoleTransmit, WordMatchesAvidControlPortEncoding) {
    EXPECT_EQ(Digi::ConsoleTransmitWord(0x90, 0x00, 2), 0x829000e2U);
    EXPECT_EQ(Digi::ConsoleTransmitWord(0x40, 0x77, 1), 0x814000e1U);
    EXPECT_EQ(Digi::ConsoleTransmitWord(0xb0, 0x0e, 2, Digi::kMidiPort1StreamIndex), 0x82b00e02U);
    EXPECT_EQ(Digi::ConsoleTransmitWord(0xb0, 0x0e, 2, Digi::kMidiPort2StreamIndex), 0x82b00e22U);
    EXPECT_EQ(Digi::ConsoleTransmitWord(0x40, 0x00, 0), 0x80000000U);
    EXPECT_EQ(Digi::ConsoleTransmitWord(0x40, 0x00, 3), 0x80000000U);
    EXPECT_EQ(Digi::ConsoleTransmitWord(0x40, 0x00, 1, 2), 0x80000000U);
}

TEST(Digi003ConsoleTransmit, QueueIsBoundedAllOrNothingAndClearable) {
    auto queue = std::make_unique<Digi::ConsoleTransmitQueue>();
    std::vector<uint8_t> full(Digi::ConsoleTransmitQueue::kCapacity, 0x11);
    ASSERT_TRUE(queue->Enqueue(full));
    const std::array<uint8_t, 1> one{0x22};
    EXPECT_FALSE(queue->Enqueue(one));
    Digi::ConsoleTransmitStatus status{};
    ASSERT_TRUE(queue->Snapshot(status));
    EXPECT_EQ(status.pendingBytes, Digi::ConsoleTransmitQueue::kCapacity);
    EXPECT_EQ(status.rejectedRequests, 1U);
    const std::array<uint8_t, 3> message{0x90, 0x00, 0x40};
    ASSERT_TRUE(queue->Enqueue(message, true));
    uint8_t streamIndex{};
    EXPECT_EQ(queue->TakeWord(streamIndex), 0x829000e2U);
    EXPECT_EQ(streamIndex, Digi::kConsoleControlStreamIndex);
    EXPECT_EQ(queue->TakeWord(streamIndex), 0x814000e1U);
    EXPECT_EQ(queue->TakeWord(streamIndex), 0x80000000U);
    ASSERT_TRUE(queue->Snapshot(status));
    EXPECT_EQ(status.pendingBytes, 0U);
    EXPECT_EQ(status.acceptedBytes, Digi::ConsoleTransmitQueue::kCapacity + 3U);
    EXPECT_EQ(status.clearedBytes, Digi::ConsoleTransmitQueue::kCapacity);
    EXPECT_EQ(status.sentBytes, 3U);
    EXPECT_EQ(status.sentWords, 2U);
}

TEST(Digi003ConsoleTransmit, QueueKeepsDifferentMidiPortsInSeparateWords) {
    auto queue = std::make_unique<Digi::ConsoleTransmitQueue>();
    const std::array<uint8_t, 3> midi1{0xb0, 0x0e, 0x7f};
    const std::array<uint8_t, 3> control{0x90, 0x00, 0x40};
    ASSERT_TRUE(queue->Enqueue(midi1, false, Digi::kMidiPort1StreamIndex));
    ASSERT_TRUE(queue->Enqueue(control, false, Digi::kConsoleControlStreamIndex));
    uint8_t port{};
    EXPECT_EQ(queue->TakeWord(port), 0x82b00e02U);
    EXPECT_EQ(port, Digi::kMidiPort1StreamIndex);
    EXPECT_EQ(queue->TakeWord(port), 0x817f0001U);
    EXPECT_EQ(port, Digi::kMidiPort1StreamIndex);
    EXPECT_EQ(queue->TakeWord(port), 0x829000e2U);
    EXPECT_EQ(port, Digi::kConsoleControlStreamIndex);
    EXPECT_EQ(queue->TakeWord(port), 0x814000e1U);
    EXPECT_EQ(port, Digi::kConsoleControlStreamIndex);
}

TEST(Digi003ConsoleTransmit, ProducerRoutesMidiPortsToTheirDbcPositions) {
    const std::array<uint8_t, 3> message{0xb0, 0x0e, 0x7f};
    const std::array<uint8_t, 3> streamIndices{
        Digi::kMidiPort1StreamIndex,
        Digi::kMidiPort2StreamIndex,
        Digi::kConsoleControlStreamIndex,
    };
    const std::array<uint32_t, 3> expectedWords{
        0x82b00e02U, 0x82b00e22U, 0x82b00ee2U,
    };
    const std::array<uint32_t, 3> expectedPositions{0, 1, 2};
    for (std::size_t port = 0; port < streamIndices.size(); ++port) {
        auto queue = std::make_unique<Digi::ConsoleTransmitQueue>();
        ASSERT_TRUE(queue->Enqueue(message, false, streamIndices[port]));
        Digi::Digi003TxPacketProducer producer;
        ASSERT_TRUE(producer.Configure(48000, 4));
        producer.AttachConsoleTransmit(queue.get());
        SlotProvider slots;
        ASSERT_TRUE(producer.Produce(slots, 0));
        const auto& packet = slots.packets.back();
        const auto stride = (producer.Channels() + 1U) * 4U;
        EXPECT_EQ(ASFW::FW::ReadBE32(packet.data() + 8U + expectedPositions[port] * stride),
                  expectedWords[port]);
        Digi::ConsoleTransmitStatus status{};
        ASSERT_TRUE(queue->Snapshot(status));
        EXPECT_EQ(status.pendingBytes, 1U);
    }
}

TEST(Digi003ConsoleTransmit, ProducerPacesWordsIntoConsolePortBlockOnly) {
    for (const uint32_t rate : {48000U, 96000U}) {
        SCOPED_TRACE(rate);
        auto queue = std::make_unique<Digi::ConsoleTransmitQueue>();
        const std::array<uint8_t, 6> bytes{0xb0, 0x00, 0x40, 0x90, 0x00, 0x40};
        ASSERT_TRUE(queue->Enqueue(bytes));
        Digi::Digi003TxPacketProducer producer;
        ASSERT_TRUE(producer.Configure(rate, 4));
        producer.AttachConsoleTransmit(queue.get());
        Digi::Digi003TxPacketProducer reference;
        ASSERT_TRUE(reference.Configure(rate, 4));
        SlotProvider slots, referenceSlots;
        const std::size_t stride = (producer.Channels() + 1U) * 4U;
        std::vector<uint32_t> sentAt, words;
        for (uint64_t packet = 0; packet < 32; ++packet) {
            const auto produced = producer.Produce(slots, packet);
            ASSERT_TRUE(produced);
            ASSERT_TRUE(reference.Produce(referenceSlots, packet));
            const auto& actual = slots.packets.back();
            const auto& expected = referenceSlots.packets.back();
            ASSERT_EQ(actual.size(), expected.size());
            std::size_t differing = 0, block = 0;
            for (std::size_t offset = 0; offset < actual.size(); ++offset) {
                if (actual[offset] != expected[offset]) {
                    ++differing;
                    block = (offset - 8U) / stride;
                    EXPECT_EQ((offset - 8U) % stride / 4U, 0U);
                }
            }
            if (differing) {
                EXPECT_EQ((produced->dbc + block) % 8U, 2U);
                sentAt.push_back(static_cast<uint32_t>(packet));
                words.push_back(ASFW::FW::ReadBE32(actual.data() + 8U + block * stride));
            }
        }
        EXPECT_EQ(sentAt, (std::vector<uint32_t>{0, 8, 16}));
        EXPECT_EQ(words, (std::vector<uint32_t>{0x82b000e2U, 0x824090e2U, 0x820040e2U}));
    }
}

TEST(Digi003ConsoleTransmit, ProductionConfigureDiscardsStaleBytes) {
    auto& shared = Digi::ConsoleTransmitQueue::Shared();
    const std::array<uint8_t, 3> stale{0xb0, 0x00, 0x7f};
    ASSERT_TRUE(shared.Enqueue(stale, true));
    auto tx = std::make_unique<Digi::Digi003ProductionTx>();
    ASSERT_TRUE(tx->Configure(48000, 4));
    Digi::ConsoleTransmitStatus status{};
    ASSERT_TRUE(shared.Snapshot(status));
    EXPECT_EQ(status.pendingBytes, 0U);
    SlotProvider slots;
    ASSERT_TRUE(tx->Produce(slots, 0));
    const auto reference = slots.packets[0];
    const std::array<uint8_t, 2> live{0x90, 0x00};
    ASSERT_TRUE(shared.Enqueue(live));
    ASSERT_TRUE(tx->Produce(slots, 1));
    const auto& sent = slots.packets[1];
    // Packet 0 carried nothing (block 2 still empty); packet 1 (dbc 6 at
    // 48 kHz) carries the live word at block 4, where (6 + 4) % 8 == 2.
    EXPECT_EQ(ASFW::FW::ReadBE32(reference.data() + 8 + 2 * 19 * 4), 0x80000000U);
    EXPECT_EQ(slots.metadata[1].dbc, 6);
    EXPECT_EQ(ASFW::FW::ReadBE32(sent.data() + 8 + 4 * 19 * 4), 0x829000e2U);
}

TEST(Digi003ConsoleTransmit, RestartDropsPartialDisplayMessageWithoutSynthesizingClearOrReplay) {
    auto& shared = Digi::ConsoleTransmitQueue::Shared();
    shared.Clear();
    auto tx = std::make_unique<Digi::Digi003ProductionTx>();
    ASSERT_TRUE(tx->Configure(48000, 4));
    const auto display = Digi::EncodeDisplayText(1, "87-8D");
    ASSERT_TRUE(display);
    Digi::ConsoleTransmitStatus before{};
    ASSERT_TRUE(shared.Snapshot(before));
    ASSERT_TRUE(shared.Enqueue(*display));
    SlotProvider firstRun;
    ASSERT_TRUE(tx->Produce(firstRun, 0));
    EXPECT_EQ(ASFW::FW::ReadBE32(firstRun.packets[0].data() + 8 + 2 * 19 * 4),
              Digi::ConsoleTransmitWord(0xf0, 0x13, 2));
    Digi::ConsoleTransmitStatus partial{};
    ASSERT_TRUE(shared.Snapshot(partial));
    EXPECT_EQ(partial.pendingBytes, 13U);
    EXPECT_EQ(partial.sentBytes - before.sentBytes, 2U);

    ASSERT_TRUE(tx->Configure(48000, 4));
    Digi::ConsoleTransmitStatus restarted{};
    ASSERT_TRUE(shared.Snapshot(restarted));
    EXPECT_EQ(restarted.pendingBytes, 0U);
    EXPECT_EQ(restarted.clearedBytes - before.clearedBytes, 13U);
    EXPECT_EQ(restarted.acceptedBytes - before.acceptedBytes, 15U);
    SlotProvider secondRun;
    for (uint64_t packet = 0; packet < 64; ++packet) {
        ASSERT_TRUE(tx->Produce(secondRun, packet));
        const auto& bytes = secondRun.packets.back();
        const auto frames = secondRun.metadata.back().framesInPacket;
        for (uint32_t frame = 0; frame < frames; ++frame) {
            EXPECT_EQ(ASFW::FW::ReadBE32(bytes.data() + 8 + frame * 19 * 4), 0x80000000U);
        }
    }
    Digi::ConsoleTransmitStatus after{};
    ASSERT_TRUE(shared.Snapshot(after));
    EXPECT_EQ(after.sentBytes, partial.sentBytes);
    EXPECT_EQ(after.acceptedBytes, restarted.acceptedBytes);
}

TEST(Digi003ConsoleTransmit, SurfaceSysExRoundTripsAtEveryRateWithoutChangingAudioOrCip) {
    const auto ring = Digi::EncodeRingBitmap(7, 0x7ff);
    const auto meter = Digi::EncodeMeterBitmap(3, 0x1f, 0);
    const std::array<uint8_t, 7> characters{'T', 'r', 'a', 'c', 'k', ' ', '1'};
    const auto display = Digi::EncodeDisplayCell(0x13, characters);
    ASSERT_TRUE(ring);
    ASSERT_TRUE(meter);
    ASSERT_TRUE(display);
    std::vector<uint8_t> expectedBytes;
    expectedBytes.insert(expectedBytes.end(), ring->begin(), ring->end());
    expectedBytes.insert(expectedBytes.end(), meter->begin(), meter->end());
    expectedBytes.insert(expectedBytes.end(), display->begin(), display->end());
    const auto motor = Digi::EncodeMotorFader(7, 1023);
    const auto led = Digi::EncodeLedProperty(10, 19, Digi::SurfaceLedClass::RedGreenSwitch, 2, true);
    const auto pattern = Digi::EncodeRingPattern(0, 3, 5);
    const auto planes = Digi::EncodeMeterPlanes(7, 31, 3, 28);
    ASSERT_TRUE(motor);
    ASSERT_TRUE(led);
    ASSERT_TRUE(pattern);
    ASSERT_TRUE(planes);
    expectedBytes.insert(expectedBytes.end(), motor->begin(), motor->end());
    expectedBytes.insert(expectedBytes.end(), led->begin(), led->end());
    expectedBytes.insert(expectedBytes.end(), pattern->begin(), pattern->end());
    expectedBytes.insert(expectedBytes.end(), planes->begin(), planes->end());
    for (const auto rate : {44100U, 48000U, 88200U, 96000U}) {
        SCOPED_TRACE(rate);
        auto queue = std::make_unique<Digi::ConsoleTransmitQueue>();
        ASSERT_TRUE(queue->Enqueue(expectedBytes));
        Digi::Digi003TxPacketProducer producer, reference;
        ASSERT_TRUE(producer.Configure(rate, 4));
        ASSERT_TRUE(reference.Configure(rate, 4));
        producer.AttachConsoleTransmit(queue.get());
        SlotProvider slots, referenceSlots;
        std::vector<uint8_t> received;
        const auto channels = producer.Channels();
        const auto stride = (channels + 1) * 4;
        for (uint64_t packet = 0; packet < 256; ++packet) {
            const auto frames = producer.NextFrameCount();
            std::vector<float> samples(frames * channels);
            for (size_t i = 0; i < samples.size(); ++i) {
                samples[i] = (static_cast<int>(i % 17) - 8) * 0.1f;
            }
            Amdtp::HostAudioBufferView host{samples.data(), producer.NextFrame(),
                                           frames, 0, channels};
            const auto produced = producer.Produce(slots, packet, &host);
            ASSERT_TRUE(produced);
            ASSERT_TRUE(reference.Produce(referenceSlots, packet, &host));
            const auto& actual = slots.packets.back();
            const auto& baseline = referenceSlots.packets.back();
            EXPECT_TRUE(std::equal(actual.begin(), actual.begin() + 8, baseline.begin()));
            for (uint32_t frame = 0; frame < frames; ++frame) {
                const auto offset = 8 + frame * stride;
                EXPECT_TRUE(std::equal(actual.begin() + offset + 4,
                    actual.begin() + offset + stride, baseline.begin() + offset + 4));
                const auto word = ASFW::FW::ReadBE32(actual.data() + offset);
                if (word == 0x80000000U) continue;
                EXPECT_EQ((produced->dbc + frame) % 8, 2U);
                const auto count = word & 15;
                ASSERT_TRUE(count == 1 || count == 2);
                EXPECT_EQ((word >> 24) & 255, 0x80U | count);
                EXPECT_EQ(word & 0xf0, 0xe0U);
                received.push_back(static_cast<uint8_t>(word >> 16));
                if (count == 2) received.push_back(static_cast<uint8_t>(word >> 8));
            }
        }
        EXPECT_EQ(received, expectedBytes);
        Digi::ConsoleTransmitStatus status{};
        ASSERT_TRUE(queue->Snapshot(status));
        EXPECT_EQ(status.pendingBytes, 0U);
    }
}

TEST(Digi003ProductionTx, OwnedHandoffAndPartialFirstPacketMatchOrderedOracle) {
    auto tx = std::make_unique<Digi::Digi003ProductionTx>();
    ASSERT_TRUE(tx->Configure(48000, 3));
    SlotProvider slots;
    for (uint64_t packet = 0; packet < 1512; ++packet) ASSERT_TRUE(tx->Produce(slots, packet));
    const auto first = tx->NextFrame();
    std::array<float, 10 * 18> samples{};
    samples.fill(0.5f);
    ASSERT_TRUE(tx->Submit({samples.data(), first + 2, 10, 0, 18}));
    samples.fill(-0.5f);
    ASSERT_TRUE(tx->Produce(slots, 1512));
    const auto bytes = slots.packets.back();
    Digi::Digi003PlaybackCodec oracle;
    ASSERT_TRUE(oracle.Configure(48000));
    std::array<int32_t, 6 * 18> pcm{};
    std::fill(pcm.begin() + 36, pcm.end(), 4194304);
    std::array<uint8_t, 456> expected{};
    ASSERT_TRUE(oracle.EncodeFrames(pcm, 6, expected));
    EXPECT_TRUE(std::equal(expected.begin(), expected.end(), bytes.begin() + 8));
    ASSERT_TRUE(tx->Produce(slots, 1513));
    const auto end = tx->NextPacket();
    EXPECT_FALSE(tx->Produce(slots, end));
    EXPECT_EQ(tx->NextPacket(), end);
}

TEST(Digi003ProductionTx, LateFirstWriteNeverMutatesCommittedSilence) {
    auto tx = std::make_unique<Digi::Digi003ProductionTx>();
    ASSERT_TRUE(tx->Configure(48000, 3));
    SlotProvider slots;
    ASSERT_TRUE(tx->Produce(slots, 0));
    const auto before = slots.packets;
    std::array<float, 6 * 18> samples{};
    ASSERT_TRUE(tx->Submit({samples.data(), 0, 6, 0, 18}));
    EXPECT_FALSE(tx->Produce(slots, 1));
    EXPECT_EQ(slots.packets, before);
    EXPECT_EQ(tx->NextPacket(), 1U);
}

TEST(Digi003ReplayCadence, BootstrapRetriesNoDataEpochAndOverwrittenHistory) {
    Runtime::RxSequenceReplayState replay;
    Digi::Digi003ReplayCadence cadence;
    ASSERT_EQ(cadence.Preview(replay, 6, 7).value(), 6U);
    EXPECT_EQ(cadence.Failure(), Runtime::RxSequenceReplayReadFailure::kReaderInactive);
    cadence.Commit();
    std::array<uint16_t, Runtime::RxSequenceReplayState::kReadDelay> counts{};
    counts.fill(6);
    counts[0] = 5;
    counts[1] = 7;
    counts[2] = 0;
    PublishCadence(replay, counts, 1000000);
    ASSERT_TRUE(replay.MarkEstablished());
    ASSERT_EQ(cadence.Preview(replay, 6, 7).value(), 5U);
    const auto cursor = cadence.Cursor();
    ASSERT_EQ(cadence.Preview(replay, 6, 7).value(), 5U);
    EXPECT_EQ(cadence.Cursor(), cursor);
    cadence.Commit();
    ASSERT_EQ(cadence.Preview(replay, 6, 7).value(), 7U);
    cadence.Commit();
    ASSERT_EQ(cadence.Preview(replay, 6, 7).value(), 0U);
    cadence.Commit();
    EXPECT_EQ(cadence.ReplayedPackets(), 3U);
    EXPECT_EQ(cadence.NominalPackets(), 1U);

    replay.Reset();
    ASSERT_EQ(cadence.Preview(replay, 6, 7).value(), 6U);
    EXPECT_EQ(cadence.Failure(), Runtime::RxSequenceReplayReadFailure::kEpochChanged);
    cadence.Commit();
    counts.fill(5);
    PublishCadence(replay, counts);
    ASSERT_TRUE(replay.MarkEstablished());
    ASSERT_EQ(cadence.Preview(replay, 6, 7).value(), 5U);
    cadence.Commit();
    for (uint32_t i = 0; i < Runtime::RxSequenceReplayState::kCapacity + 1; ++i)
        replay.Publish({.dataBlocks = 7});
    ASSERT_EQ(cadence.Preview(replay, 6, 7).value(), 7U);
    cadence.Commit();
    EXPECT_EQ(cadence.Anchors(), 3U);
}

TEST(Digi003ReplayCadence, AheadOfReceiveUsesExplicitNominalWithoutResettingFrameOrigin) {
    Runtime::RxSequenceReplayState replay;
    Digi::Digi003ReplayCadence cadence;
    for (uint32_t i = 0; i < Runtime::RxSequenceReplayState::kReadDelay; ++i)
        replay.Publish({.dataBlocks = 5});
    ASSERT_TRUE(replay.MarkEstablished());
    for (uint32_t i = 0; i < Runtime::RxSequenceReplayState::kReadDelay; ++i) {
        ASSERT_EQ(cadence.Preview(replay, 6, 7).value(), 5U);
        cadence.Commit();
    }
    ASSERT_EQ(cadence.Preview(replay, 6, 7).value(), 6U);
    EXPECT_EQ(cadence.Failure(), Runtime::RxSequenceReplayReadFailure::kAheadOfProducer);
    cadence.Commit();
    replay.Publish({.firstAudioFrame = 12345678, .dataBlocks = 7});
    ASSERT_EQ(cadence.Preview(replay, 6, 7).value(), 7U);
    cadence.Commit();
    EXPECT_EQ(cadence.Anchors(), 1U);
}

TEST(Digi003ReplayCadence, InvalidCountCannotBeSkippedByRetry) {
    Runtime::RxSequenceReplayState replay;
    Digi::Digi003ReplayCadence cadence;
    for (uint32_t i = 0; i < Runtime::RxSequenceReplayState::kReadDelay; ++i)
        replay.Publish({.dataBlocks = 8});
    ASSERT_TRUE(replay.MarkEstablished());
    const auto first = cadence.Preview(replay, 6, 7);
    ASSERT_FALSE(first);
    EXPECT_EQ(first.error(), Error::InvalidReplayFrames);
    const auto cursor = cadence.Cursor();
    EXPECT_FALSE(cadence.Preview(replay, 6, 7));
    EXPECT_EQ(cadence.Cursor(), cursor);
    EXPECT_EQ(cadence.ReplayedPackets(), 0U);
}

TEST(Digi003ReplayCadence, TwoHourMinus67PpmDoesNotDrainTheAudioLead) {
    Runtime::RxSequenceReplayState replay;
    Digi::Digi003ReplayCadence cadence;
    constexpr uint64_t cycles = 2ULL * 60 * 60 * 8000;
    constexpr uint64_t delay = Runtime::RxSequenceReplayState::kReadDelay;
    const auto total = [](uint64_t n) { return n * 48000 * 999933 / 8000000000ULL; };
    const auto publish = [&](uint64_t cycle) {
        replay.Publish({.firstAudioFrame = total(cycle),
            .dataBlocks = static_cast<uint16_t>(total(cycle + 1) - total(cycle))});
    };
    for (uint64_t i = 0; i < delay; ++i) publish(i);
    ASSERT_TRUE(replay.MarkEstablished());
    uint64_t transmitted = 0;
    uint64_t minimumLead = UINT64_MAX, maximumLead = 0;
    for (uint64_t i = 0; i < cycles; ++i) {
        publish(i + delay);
        const auto frames = cadence.Preview(replay, 6, 7);
        if (!frames) FAIL() << "cadence rejected at cycle " << i;
        transmitted += *frames;
        cadence.Commit();
        const auto lead = total(i + delay + 1) - transmitted;
        minimumLead = std::min(minimumLead, lead);
        maximumLead = std::max(maximumLead, lead);
    }
    EXPECT_LE(maximumLead - minimumLead, 1U);
    EXPECT_EQ(cadence.ReplayedPackets(), cycles);
    EXPECT_EQ(cadence.NominalPackets(), 0U);
    EXPECT_GT(cycles * 6 - total(cycles), 23000U);
}

TEST(Digi003Packets, VariableCountsKeepDbcDotFrameCursorAndPayloadBoundsAtEveryRate) {
    for (uint32_t rate : {44100U, 48000U, 88200U, 96000U}) {
        Digi::Digi003TxPacketProducer producer;
        ASSERT_TRUE(producer.Configure(rate, 4));
        Digi::Digi003PlaybackCodec oracle;
        ASSERT_TRUE(oracle.Configure(rate));
        SlotProvider slots;
        uint64_t frame = 0;
        uint8_t dbc = 0;
        const auto maximum = Digi::Digi003TxPacketProducer::MaximumFrames(rate);
        const auto channels = *Digi::PcmChannels(rate);
        for (uint32_t packet = 0; packet < 1024; ++packet) {
            const uint32_t count = packet % 7 == 0 ? 0 : maximum - packet % 3;
            std::vector<float> samples(count * channels, 0.5f);
            Amdtp::HostAudioBufferView host{samples.data(), frame, count, 0, channels};
            const auto result = producer.Produce(slots, packet, count ? &host : nullptr, count);
            ASSERT_TRUE(result) << rate << " packet=" << packet;
            EXPECT_EQ(result->dbc, dbc);
            EXPECT_EQ(result->framesInPacket, count);
            EXPECT_EQ(result->firstAudioFrame, frame);
            EXPECT_EQ(result->byteCount, 8U + count * (channels + 1) * 4U);
            EXPECT_EQ(result->syt, 0xffff);
            std::vector<int32_t> pcm(count * channels, 4194304);
            std::vector<uint8_t> expected(count * (channels + 1) * 4U);
            ASSERT_TRUE(oracle.EncodeFrames(pcm, count, expected));
            EXPECT_TRUE(std::equal(expected.begin(), expected.end(), slots.packets.back().begin() + 8));
            EXPECT_EQ(slots.memory.front(), 0xa5);
            EXPECT_EQ(slots.memory.back(), 0xa5);
            frame += count;
            dbc = static_cast<uint8_t>(dbc + count);
            EXPECT_EQ(producer.NextFrame(), frame);
        }
        EXPECT_FALSE(producer.Produce(slots, 1024, nullptr, maximum + 1));
        EXPECT_EQ(producer.NextPacket(), 1024U);
        EXPECT_EQ(producer.NextFrame(), frame);
    }
}

TEST(Digi003ProductionTx, ReplayPlanSurvivesHostAndAcquireRetriesWithoutSkippingPcm) {
    if (!Digi::kTxRxCadenceEnabled) GTEST_SKIP() << "requires opt-in cadence";
    Runtime::RxSequenceReplayState replay;
    std::array<uint16_t, Runtime::RxSequenceReplayState::kReadDelay> counts{};
    counts.fill(6);
    counts[0] = 7;
    counts[1] = 5;
    counts[2] = 0;
    PublishCadence(replay, counts, 999999);
    ASSERT_TRUE(replay.MarkEstablished());
    auto tx = std::make_unique<Digi::Digi003ProductionTx>();
    ASSERT_TRUE(tx->Configure(48000, 3));
    SlotProvider slots;
    std::array<float, 6 * 18> samples{};
    samples.fill(0.5f);
    ASSERT_TRUE(tx->Submit({samples.data(), 0, 6, 0, 18}));
    auto result = tx->Produce(slots, 0, &replay);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error(), Error::HostFramesNotReady);
    EXPECT_EQ(slots.acquisitions, 0U);
    const auto cursor = tx->Cadence().Cursor();
    EXPECT_FALSE(tx->Produce(slots, 0, &replay));
    EXPECT_EQ(tx->Cadence().Cursor(), cursor);
    ASSERT_TRUE(tx->Submit({samples.data(), 6, 6, 0, 18}));
    slots.acquire = false;
    EXPECT_FALSE(tx->Produce(slots, 0, &replay));
    EXPECT_EQ(tx->Cadence().Cursor(), cursor);
    EXPECT_EQ(tx->NextFrame(), 0U);
    slots.acquire = true;
    result = tx->Produce(slots, 0, &replay);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->framesInPacket, 7U);
    result = tx->Produce(slots, 1, &replay);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->framesInPacket, 5U);
    EXPECT_EQ(result->dbc, 7U);
    ASSERT_TRUE(tx->Produce(slots, 2, &replay));
    EXPECT_EQ(tx->NextFrame(), 12U);
    EXPECT_EQ(tx->Cadence().ReplayedPackets(), 3U);
}

TEST(Digi003ProductionTx, HalDiscontinuitiesMatchAbsoluteTimelineOracleAtEveryRate) {
    for (uint32_t rate : {44100U, 48000U, 88200U, 96000U}) {
        SCOPED_TRACE(rate);
        auto tx = std::make_unique<Digi::Digi003ProductionTx>();
        ASSERT_TRUE(tx->Configure(rate, 3));
        Digi::Digi003TxPacketProducer oracle;
        ASSERT_TRUE(oracle.Configure(rate, 3));
        const auto channels = *Digi::PcmChannels(rate);
        std::vector<float> samples(64 * channels, 0.25f);
        std::vector<float> expected(64 * channels);
        ASSERT_TRUE(tx->Submit({samples.data(), 0, 6, 0, channels}));
        std::fill_n(expected.begin(), 6 * channels, 0.25f);
        std::fill(samples.begin(), samples.end(), 0.5f);
        ASSERT_TRUE(tx->Submit({samples.data(), 8, 8, 0, channels}));
        std::fill(expected.begin() + 8 * channels, expected.begin() + 16 * channels, 0.5f);
        if (Digi::kTxGapRecoveryEnabled) {
            // No HAL ring to recover from: the 2-frame gap fades out and the
            // following write fades in.
            using Queue = Digi::Digi003PlaybackQueue<16384>;
            for (uint32_t frame = 6; frame < 8; ++frame) {
                const float gain = 1.0f - static_cast<float>(frame - 6 + 1) / 3.0f;
                std::fill_n(expected.begin() + frame * channels, channels, 0.25f * gain);
            }
            for (uint32_t offset = 0; offset < 8; ++offset) {
                const float gain = static_cast<float>(offset + 1) /
                    static_cast<float>(Queue::kGapFadeInFrames + 1);
                std::fill_n(expected.begin() + (8 + offset) * channels, channels, 0.5f * gain);
            }
        }
        std::fill(samples.begin(), samples.end(), -0.5f);
        ASSERT_TRUE(tx->Submit({samples.data(), 14, 8, 0, channels}));
        std::fill(expected.begin() + 16 * channels, expected.begin() + 22 * channels, -0.5f);
        ASSERT_TRUE(tx->Submit({samples.data(), 12, 6, 0, channels}));
        std::fill(samples.begin(), samples.end(), 0.75f);
        ASSERT_TRUE(tx->Submit({samples.data(), 22, 42, 0, channels}));
        std::fill(expected.begin() + 22 * channels, expected.end(), 0.75f);
        samples.assign(samples.size(), -1);
        SlotProvider actualSlots, expectedSlots;
        while (oracle.NextFrame() + oracle.NextFrameCount() <= 64) {
            const auto packet = oracle.NextPacket();
            const Amdtp::HostAudioBufferView view{
                expected.data() + oracle.NextFrame() * channels,
                oracle.NextFrame(), oracle.NextFrameCount(), 0, channels};
            ASSERT_TRUE(tx->Produce(actualSlots, packet));
            ASSERT_TRUE(oracle.Produce(expectedSlots, packet, &view));
        }
        EXPECT_EQ(actualSlots.packets, expectedSlots.packets);
        EXPECT_EQ(tx->NextFrame(), oracle.NextFrame());
        EXPECT_EQ(tx->NextPacket(), oracle.NextPacket());
    }
}

TEST(Digi003ProductionTx, ConcurrentHalAndProducerKeepOwnershipAcrossWraps) {
    auto tx = std::make_unique<Digi::Digi003ProductionTx>();
    ASSERT_TRUE(tx->Configure(48000, 3));
    std::array<float, 6 * 18> samples{};
    samples.fill(0.25f);
    ASSERT_TRUE(tx->Submit({samples.data(), 0, 6, 0, 18}));
    constexpr uint32_t packets = 8000;
    std::atomic<bool> failed{false};
    std::thread writer([&] {
        for (uint32_t packet = 1; packet < packets && !failed.load(); ++packet) {
            for (;;) {
                const auto status = tx->Submit({samples.data(), packet * 6U, 6, 0, 18});
                if (status || failed.load()) break;
                if (status.error() != Digi::PlaybackHandoffError::Full) {
                    failed.store(true);
                    break;
                }
                std::this_thread::yield();
            }
        }
    });
    SlotProvider slots;
    for (uint64_t packet = 0; packet < packets && !failed.load(); ++packet) {
        for (;;) {
            const auto status = tx->Produce(slots, packet);
            if (status || failed.load()) break;
            if (status.error() != Error::HostFramesNotReady) {
                failed.store(true);
                break;
            }
            std::this_thread::yield();
        }
    }
    writer.join();
    ASSERT_FALSE(failed.load());
    ASSERT_EQ(slots.packets.size(), packets);
    Digi::Digi003PlaybackCodec oracle;
    ASSERT_TRUE(oracle.Configure(48000));
    std::array<int32_t, 6 * 18> pcm{};
    pcm.fill(2097152);
    std::array<uint8_t, 456> bytes{};
    for (const auto& packet : slots.packets) {
        ASSERT_TRUE(oracle.EncodeFrames(pcm, 6, bytes));
        EXPECT_TRUE(std::equal(bytes.begin(), bytes.end(), packet.begin() + 8));
    }
}

TEST(Digi003Packets, EightThousandCyclesHaveExactNonblockingCadenceAndWrappingDbc) {
    for (uint32_t rate : {44100U, 48000U, 88200U, 96000U}) {
        Digi::Digi003TxPacketProducer producer;
        ASSERT_TRUE(producer.Configure(rate, 1));
        SlotProvider slots;
        uint64_t frames = 0;
        uint32_t shortPackets = 0;
        const auto geometry = *ASFW::Encoding::AmdtpRateGeometryForSampleRate(rate);
        const auto channels = *Digi::PcmChannels(rate);
        for (uint64_t cycle = 0; cycle < 8000; ++cycle) {
            const auto packet = producer.Produce(slots, cycle);
            ASSERT_TRUE(packet);
            EXPECT_EQ(packet->dbc, static_cast<uint8_t>(frames));
            EXPECT_EQ(packet->firstAudioFrame, frames);
            EXPECT_EQ(packet->framesInPacket, producer.NextFrame() - frames);
            EXPECT_TRUE(packet->isData);
            EXPECT_EQ(packet->syt, 0xffff);
            EXPECT_TRUE(packet->framesInPacket == geometry.nominalFramesPerCycle ||
                packet->framesInPacket + 1U == geometry.nominalFramesPerCycle);
            shortPackets += packet->framesInPacket + 1U == geometry.nominalFramesPerCycle;
            EXPECT_EQ(packet->byteCount, 8U + packet->framesInPacket * (channels + 1U) * 4U);
            EXPECT_EQ(ASFW::FW::ReadBE32(slots.packets.back().data()),
                0x01000000U | ((channels + 1U) << 16U) | packet->dbc);
            EXPECT_EQ(ASFW::FW::ReadBE32(slots.packets.back().data() + 4),
                0x9000ffffU | (uint32_t{geometry.fdf} << 16U));
            frames += packet->framesInPacket;
        }
        EXPECT_EQ(frames, rate);
        EXPECT_EQ(shortPackets, rate == 44100 ? 3900U : rate == 88200 ? 7800U : 0U);
        EXPECT_EQ(slots.packets.front().size(), rate <= 48000 ? 464U : 536U);
        EXPECT_EQ(slots.memory.front(), 0xa5);
        EXPECT_EQ(slots.memory.back(), 0xa5);
    }
}

TEST(Digi003Packets, LiteralSilenceKeepsMidiAndPcmLabelsDistinct) {
    Digi::Digi003TxPacketProducer producer;
    ASSERT_TRUE(producer.Configure(48000, 1));
    SlotProvider slots;
    ASSERT_TRUE(producer.Produce(slots, 0));
    for (uint32_t frame = 0; frame < 6; ++frame) {
        const uint8_t* block = slots.packets[0].data() + 8 + frame * 76U;
        EXPECT_EQ(ASFW::FW::ReadBE32(block), 0x80000000U);
        for (uint32_t channel = 0; channel < 18; ++channel) {
            EXPECT_EQ(ASFW::FW::ReadBE32(block + 4 * (channel + 1)), 0x40000000U);
        }
    }
}

TEST(Digi003Packets, DotStateSurvivesPublicationAndNoPcmPacketsButResetClearsIt) {
    Digi::Digi003TxPacketProducer producer;
    ASSERT_TRUE(producer.Configure(48000, 1));
    SlotProvider slots;
    std::array<float, 108> samples{};
    samples.back() = 34048.0f / 8388607.0f; // 0x8500 in final channel/final frame.
    Amdtp::HostAudioBufferView host{samples.data(), 0, 6, 0, 18};
    ASSERT_TRUE(producer.Produce(slots, 0, &host));
    EXPECT_EQ(slots.packets.back()[462], 0x85);
    ASSERT_TRUE(producer.Produce(slots, 1)); // No-PCM silence does not advance transform.
    samples.fill(0);
    host.firstFrame = 12;
    ASSERT_TRUE(producer.Produce(slots, 2, &host));
    EXPECT_EQ(slots.packets.back()[14], 0x7b);
    producer.Reset(100, 1000, 250);
    host.firstFrame = 1000;
    const auto packet = producer.Produce(slots, 100, &host);
    ASSERT_TRUE(packet);
    EXPECT_EQ(packet->dbc, 250);
    EXPECT_EQ(slots.packets.back()[14], 0);
    EXPECT_EQ(producer.PublishedPackets(), 1U);
}

TEST(Digi003Packets, FailedAcquireAndInvalidSlotAreRetryableWithoutAdvancingOrWriting) {
    Digi::Digi003TxPacketProducer producer;
    ASSERT_TRUE(producer.Configure(44100, 1));
    SlotProvider slots;
    slots.acquire = false;
    EXPECT_EQ(producer.Produce(slots, 0), std::unexpected(Error::AcquireFailed));
    slots.acquire = true;
    slots.capacity = 463;
    EXPECT_EQ(producer.Produce(slots, 0), std::unexpected(Error::InvalidSlot));
    slots.capacity = 464;
    slots.wrongIndex = true;
    EXPECT_EQ(producer.Produce(slots, 0), std::unexpected(Error::InvalidSlot));
    slots.wrongIndex = false;
    slots.nullBytes = true;
    EXPECT_EQ(producer.Produce(slots, 0), std::unexpected(Error::InvalidSlot));
    EXPECT_TRUE(std::all_of(slots.memory.begin(), slots.memory.end(), [](auto b) { return b == 0xa5; }));
    slots.nullBytes = false;
    ASSERT_TRUE(producer.Produce(slots, 0));
    EXPECT_EQ(slots.metadata[0].dbc, 0);
    EXPECT_EQ(slots.metadata[0].framesInPacket, 6U);
    EXPECT_EQ(slots.publications, 1U);
}

TEST(Digi003Packets, UncertainPublicationPermanentlyStopsProgressUntilExplicitReset) {
    Digi::Digi003TxPacketProducer producer;
    ASSERT_TRUE(producer.Configure(48000, 1));
    SlotProvider slots;
    slots.publish = false;
    EXPECT_EQ(producer.Produce(slots, 0), std::unexpected(Error::PublishFailed));
    const auto attempts = slots.acquisitions;
    slots.publish = true;
    EXPECT_EQ(producer.Produce(slots, 0), std::unexpected(Error::RestartRequired));
    EXPECT_EQ(producer.Produce(slots, 1), std::unexpected(Error::RestartRequired));
    EXPECT_EQ(slots.acquisitions, attempts);
    EXPECT_EQ(producer.PublishedPackets(), 0U);
    EXPECT_EQ(producer.NextFrame(), 0U);
    producer.Reset();
    ASSERT_TRUE(producer.Produce(slots, 0));
    EXPECT_EQ(slots.metadata.back().dbc, 0);
}

TEST(Digi003Packets, DuplicateSkippedAndOutOfOrderCallsNeverReencodeAPublishedPacket) {
    Digi::Digi003TxPacketProducer producer;
    ASSERT_TRUE(producer.Configure(48000, 1));
    SlotProvider slots;
    EXPECT_EQ(producer.Produce(slots, 1), std::unexpected(Error::OutOfOrder));
    ASSERT_TRUE(producer.Produce(slots, 0));
    EXPECT_EQ(producer.Produce(slots, 0), std::unexpected(Error::OutOfOrder));
    EXPECT_EQ(producer.Produce(slots, 2), std::unexpected(Error::OutOfOrder));
    EXPECT_EQ(slots.acquisitions, 1U);
    ASSERT_TRUE(producer.Produce(slots, 1));
    EXPECT_EQ(slots.metadata.back().dbc, 6);
}

TEST(Digi003Packets, InvalidHostWindowsAreRejectedBeforeAcquiringAnySlot) {
    Digi::Digi003TxPacketProducer producer;
    ASSERT_TRUE(producer.Configure(48000, 1));
    SlotProvider slots;
    std::array<float, 108> samples{};
    const Amdtp::HostAudioBufferView good{samples.data(), 0, 6, 0, 18};
    for (uint32_t invalid = 0; invalid < 5; ++invalid) {
        auto host = good;
        switch (invalid) {
            case 0: host.interleavedFloat32 = nullptr; break;
            case 1: host.channels = 0; break;
            case 2: host.firstFrame = 1; break;
            case 3: host.frameCount = 7; break;
            case 4: host.frameCapacity = 5; break;
        }
        EXPECT_EQ(producer.Produce(slots, 0, &host), std::unexpected(Error::InvalidHostView));
    }
    EXPECT_EQ(slots.acquisitions, 0U);
    ASSERT_TRUE(producer.Produce(slots, 0, &good));
}

TEST(Digi003Packets, HostRingWrapExtraAndMissingChannelsAndNonfiniteConversionAreDefined) {
    Digi::Digi003TxPacketProducer producer;
    ASSERT_TRUE(producer.Configure(48000, 1));
    producer.Reset(0, 7);
    SlotProvider slots;
    std::array<float, 8 * 2> ring{};
    ring[7 * 2] = std::numeric_limits<float>::infinity();
    ring[7 * 2 + 1] = -std::numeric_limits<float>::infinity();
    ring[0] = std::numeric_limits<float>::quiet_NaN();
    ring[1] = 0.5f;
    const Amdtp::HostAudioBufferView host{ring.data(), 7, 6, 8, 2};
    ASSERT_TRUE(producer.Produce(slots, 0, &host));
    const auto& bytes = slots.packets.back();
    EXPECT_EQ(bytes[13], 0x7f); // first channel clamps +inf to full scale.
    EXPECT_EQ(bytes[17], 0x80); // second channel clamps -inf symmetrically.
    std::array<int32_t, 108> expectedSamples{};
    expectedSamples[0] = 8388607;
    expectedSamples[1] = -8388607;
    expectedSamples[18] = 0;
    expectedSamples[19] = 4194304;
    Digi::Digi003PlaybackCodec oracle;
    ASSERT_TRUE(oracle.Configure(48000));
    std::array<uint8_t, 456> expected{};
    ASSERT_TRUE(oracle.EncodeFrames(expectedSamples, 6, expected));
    EXPECT_TRUE(std::equal(expected.begin(), expected.end(), bytes.begin() + 8));
}

TEST(Digi003Packets, InvalidConfigurationAndOverflowCannotAcquireSlots) {
    Digi::Digi003TxPacketProducer producer;
    SlotProvider slots;
    EXPECT_EQ(producer.Produce(slots, 0), std::unexpected(Error::NotConfigured));
    EXPECT_EQ(producer.Configure(192000, 1), std::unexpected(Error::UnsupportedRate));
    EXPECT_EQ(producer.Configure(48000, 63), std::unexpected(Error::InvalidNode));
    ASSERT_TRUE(producer.Configure(48000, 1));
    producer.Reset(UINT64_MAX);
    EXPECT_EQ(producer.Produce(slots, UINT64_MAX), std::unexpected(Error::CounterOverflow));
    producer.Reset(0, UINT64_MAX - 5);
    EXPECT_EQ(producer.Produce(slots, 0), std::unexpected(Error::CounterOverflow));
    EXPECT_EQ(slots.acquisitions, 0U);
}

TEST(Digi003ProductionTx, AllRatesPreserveDensePcmAcrossPartialFirstPacketsAndQueueWrap) {
    for (const auto rate : {44100U, 48000U, 88200U, 96000U}) {
        auto tx = std::make_unique<Digi::Digi003ProductionTx>();
        ASSERT_TRUE(tx->Configure(rate, 2));
        const auto channels = *Digi::PcmChannels(rate);
        Digi::Digi003TxPacketProducer cadence;
        ASSERT_TRUE(cadence.Configure(rate, 2));
        Digi::Digi003PlaybackCodec oracle;
        ASSERT_TRUE(oracle.Configure(rate));
        SlotProvider slots;
        for (uint64_t packet = 0; packet < 4000; ++packet) {
            const auto count = cadence.NextFrameCount();
            const auto first = cadence.NextFrame();
            const uint32_t prefix = packet == 0 ? 2 : 0;
            std::vector<float> host((count - prefix) * channels, 0.25f);
            ASSERT_TRUE(tx->Submit({host.data(), first + prefix, count - prefix, 0, channels}));
            std::fill(host.begin(), host.end(), -0.5f);
            ASSERT_TRUE(tx->Produce(slots, packet));
            std::vector<int32_t> pcm(count * channels, 2097152);
            std::fill_n(pcm.begin(), prefix * channels, 0);
            std::vector<uint8_t> expected(count * (channels + 1U) * 4U);
            ASSERT_TRUE(oracle.EncodeFrames(pcm, count, expected));
            EXPECT_TRUE(std::equal(expected.begin(), expected.end(), slots.packets.back().begin() + 8));
            SlotProvider discarded;
            ASSERT_TRUE(cadence.Produce(discarded, packet));
        }
        const auto end = tx->NextPacket();
        EXPECT_EQ(tx->Produce(slots, end), std::unexpected(Error::HostFramesNotReady));
        EXPECT_EQ(tx->NextPacket(), end);
    }
}

TEST(Digi003Packets, FractionalPacketsMatchContinuousDotAcrossReusedUnalignedSlotStorage) {
    Digi::Digi003TxPacketProducer producer;
    Digi::Digi003PlaybackCodec oracle;
    ASSERT_TRUE(producer.Configure(44100, 1));
    ASSERT_TRUE(oracle.Configure(44100));
    SlotProvider slots;
    uint32_t seed = 0x0030a07eU;
    for (uint64_t cycle = 0; cycle < 200; ++cycle) {
        const auto frames = producer.NextFrameCount();
        std::array<float, 6 * 20> source{};
        std::array<int32_t, 6 * 18> pcm{};
        for (uint32_t frame = 0; frame < frames; ++frame) {
            for (uint32_t channel = 0; channel < 20; ++channel) {
                seed = seed * 1664525U + 1013904223U;
                const auto value = static_cast<int32_t>(seed & 0x7fffffU);
                source[frame * 20U + channel] = static_cast<float>(value) / 8388607.0f;
                if (channel < 18) {
                    pcm[frame * 18U + channel] =
                        Amdtp::PcmSlotCodec::Float32ToSigned24(source[frame * 20U + channel]);
                }
            }
        }
        const Amdtp::HostAudioBufferView host{source.data(), producer.NextFrame(), frames, 0, 20};
        ASSERT_TRUE(producer.Produce(slots, cycle, &host));
        std::vector<uint8_t> expected(frames * 76U);
        ASSERT_TRUE(oracle.EncodeFrames(std::span(pcm).first(frames * 18U), frames, expected));
        EXPECT_TRUE(std::equal(expected.begin(), expected.end(), slots.packets.back().begin() + 8));
        EXPECT_EQ(slots.memory.front(), 0xa5);
        EXPECT_EQ(slots.memory.back(), 0xa5);
    }
}

struct CaptureFixture {
    ASFW::Audio::Runtime::AudioTransportControlBlock control{};
    std::array<float, 8 * 18> samples{};
    ASFW::Audio::Runtime::AudioGraphBinding binding{};
    ASFW::AudioEngine::Direct::DirectInputWriter writer;
    Rx::RxAudioPacketProcessor processor{writer};
    Digi::Digi003RxPayloadCodec codec;

    CaptureFixture() {
        samples.fill(0.25f);
        binding.memory.inputBase = samples.data();
        binding.memory.inputFrameCapacity = 8;
        binding.memory.inputChannels = 18;
        binding.control = &control;
        binding.deviceToHostAm824Slots = 19;
        writer.Bind(&binding);
        (void)codec.Configure(48000);
    }
    std::vector<uint8_t> Packet(uint32_t frames = 1) {
        std::vector<uint8_t> bytes(16U + frames * 76U);
        ASFW::FW::WriteBE32(bytes.data() + 8, 0x02130000U);
        ASFW::FW::WriteBE32(bytes.data() + 12, 0x9002ffffU);
        for (uint32_t frame = 0; frame < frames; ++frame) {
            auto* block = bytes.data() + 16 + 76U * frame;
            ASFW::FW::WriteBE32(block, 0x809001e2U);
            for (uint32_t channel = 0; channel < 18; ++channel) {
                ASFW::FW::WriteBE32(block + (channel + 1) * 4, 0x40000000U);
            }
        }
        return bytes;
    }
    auto Process(const std::vector<uint8_t>& packet, uint64_t frame = 0) {
        return processor.ProcessPacket(packet.data(), packet.size(), frame, 18, codec, 0, true);
    }
};

TEST(Digi003PacketRx, RealReceiveProcessorSkipsMidiDecodesSignedSamplesAndPublishesCapture) {
    CaptureFixture f;
    auto packet = f.Packet(2);
    ASFW::FW::WriteBE32(packet.data() + 20, 0x407fffffU);
    ASFW::FW::WriteBE32(packet.data() + 24, 0xa5800000U); // Capture ignores upper label.
    ASFW::FW::WriteBE32(packet.data() + 28, 0x40ffffffU);
    const auto result = f.Process(packet);
    EXPECT_EQ(result.status, Rx::DirectRxWriteStatus::kAvailable);
    EXPECT_EQ(result.framesDecoded, 2U);
    EXPECT_EQ(result.dbs, 19U);
    EXPECT_EQ(result.syt, 0xffff);
    EXPECT_FLOAT_EQ(f.samples[0], 1.0f);
    EXPECT_FLOAT_EQ(f.samples[1], -1.0f);
    EXPECT_FLOAT_EQ(f.samples[2], -1.0f / 8388607.0f);
    EXPECT_FLOAT_EQ(f.samples[3], 0);
    EXPECT_FLOAT_EQ(f.samples[18], 0);
    EXPECT_EQ(f.control.inputProducedEndFrame.load(), 2U);
    EXPECT_FLOAT_EQ(f.samples[36], 0.25f);
}

TEST(Digi003PacketRx, PartialBlockAndWrongDbsRejectWholePacketWithoutPcmOrTimelineMutation) {
    CaptureFixture f;
    auto packet = f.Packet(2);
    packet.pop_back();
    auto result = f.Process(packet);
    EXPECT_EQ(result.status, Rx::DirectRxWriteStatus::kGeometryMismatch);
    packet = f.Packet(1);
    ASFW::FW::WriteBE32(packet.data() + 8, 0x02120000U);
    result = f.Process(packet);
    EXPECT_EQ(result.status, Rx::DirectRxWriteStatus::kGeometryMismatch);
    EXPECT_TRUE(std::all_of(f.samples.begin(), f.samples.end(), [](auto x) { return x == 0.25f; }));
    EXPECT_EQ(f.control.inputProducedEndFrame.load(), 0U);
}

TEST(Digi003PacketRx, WrongFormatRateSphAndFractionHeadersNeverBecomeAudio) {
    CaptureFixture f;
    for (uint32_t second : {0x8202ffffU, 0x9001ffffU, 0xd002ffffU}) {
        auto packet = f.Packet();
        ASFW::FW::WriteBE32(packet.data() + 12, second);
        EXPECT_EQ(f.Process(packet).status, Rx::DirectRxWriteStatus::kInvalidCipHeader);
    }
    for (uint32_t first : {0x02130400U, 0x02131000U, 0x42130000U}) {
        auto packet = f.Packet();
        ASFW::FW::WriteBE32(packet.data() + 8, first);
        EXPECT_EQ(f.Process(packet).status, Rx::DirectRxWriteStatus::kInvalidCipHeader);
    }
    EXPECT_EQ(f.control.inputProducedEndFrame.load(), 0U);
}

TEST(Digi003PacketRx, HeaderOnlyAndNoDataWithTrailingPayloadNeverPublishStalePcm) {
    CaptureFixture f;
    auto packet = f.Packet();
    ASFW::FW::WriteBE32(packet.data() + 12, 0x90ffffffU);
    auto result = f.Process(packet);
    EXPECT_EQ(result.status, Rx::DirectRxWriteStatus::kAvailable);
    EXPECT_EQ(result.framesDecoded, 0U);
    packet.resize(16);
    result = f.Process(packet);
    EXPECT_EQ(result.framesDecoded, 0U);
    EXPECT_EQ(f.control.inputProducedEndFrame.load(), 0U);
    EXPECT_TRUE(std::all_of(f.samples.begin(), f.samples.end(), [](auto x) { return x == 0.25f; }));
}

TEST(Digi003PacketRx, CaptureRingWrapAndUnbindingUseExistingProcessorLifecycle) {
    CaptureFixture f;
    auto packet = f.Packet(2);
    ASFW::FW::WriteBE32(packet.data() + 20, 0x407fffffU);
    const auto result = f.Process(packet, 7);
    EXPECT_EQ(result.status, Rx::DirectRxWriteStatus::kAvailable);
    EXPECT_FLOAT_EQ(f.samples[7 * 18], 1.0f);
    EXPECT_FLOAT_EQ(f.samples[0], 0);
    EXPECT_EQ(f.control.inputProducedEndFrame.load(), 9U);
    f.writer.Unbind();
    EXPECT_EQ(f.Process(packet, 9).status, Rx::DirectRxWriteStatus::kInvalidBinding);
    EXPECT_EQ(f.control.inputProducedEndFrame.load(), 9U);
}

TEST(Digi003PacketRx, CodecRateGeometryAndUnconfiguredRejectionAreExplicit) {
    Digi::Digi003RxPayloadCodec codec;
    EXPECT_FALSE(codec.DecodeHeader(OSSwapHostToBigInt32(0x00130000U),
                                   OSSwapHostToBigInt32(0x9002ffffU)));
    for (const auto rate : {44100U, 48000U, 88200U, 96000U}) {
        ASSERT_TRUE(codec.Configure(rate));
        const auto channels = *Digi::PcmChannels(rate);
        EXPECT_TRUE(codec.ValidateGeometry(channels, 0, channels + 1, channels + 1));
        EXPECT_FALSE(codec.ValidateGeometry(channels, 1, channels + 1, channels + 1));
        EXPECT_FALSE(codec.ValidateGeometry(channels - 1, 0, channels + 1, channels + 1));
        EXPECT_TRUE(codec.ValidatePayload((channels + 1) * 4U, channels + 1, {}));
        EXPECT_FALSE(codec.ValidatePayload((channels + 1) * 4U - 1, channels + 1, {}));
    }
    EXPECT_FALSE(codec.Configure(32000));
}

TEST(Digi003PacketRx, FractionalRateHeaderUsesMatchingFdfAndHighRateCaptureKeepsReadOnlyGeometry) {
    CaptureFixture f;
    auto packet = f.Packet();
    ASSERT_TRUE(f.codec.Configure(44100));
    ASFW::FW::WriteBE32(packet.data() + 12, 0x9001ffffU);
    EXPECT_EQ(f.Process(packet).status, Rx::DirectRxWriteStatus::kAvailable);

    for (const auto rate : {88200U, 96000U}) {
        ASSERT_TRUE(f.codec.Configure(rate));
        packet.resize(16 + 11 * 4U);
        ASFW::FW::WriteBE32(packet.data() + 8, 0x020b0000U);
        ASFW::FW::WriteBE32(packet.data() + 12, rate == 88200 ? 0x9003ffffU : 0x9004ffffU);
        ASFW::FW::WriteBE32(packet.data() + 20, 0x407fffffU);
        const auto result = f.processor.ProcessPacket(packet.data(), packet.size(), 0, 10, f.codec);
        EXPECT_EQ(result.status, Rx::DirectRxWriteStatus::kAvailable);
        EXPECT_EQ(result.framesDecoded, 1U);
        EXPECT_FLOAT_EQ(f.samples[0], 1);
    }
}

TEST(Digi003PacketRx, ExplicitWireMapCannotRouteMidiAndDelayedChannelsUseExistingDelayLine) {
    CaptureFixture f;
    auto packet = f.Packet();
    ASFW::FW::WriteBE32(packet.data() + 20, 0x407fffffU);
    Rx::RxCaptureChannelMap map;
    std::array<uint8_t, 18> slots{};
    for (uint32_t channel = 0; channel < 18; ++channel) slots[channel] = channel + 1;
    std::swap(slots[0], slots[1]);
    ASSERT_TRUE(map.SetSlots(slots));
    map.delayFrames = 1;
    map.delayedChannelMask = 2;
    auto result = f.processor.ProcessPacket(packet.data(), packet.size(), 0, 18, f.codec,
                                           0, true, map, true);
    EXPECT_EQ(result.status, Rx::DirectRxWriteStatus::kAvailable);
    EXPECT_FLOAT_EQ(f.samples[0], 0);
    EXPECT_FLOAT_EQ(f.samples[1], 0);
    EXPECT_FLOAT_EQ(f.samples[18 + 1], 1);

    // Slot zero is legal for ordinary AM824 but is MIDI, never PCM, for Digi.
    map.slotForChannel[0] = 0;
    result = f.processor.ProcessPacket(packet.data(), packet.size(), 2, 18, f.codec, 0, true, map);
    EXPECT_EQ(result.status, Rx::DirectRxWriteStatus::kGeometryMismatch);
    EXPECT_EQ(f.control.inputProducedEndFrame.load(), 1U);
    EXPECT_FLOAT_EQ(f.samples[2 * 18], 0.25f);
}

TEST(Digi003PacketRx, ProprietaryMidiCannotEnterStandardMpxDecoder) {
    struct Sink final : ASFW::Audio::Ports::IMidiByteSink {
        uint32_t bytes{0}, gaps{0};
        void DeliverMidiBytes(uint8_t, const uint8_t*, uint8_t count, uint64_t) noexcept override {
            bytes += count;
        }
        void MarkMidiDiscontinuity(uint8_t) noexcept override { ++gaps; }
    } sink;
    CaptureFixture f;
    auto packet = f.Packet();
    ASFW::FW::WriteBE32(packet.data() + 16, 0x81900000U);
    const Rx::RxMidiExtraction midi{.sink = &sink,
        .geometry = {.dbs = 19, .midiSlotIndex = 0, .portCount = 1, .dbcAligned = true}};
    const auto result = f.processor.ProcessPacket(packet.data(), packet.size(), 0, 18, f.codec,
        0, true, {}, false, ASFW::Encoding::AudioPacketFraming::kCip, midi);
    EXPECT_EQ(result.status, Rx::DirectRxWriteStatus::kGeometryMismatch);
    EXPECT_TRUE(result.midiGap);
    EXPECT_EQ(sink.bytes, 0U);
    EXPECT_EQ(sink.gaps, 1U);
    EXPECT_EQ(f.control.inputProducedEndFrame.load(), 0U);
}

} // namespace
