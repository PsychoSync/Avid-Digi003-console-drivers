// SPDX-License-Identifier: Apache-2.0
#include "Audio/Engine/Direct/Rx/DirectAudioReceiveConsumer.hpp"
#include "Common/WireFormat.hpp"
#include "Logging/LogRing.hpp"
#include <gtest/gtest.h>
#include <vector>
#include <memory>
#include <thread>

namespace {
namespace Runtime = ASFW::Audio::Runtime;
using Consumer = ASFW::AudioEngine::Direct::Rx::DirectAudioReceiveConsumer;
namespace Digi = ASFW::Audio::Digi003;

TEST(Digi003ConsoleCapture, FixedCapacityPagingReportsOverwriteAndDoesNotConsumeOtherReaders) {
    auto ring = std::make_unique<Digi::ConsoleCaptureRing>();
    Digi::ConsoleCapturePage page{};
    ASSERT_TRUE(ring->Query(0, page));
    EXPECT_EQ(page.recordCount, 0U);
    for (uint32_t i = 0; i < Digi::ConsoleCaptureRing::kCapacity + 30; ++i) {
        ring->Record({.sampleFrame = i, .frames = 1});
    }
    ASSERT_TRUE(ring->Query(0, page));
    EXPECT_EQ(page.oldestSequence, 31U);
    EXPECT_EQ(page.overwritten, 30U);
    EXPECT_EQ(page.recordCount, Digi::kConsoleCapturePageRecords);
    EXPECT_EQ(page.records[0].sequence, 31U);
    EXPECT_EQ(page.records[0].sampleFrame, 30U);
    Digi::ConsoleCapturePage secondReader{};
    ASSERT_TRUE(ring->Query(0, secondReader));
    EXPECT_EQ(secondReader.nextSequence, page.nextSequence);
    const auto cursor = page.nextSequence;
    ASSERT_TRUE(ring->Query(cursor, page));
    EXPECT_EQ(page.records[0].sequence, cursor + 1);
    ASSERT_TRUE(ring->Query(page.latestSequence, page));
    EXPECT_EQ(page.recordCount, 0U);
}

TEST(Digi003ConsoleCapture, CopiesOnlySlotZeroInWireOrderAndRejectsUnsafeShapes) {
    auto ring = std::make_unique<Digi::ConsoleCaptureRing>();
    for (const uint32_t rate : {44100U, 48000U, 88200U, 96000U}) {
        const uint32_t channels = rate <= 48000 ? 18 : 10;
        const uint8_t frames = rate <= 48000 ? 8 : 16;
        std::vector<uint8_t> packet(16 + frames * (channels + 1) * 4, 0xaa);
        for (uint32_t f = 0; f < frames; ++f) {
            ASFW::FW::WriteBE32(packet.data() + 16 + f * (channels + 1) * 4, 0xe0010200 + f);
        }

        Digi::ConsoleSlotRecord record{.sampleRate = rate, .frames = frames};
        ASSERT_TRUE(Digi::CaptureConsoleSlots(*ring, record, packet, channels));
        Digi::ConsoleCapturePage page{};
        ASSERT_TRUE(ring->Query(0, page));
        const auto& captured = page.records[page.recordCount - 1];
        for (uint32_t f = 0; f < frames; ++f) EXPECT_EQ(captured.words[f], 0xe0010200U + f);
        packet.pop_back();
        EXPECT_FALSE(Digi::CaptureConsoleSlots(*ring, record, packet, channels));
        record.frames = 0;
        EXPECT_FALSE(Digi::CaptureConsoleSlots(*ring, record, packet, channels));
        record.frames = 17;
        EXPECT_FALSE(Digi::CaptureConsoleSlots(*ring, record, packet, channels));
    }
}

TEST(Digi003ConsoleCapture, ConcurrentReaderNeverBlocksProducerOrReadsTornRecords) {
    auto ring = std::make_unique<Digi::ConsoleCaptureRing>();
    std::atomic<bool> done{false};
    constexpr uint32_t attempts = 20000;
    std::thread producer([&] {
        for (uint32_t i = 1; i <= attempts; ++i) {
            Digi::ConsoleSlotRecord record{.sampleFrame = i, .frames = 16};
            record.words.fill(i);
            ring->Record(record);
        }
        done.store(true, std::memory_order_release);
    });
    uint64_t cursor = 0;
    while (!done.load(std::memory_order_acquire)) {
        Digi::ConsoleCapturePage page{};
        if (!ring->Query(cursor, page)) continue;
        for (uint32_t i = 0; i < page.recordCount; ++i) {
            const auto& r = page.records[i];
            for (const auto word : r.words) EXPECT_EQ(word, r.sampleFrame);
        }
        cursor = page.nextSequence;
    }
    producer.join();
    Digi::ConsoleCapturePage page{};
    ASSERT_TRUE(ring->Query(cursor, page));
    EXPECT_EQ(page.latestSequence + page.contentionDrops, attempts);
}

struct Binding final : Runtime::IDirectAudioBindingSource {
    Runtime::DirectAudioBindingSnapshot snapshot{};
    bool CopyDirectAudioBinding(Runtime::DirectAudioBindingSnapshot& out) noexcept override {
        out = snapshot;
        return true;
    }
};
struct Digi003ProductionRx : ::testing::Test {
    std::vector<float> input = std::vector<float>(12288 * 18, 0.25f);
    Runtime::AudioTransportControlBlock control;
    Binding binding;
    Consumer consumer{&binding, {.wireFormat = ASFW::Encoding::AudioWireFormat::kDigi003,
                                .am824Slots = 19, .streamChannels = 18}};
    mach_timebase_info_data_t saved{};
    void SetUp() override {
        ASFW::Logging::LogRing::Shared().Initialize();
        saved = ASFW::Timing::gHostTimebaseInfo;
        ASFW::Timing::gHostTimebaseInfo = {1, 1};
        binding.snapshot = {.generation = 1, .inputBase = input.data(),
            .inputBytes = input.size() * sizeof(float), .inputFrames = 12288,
            .inputChannels = 18, .control = &control, .sampleRateHz = 48000, .valid = true};
        ASSERT_NE(control.hardwareTimeline.BeginEpoch(Runtime::HardwareTimelineSource::Receive,
            Runtime::HardwareTimelineDiscontinuity::StartIO, 48000, 0), 0U);
        consumer.OnReceiveActivated();
    }
    void TearDown() override {
        consumer.OnReceiveQuiesced();
        ASFW::Timing::gHostTimebaseInfo = saved;
    }
    void Send(uint32_t cycle, uint8_t dbc, bool noData = false, uint32_t dbs = 19,
              uint16_t syt = 0xffff, uint32_t frames = 6, Consumer* receiver = nullptr,
              uint16_t wirePayloadBytes = 0) {
        std::array<uint8_t, 1300> bytes{};
        const auto stride = (binding.snapshot.inputChannels + 1U) * 4U;
        const uint16_t stamp = static_cast<uint16_t>((1U << 13) | cycle);
        bytes[0] = static_cast<uint8_t>(stamp);
        bytes[1] = static_cast<uint8_t>(stamp >> 8);
        const uint32_t wireHeaderLE = OSSwapHostToLittleInt32(
            uint32_t{wirePayloadBytes ? wirePayloadBytes :
                static_cast<uint16_t>(8 + frames * stride)} << 16);
        std::memcpy(bytes.data() + 4, &wireHeaderLE, sizeof(wireHeaderLE));
        ASFW::FW::WriteBE32(bytes.data() + 8, (2U << 24) | (dbs << 16) | dbc);
        const uint32_t fdf = ASFW::Encoding::AmdtpRateGeometryForSampleRate(binding.snapshot.sampleRateHz)->fdf;
        ASFW::FW::WriteBE32(bytes.data() + 12,
            0x90000000U | ((noData ? 0xffU : fdf) << 16) | syt);
        for (uint32_t frame = 0; frame < frames; ++frame) {
            ASFW::FW::WriteBE32(bytes.data() + 16 + frame * stride, 0x81907f00);
            ASFW::FW::WriteBE32(bytes.data() + 20 + frame * stride, 0x407fffff);
        }
        const ASFW::Isoch::IsochReceiveBatch batch{
            .drainCycleTimer = (1U << 25) | (cycle << 12),
            .drainHostTicks = 1'000'000'000ULL + cycle * 125'000ULL};
        auto& target = receiver ? *receiver : consumer;
        target.BeginReceiveBatch(batch);
        target.ConsumePacket(batch, {.descriptorIndex = cycle,
            .transferStatus = 0x11,
            .residualCount = static_cast<uint16_t>(bytes.size() - (16 + frames * stride)),
            .payload = std::span<const uint8_t>(bytes.data(), 16 + frames * stride)});
    }
    std::vector<ASFW::Logging::LogRecord> RejectRecords(
        uint64_t after, const char* contains = "[DigiRxReject]") {
        ASFW::Logging::LogRingQuery query{.afterSequence = after};
        std::snprintf(query.contains, sizeof(query.contains), "%s", contains);
        std::vector<ASFW::Logging::LogRecord> records(16);
        const auto result = ASFW::Logging::LogRing::Shared().Query(
            query, records.data(), static_cast<uint32_t>(records.size()));
        records.resize(result.recordCount);
        return records;
    }
};

TEST_F(Digi003ProductionRx, CaptureAndReceiveClockNeedNoSyntheticSytOrMpxMidi) {
    for (uint32_t cycle = 0; cycle < 2200; ++cycle) Send(cycle, static_cast<uint8_t>(cycle * 6));
    EXPECT_EQ(control.inputProducedEndFrame.load(), 13200U);
    EXPECT_TRUE(control.rxSequenceReplay.IsEstablished());
    EXPECT_FALSE(consumer.MidiBound());
    EXPECT_FLOAT_EQ(input[0], 1.0f);
    EXPECT_FLOAT_EQ(input[1], 0);
    Runtime::HostClockAnchorSample anchor{};
    ASSERT_TRUE(control.hostClockAnchor.TryReadLatest(0, anchor));
    EXPECT_GT(anchor.hostTicks, 0U);
    EXPECT_EQ(anchor.timelineEpoch, control.hardwareTimeline.Epoch());
    EXPECT_GT(control.rxDataPackets.load(), 0U);
    ASFW::Driver::RxSytCadence::Snapshot cadence{};
    ASSERT_TRUE(control.rxSytCadence.TrySnapshot(cadence));
    EXPECT_FALSE(cadence.established);
}

TEST_F(Digi003ProductionRx, ConsoleTapObservesAcceptedSlotWithoutChangingPcmOrBindingMidi) {
    Digi::ConsoleCapturePage before{};
    ASSERT_TRUE(Digi::ConsoleCaptureRing::Shared().Query(0, before));
    Send(0, 0, false, 19, 0);
    Digi::ConsoleCapturePage page{};
    ASSERT_TRUE(Digi::ConsoleCaptureRing::Shared().Query(before.latestSequence, page));
    ASSERT_EQ(page.recordCount, 1U);
    const auto& r = page.records[0];
    EXPECT_NE(r.streamToken, 0U);
    EXPECT_EQ(r.bindingGeneration, binding.snapshot.generation);
    EXPECT_EQ(r.sampleRate, 48000U);
    EXPECT_EQ(r.frames, 6U);
    EXPECT_EQ(r.dbc, 0U);
    EXPECT_EQ(r.receiveTimestamp, 0x2000U);
    EXPECT_EQ(r.sampleFrame, 0U);
    for (uint32_t f = 0; f < r.frames; ++f) EXPECT_EQ(r.words[f], 0x81907f00U);
    EXPECT_FLOAT_EQ(input[0], 1.0f);
    EXPECT_FLOAT_EQ(input[1], 0);
    EXPECT_EQ(control.inputProducedEndFrame.load(), 6U);
    EXPECT_FALSE(consumer.MidiBound());
    EXPECT_EQ(consumer.MidiCounters().bytesDelivered, 0U);
    const auto cursor = page.nextSequence;
    Send(1, 0, true);
    Send(2, 0, false, 19, 0, 0);
    Send(3, 6, false, 18);
    ASSERT_TRUE(Digi::ConsoleCaptureRing::Shared().Query(cursor, page));
    EXPECT_EQ(page.recordCount, 0U);
}

TEST_F(Digi003ProductionRx, ObservedZeroSytEstablishesClockBeforeStartTimeoutAtAllFourRates) {
    consumer.OnReceiveQuiesced();
    for (const uint32_t rate : {44100U, 48000U, 88200U, 96000U}) {
        SCOPED_TRACE(rate);
        control.ResetForStart();
        binding.snapshot.sampleRateHz = rate;
        const uint32_t channels = rate <= 48000 ? 18U : 10U;
        const uint32_t ringFrames = rate <= 48000 ? 12288U : 24576U;
        input.assign(ringFrames * channels, 0.25f);
        binding.snapshot.inputBase = input.data();
        binding.snapshot.inputBytes = input.size() * sizeof(float);
        binding.snapshot.inputChannels = channels;
        binding.snapshot.inputFrames = ringFrames;
        ++binding.snapshot.generation;
        Consumer receiver{&binding, {.wireFormat = ASFW::Encoding::AudioWireFormat::kDigi003,
                                     .am824Slots = channels + 1U, .streamChannels = channels}};
        const auto epoch = control.hardwareTimeline.BeginEpoch(
            Runtime::HardwareTimelineSource::Receive,
            Runtime::HardwareTimelineDiscontinuity::StartIO, rate, 0);
        ASSERT_NE(epoch, 0U);
        uint32_t timingLosses = 0;
        uint32_t readyNotifications = 0;
        uint32_t anchorNotifications = 0;
        receiver.SetTimingLossCallback([&] { ++timingLosses; });
        receiver.SetReplayReadyCallback([&] { ++readyNotifications; });
        receiver.SetZtsAnchorReadyCallback([&](uint64_t) { ++anchorNotifications; });
        receiver.OnReceiveActivated();
        // The hardware trial starts with one NO-DATA packet, then 396/472-byte
        // packets at 44.1 kHz with SYT=0000, not the old fixture's SYT=ffff.
        Send(0, 0, true, channels + 1U, 0, 0, &receiver);
        uint64_t framesSent = 0;
        uint32_t firstAnchorCycle = 0;
        for (uint32_t cycle = 1; cycle <= 5000; ++cycle) {
            const auto frames = static_cast<uint32_t>(
                (uint64_t{cycle} * rate) / 8000 -
                (uint64_t{cycle - 1} * rate) / 8000);
            Send(cycle, static_cast<uint8_t>(framesSent), false, channels + 1U, 0, frames, &receiver);
            framesSent += frames;
            if (firstAnchorCycle == 0 && control.hostClockAnchor.generation.load() != 0) {
                firstAnchorCycle = cycle;
                Runtime::HostClockAnchorSample anchor{};
                ASSERT_TRUE(control.hostClockAnchor.TryReadLatest(0, anchor));
                EXPECT_EQ(anchor.sampleFrame, ringFrames);
                EXPECT_EQ(anchor.timelineEpoch, epoch);
                // Arrival-clock timestamp, allowing one packet's quantization.
                const uint64_t expected = 1'000'125'000ULL +
                    (uint64_t{ringFrames} * 1'000'000'000ULL) / rate;
                EXPECT_NEAR(static_cast<double>(anchor.hostTicks),
                            static_cast<double>(expected), 125'000);
            }
        }
        EXPECT_GT(firstAnchorCycle, 0U);
        EXPECT_LT(firstAnchorCycle, 4000U); // Existing 500 ms StartIO budget.
        EXPECT_EQ(control.inputProducedEndFrame.load(), framesSent);
        EXPECT_TRUE(control.rxSequenceReplay.IsEstablished());
        EXPECT_EQ(control.hardwareTimeline.Epoch(), epoch);
        EXPECT_EQ(timingLosses, 0U);
        EXPECT_EQ(readyNotifications, 1U);
        EXPECT_EQ(anchorNotifications, 2U);
        EXPECT_EQ(control.hostClockAnchor.generation.load(), 2U);
        Runtime::RxSequenceEntry entry{};
        ASSERT_TRUE(control.rxSequenceReplay.Read(
            control.rxSequenceReplay.ProducerCursor() - 1,
            control.rxSequenceReplay.Epoch(), entry));
        EXPECT_NE(entry.flags & Runtime::RxSequenceFlags::kValidCip, 0U);
        EXPECT_EQ(entry.flags & Runtime::RxSequenceFlags::kValidSyt, 0U);
        EXPECT_EQ(entry.sytOffset, UINT32_MAX);
        ASFW::Driver::RxSytCadence::Snapshot cadence{};
        ASSERT_TRUE(control.rxSytCadence.TrySnapshot(cadence));
        EXPECT_FALSE(cadence.established);
        receiver.OnReceiveQuiesced();
    }
}

TEST_F(Digi003ProductionRx, HeaderOnlyPacketDoesNotBreakDataDbcContinuityAtAnyRate) {
    consumer.OnReceiveQuiesced();
    for (const uint32_t rate : {44100U, 48000U, 88200U, 96000U}) {
        SCOPED_TRACE(rate);
        control.ResetForStart();
        binding.snapshot.sampleRateHz = rate;
        const uint32_t channels = rate <= 48000 ? 18U : 10U;
        const uint32_t frames = rate <= 48000 ? 6U : 12U;
        input.assign(24576 * channels, 0.25f);
        binding.snapshot.inputBase = input.data();
        binding.snapshot.inputBytes = input.size() * sizeof(float);
        binding.snapshot.inputChannels = channels;
        binding.snapshot.inputFrames = 24576;
        ++binding.snapshot.generation;
        Consumer receiver{&binding, {
            .wireFormat = ASFW::Encoding::AudioWireFormat::kDigi003,
            .am824Slots = channels + 1, .streamChannels = channels}};
        uint32_t losses = 0;
        receiver.SetTimingLossCallback([&] { ++losses; });
        const auto epoch = control.hardwareTimeline.BeginEpoch(
            Runtime::HardwareTimelineSource::Receive,
            Runtime::HardwareTimelineDiscontinuity::StartIO, rate, 0);
        receiver.OnReceiveActivated();
        constexpr uint32_t cycles = Runtime::RxSequenceReplayState::kReadDelay + 8;
        for (uint32_t cycle = 0; cycle < cycles; ++cycle) {
            Send(cycle, static_cast<uint8_t>(cycle * frames), false,
                 channels + 1, 0, frames, &receiver);
        }
        ASSERT_TRUE(control.rxSequenceReplay.IsEstablished());
        const auto produced = control.inputProducedEndFrame.load();
        const auto logCursor = ASFW::Logging::LogRing::Shared().Stats().latestSequence;
        Send(cycles, 0, false, channels + 1, 0, 0, &receiver);
        EXPECT_EQ(control.inputProducedEndFrame.load(), produced);
        EXPECT_EQ(control.rxNoDataPackets.load(), 1U);
        Send(cycles + 1, static_cast<uint8_t>(cycles * frames), false,
             channels + 1, 0, frames, &receiver);
        EXPECT_EQ(control.inputProducedEndFrame.load(), produced + frames);
        EXPECT_TRUE(control.rxSequenceReplay.IsEstablished());
        EXPECT_EQ(control.hardwareTimeline.Epoch(), epoch);
        EXPECT_EQ(losses, 0U);
        EXPECT_TRUE(RejectRecords(logCursor).empty());
        receiver.OnReceiveQuiesced();
    }
}

TEST_F(Digi003ProductionRx, DbcGapIsRejectedBeforePcmAndResetDoesNotKeepOldEvidence) {
    if (Digi::kRxDbcRebaseEnabled) GTEST_SKIP() << "build-51 rebase policy replaces the reject";
    uint32_t timingLosses = 0;
    consumer.SetTimingLossCallback([&] { ++timingLosses; });
    constexpr uint32_t cycles = Runtime::RxSequenceReplayState::kReadDelay + 8;
    for (uint32_t cycle = 0; cycle < cycles; ++cycle) {
        Send(cycle, static_cast<uint8_t>(cycle * 6), false, 19, 0);
    }
    ASSERT_TRUE(control.rxSequenceReplay.IsEstablished());
    const auto produced = control.inputProducedEndFrame.load();
    const auto epoch = control.hardwareTimeline.Epoch();
    const auto logCursor = ASFW::Logging::LogRing::Shared().Stats().latestSequence;
    Send(cycles, 7, false, 19, 0);
    EXPECT_EQ(control.inputProducedEndFrame.load(), produced);
    EXPECT_FALSE(control.rxSequenceReplay.IsEstablished());
    const auto records = RejectRecords(logCursor);
    ASSERT_EQ(records.size(), 1U);
    EXPECT_NE(std::strstr(records[0].message, "reason=digi-dbc"), nullptr);
    EXPECT_NE(std::strstr(records[0].message, "dbc=48/7"), nullptr);
    EXPECT_NE(std::strstr(records[0].message, "bytes=472"), nullptr);
    EXPECT_NE(std::strstr(records[0].message, "cip=02130007:90020000"), nullptr);
    EXPECT_NE(std::strstr(records[0].message, "frame=1584"), nullptr);
    EXPECT_EQ(timingLosses, 1U);
    EXPECT_GT(control.hardwareTimeline.Epoch(), epoch);
    Send(cycles + 1, 7, false, 19, 0);
    EXPECT_EQ(control.inputProducedEndFrame.load(), produced + 6);
    EXPECT_FALSE(control.rxSequenceReplay.IsEstablished());
    consumer.SetTimingLossCallback({});
}

TEST_F(Digi003ProductionRx, DbcRejectLogsWireLengthAndDmaCompletionWithoutTrustingEitherLength) {
    if (Digi::kRxDbcRebaseEnabled) GTEST_SKIP() << "build-51 rebase policy replaces the reject";
    constexpr uint32_t cycles = Runtime::RxSequenceReplayState::kReadDelay + 8;
    for (uint32_t cycle = 0; cycle < cycles; ++cycle) {
        Send(cycle, static_cast<uint8_t>(cycle * 6), false, 19, 0);
    }
    ASSERT_TRUE(control.rxSequenceReplay.IsEstablished());
    const auto produced = control.inputProducedEndFrame.load();
    const auto cursor = ASFW::Logging::LogRing::Shared().Stats().latestSequence;
    Send(cycles, 0, false, 19, 0, 6, nullptr, 8);
    EXPECT_EQ(control.inputProducedEndFrame.load(), produced);
    EXPECT_FALSE(control.rxSequenceReplay.IsEstablished());
    const auto records = RejectRecords(cursor, "[DigiRxWire]");
    ASSERT_EQ(records.size(), 1U);
    EXPECT_NE(std::strstr(records[0].message, ":00080000"), nullptr);
    EXPECT_NE(std::strstr(records[0].message, "isoBytes=8 dmaBytes=464"), nullptr);
    EXPECT_NE(std::strstr(records[0].message, "xfer=0011 residual=828"), nullptr);
    EXPECT_NE(std::strstr(records[0].message, "slot0=81907f00 pcm0=407fffff"), nullptr);
    EXPECT_NE(std::strstr(records[0].message, "tail=00000000"), nullptr);
}

TEST_F(Digi003ProductionRx, DeviceDbcRestartRebasesWithoutTimingLossWhenPolicyEnabled) {
    if (!Digi::kRxDbcRebaseEnabled) GTEST_SKIP() << "requires ASFW_ENABLE_DIGI003_EXPERIMENTAL";
    uint32_t timingLosses = 0;
    consumer.SetTimingLossCallback([&] { ++timingLosses; });
    constexpr uint32_t cycles = Runtime::RxSequenceReplayState::kReadDelay + 8;
    for (uint32_t cycle = 0; cycle < cycles; ++cycle) {
        Send(cycle, static_cast<uint8_t>(cycle * 6), false, 19, 0);
    }
    ASSERT_TRUE(control.rxSequenceReplay.IsEstablished());
    const auto produced = control.inputProducedEndFrame.load();
    const auto epoch = control.hardwareTimeline.Epoch();
    const auto cursor = ASFW::Logging::LogRing::Shared().Stats().latestSequence;
    // The 003 restarts at DBC 0, as in every build-50 Tahoe reject.
    Send(cycles, 0, false, 19, 0);
    Send(cycles + 1, 6, false, 19, 0);
    EXPECT_EQ(control.inputProducedEndFrame.load(), produced + 12);
    EXPECT_TRUE(control.rxSequenceReplay.IsEstablished());
    EXPECT_EQ(control.hardwareTimeline.Epoch(), epoch);
    EXPECT_EQ(timingLosses, 0U);
    EXPECT_TRUE(RejectRecords(cursor).empty());
    const auto rebases = RejectRecords(cursor, "[DigiRxRebase]");
    ASSERT_EQ(rebases.size(), 1U);
    EXPECT_NE(std::strstr(rebases[0].message, "dbc=48/0"), nullptr);
    consumer.SetTimingLossCallback({});
}

TEST_F(Digi003ProductionRx, ReceivePacketBoundIsNotTheSixFrameTransmitCadence) {
    for (const uint32_t rate : {44100U, 48000U}) {
        SCOPED_TRACE(rate);
        consumer.OnReceiveQuiesced();
        control.ResetForStart();
        binding.snapshot.sampleRateHz = rate;
        ++binding.snapshot.generation;
        const auto epoch = control.hardwareTimeline.BeginEpoch(
            Runtime::HardwareTimelineSource::Receive,
            Runtime::HardwareTimelineDiscontinuity::StartIO, rate, 0);
        ASSERT_NE(epoch, 0U);
        consumer.OnReceiveActivated();
        uint32_t losses = 0;
        consumer.SetTimingLossCallback([&] { ++losses; });
        constexpr uint32_t cycles = Runtime::RxSequenceReplayState::kReadDelay + 8;
        uint64_t frame = 0;
        for (uint32_t cycle = 0; cycle < cycles; ++cycle) {
            Send(cycle, static_cast<uint8_t>(frame), false, 19, 0);
            frame += 6;
        }
        ASSERT_TRUE(control.rxSequenceReplay.IsEstablished());
        for (const uint32_t frames : {7U, 8U}) {
            Send(cycles + frames - 7, static_cast<uint8_t>(frame), false, 19, 0, frames);
            frame += frames;
            EXPECT_EQ(control.inputProducedEndFrame.load(), frame);
            EXPECT_TRUE(control.rxSequenceReplay.IsEstablished());
            EXPECT_EQ(control.hardwareTimeline.Epoch(), epoch);
            EXPECT_EQ(losses, 0U);
        }
        const auto logCursor = ASFW::Logging::LogRing::Shared().Stats().latestSequence;
        Send(cycles + 2, static_cast<uint8_t>(frame), false, 19, 0, 9);
        EXPECT_EQ(control.inputProducedEndFrame.load(), frame);
        EXPECT_FALSE(control.rxSequenceReplay.IsEstablished());
        EXPECT_EQ(losses, 1U);
        const auto records = RejectRecords(logCursor);
        ASSERT_EQ(records.size(), 1U);
        EXPECT_NE(std::strstr(records[0].message, "reason=digi-packet-size"), nullptr);
        EXPECT_NE(std::strstr(records[0].message, "bytes=700"), nullptr);
        EXPECT_NE(std::strstr(records[0].message, "frame=1599"), nullptr);
        consumer.SetTimingLossCallback({});
    }
}

TEST_F(Digi003ProductionRx, ZeroSytStillRequiresContinuousReceiveCyclesAfterClockPublication) {
    uint32_t timingLosses = 0;
    consumer.SetTimingLossCallback([&] { ++timingLosses; });
    for (uint32_t cycle = 0; cycle < 2300; ++cycle) {
        Send(cycle, static_cast<uint8_t>(cycle * 6), false, 19, 0);
    }
    ASSERT_TRUE(control.rxSequenceReplay.IsEstablished());
    ASSERT_EQ(control.hostClockAnchor.generation.load(), 1U);
    const auto epoch = control.hardwareTimeline.Epoch();
    // DBC remains continuous, but one receive cycle is missing.
    Send(2301, static_cast<uint8_t>(2300 * 6), false, 19, 0);
    EXPECT_FALSE(control.rxSequenceReplay.IsEstablished());
    EXPECT_EQ(timingLosses, 1U);
    EXPECT_GT(control.hardwareTimeline.Epoch(), epoch);
    EXPECT_EQ(control.hostClockAnchor.generation.load(), 1U);
    Runtime::HostClockAnchorSample oldAnchor{};
    ASSERT_TRUE(control.hostClockAnchor.TryReadLatest(0, oldAnchor));
    EXPECT_NE(oldAnchor.timelineEpoch, control.hardwareTimeline.Epoch());
    Send(2302, static_cast<uint8_t>(2301 * 6), false, 19, 0);
    EXPECT_FALSE(control.rxSequenceReplay.IsEstablished());
    consumer.SetTimingLossCallback({});
}

TEST_F(Digi003ProductionRx, NoDataAndWrongDbsCannotEstablishCaptureOrClock) {
    for (uint32_t cycle = 0; cycle < 64; ++cycle) Send(cycle, 0, true);
    EXPECT_EQ(control.inputProducedEndFrame.load(), 0U);
    EXPECT_FALSE(control.rxSequenceReplay.IsEstablished());
    Send(64, 0, false, 18);
    EXPECT_EQ(control.inputProducedEndFrame.load(), 0U);
    EXPECT_FLOAT_EQ(input[0], 0.25f);
}
}
