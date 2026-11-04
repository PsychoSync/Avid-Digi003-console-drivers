// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (c) 2026 ASFireWire Project
// Private host/session integration tests using the GPL playback path.
#include "Audio/Protocols/Digi003/Digi003DeviceProtocol.hpp"
#include "Audio/Host/Digi003FamilyAdapter.hpp"
#include "Digi003TestBus.hpp"
#include <gtest/gtest.h>
#include <chrono>
#include <thread>

namespace {
namespace Digi = ASFW::Audio::Digi003;
namespace Audio = ASFW::Audio;
namespace Discovery = ASFW::Discovery;
namespace Amdtp = ASFW::Protocols::Audio::AMDTP;
using Reg = Digi::Register;

class Provider final : public Amdtp::IAmdtpTxSlotProvider {
public:
    std::array<uint8_t, Digi::Digi003TxPacketProducer::kMaximumPacketBytes> bytes{};
    bool acquire{true}, publish{true};
    uint32_t acquireCalls{0}, publishCalls{0};
    bool AcquireWritableSlot(uint64_t index, Amdtp::TxPacketSlotView& out) noexcept override {
        ++acquireCalls;
        out = {index, bytes.data(), static_cast<uint32_t>(bytes.size())};
        return acquire;
    }
    bool PublishSlot(const Amdtp::PreparedTxPacket&) noexcept override {
        ++publishCalls;
        return publish;
    }
    uint32_t SlotCount() const noexcept override { return 1; }
};

class Digi003HostSession : public ::testing::Test {
protected:
    Discovery::DeviceRegistry registry;
    ASFW::Tests::Digi003::DigiBus bus;
    Discovery::ConfigROM rom;
    std::unique_ptr<Digi::Digi003Notifications> notifications;
    std::unique_ptr<Digi::Digi003DeviceProtocol> protocol;
    Audio::Runtime::AudioTransportControlBlock control;
    std::array<float, 128 * 18> capture{};
    Audio::Runtime::AudioGraphBinding binding;
    std::atomic<bool> cancel{false};
    Provider provider;

    void SetUp() override {
        rom.bib.guid = 0x00a07e0000aa0000ULL;
        rom.gen = Discovery::Generation{1};
        rom.nodeId = 2;
        (void)registry.UpsertFromROM(rom, {});
        notifications = std::make_unique<Digi::Digi003Notifications>(registry);
        MakeProtocol();
        binding.guid = rom.bib.guid;
        binding.sampleRateHz = 48000;
        binding.deviceToHostAm824Slots = 19;
        binding.memory.inputBase = capture.data();
        binding.memory.inputFrameCapacity = 128;
        binding.memory.inputChannels = 18;
        binding.control = &control;
    }
    void MakeProtocol() {
        const ASFW::Protocols::Ports::ProtocolRegisterIO io{
            bus, bus, registry, *registry.CurrentRoute(rom.bib.guid)};
        protocol = std::make_unique<Digi::Digi003DeviceProtocol>(io, bus, *notifications);
        protocol->AsFamilyDriver()->SetTeardownCancelToken(&cancel);
    }
    Digi::Digi003HostSession& Session() { return protocol->HostSession(); }
    void Start(uint32_t rate = 48000, Audio::Runtime::IDirectAudioBindingSource* source = nullptr) {
        binding.sampleRateHz = rate;
        const auto pcm = *Digi::PcmChannels(rate);
        binding.deviceToHostAm824Slots = pcm + 1;
        binding.memory.inputChannels = pcm;
        ASSERT_EQ(protocol->Initialize(), kIOReturnSuccess);
        ASSERT_EQ(source ? Session().BindHostStream(source) : Session().BindHost(binding), kIOReturnSuccess);
        ASSERT_TRUE(protocol->AsFamilyDriver()->Configure(
            {.deviceToHostIsoChannel = 17, .hostToDeviceIsoChannel = 5}, {.sampleRateHz = rate}));
        ASSERT_TRUE(protocol->AsFamilyDriver()->AssignChannels(
            {.deviceToHostIsoChannel = 17, .hostToDeviceIsoChannel = 5}));
        ASSERT_TRUE(protocol->AsFamilyDriver()->ArmDeviceRx());
        ASSERT_TRUE(protocol->AsFamilyDriver()->ArmDeviceTxAndEnable());
    }
    std::vector<uint8_t> RxPacket(uint8_t dbc = 0, uint32_t frames = 6) {
        const auto slots = *Digi::PcmChannels(binding.sampleRateHz) + 1U;
        const auto stride = slots * 4U;
        const auto fdf = ASFW::Encoding::AmdtpRateGeometryForSampleRate(binding.sampleRateHz)->fdf;
        std::vector<uint8_t> packet(16U + frames * stride);
        ASFW::FW::WriteBE32(packet.data() + 8, 0x02000000U | (slots << 16U) | dbc);
        ASFW::FW::WriteBE32(packet.data() + 12, 0x9000ffffU | (uint32_t{fdf} << 16U));
        for (uint32_t frame = 0; frame < frames; ++frame) {
            ASFW::FW::WriteBE32(packet.data() + 16 + frame * stride, 0x8090017fU);
            ASFW::FW::WriteBE32(packet.data() + 20 + frame * stride, 0x407fffffU);
        }
        return packet;
    }
    void Invalidate() {
        rom.gen = Discovery::Generation{2};
        bus.generation = ASFW::FW::Generation{2};
        (void)registry.UpsertFromROM(rom, {});
    }
};

TEST_F(Digi003HostSession, ProtocolInitializationIsInertAndGeometryProbeIsReadOnly) {
    EXPECT_EQ(protocol->Initialize(), kIOReturnSuccess);
    EXPECT_TRUE(bus.ops.empty());
    Audio::AudioStreamRuntimeCaps caps{};
    EXPECT_FALSE(protocol->GetRuntimeAudioStreamCaps(caps));
    uint32_t calls = 0;
    protocol->EnsureRuntimeStreamGeometry([&](IOReturn status) {
        ++calls;
        EXPECT_EQ(status, kIOReturnSuccess);
    });
    EXPECT_EQ(calls, 1U);
    ASSERT_EQ(bus.ops.size(), 1U);
    EXPECT_EQ(bus.ops[0].reg, Reg::LocalRate);
    EXPECT_TRUE(bus.Writes().empty());
    ASSERT_TRUE(protocol->GetRuntimeAudioStreamCaps(caps));
    EXPECT_EQ(caps.sampleRateHz, 48000U);
    EXPECT_EQ(caps.hostInputPcmChannels, 18U);
    EXPECT_EQ(caps.hostToDeviceAm824Slots, 19U);
}

TEST_F(Digi003HostSession, ProductionConfirmationUsesSharedEvidenceAndBindingGeneration) {
    struct Source final : Audio::Runtime::IDirectAudioBindingSource {
        Audio::Runtime::DirectAudioBindingSnapshot snapshot;
        bool CopyDirectAudioBinding(Audio::Runtime::DirectAudioBindingSnapshot& out) noexcept override {
            out = snapshot;
            return true;
        }
    } source;
    source.snapshot = {.generation = 7, .inputBase = capture.data(), .inputBytes = sizeof(capture),
        .inputFrames = 128, .inputChannels = 18, .outputBase = capture.data(),
        .outputBytes = sizeof(capture), .outputFrames = 128, .outputChannels = 18,
        .control = &control, .sampleRateHz = 48000, .valid = true};
    Start(48000, &source);
    EXPECT_FALSE(Session().PacketsReady());
    control.transmitTimingReady.store(1);
    control.inputProducedEndFrame.store(6);
    EXPECT_FALSE(Session().PacketsReady());
    for (uint32_t i = 0; i < Audio::Runtime::RxSequenceReplayState::kReadDelay; ++i) {
        control.rxSequenceReplay.Publish({.firstAudioFrame = i * 6U, .dataBlocks = 6});
    }
    ASSERT_TRUE(control.rxSequenceReplay.MarkEstablished());
    EXPECT_TRUE(Session().PacketsReady());
    ASSERT_TRUE(Session().Confirm());
    ++source.snapshot.generation;
    EXPECT_FALSE(Session().PacketsReady());
    ASSERT_EQ(Session().Stop(), kIOReturnSuccess);
    control.transmitTimingReady.store(1);
    EXPECT_FALSE(Session().PacketsReady());
}

TEST_F(Digi003HostSession, ProductionAdapterIsGatedAndAdvertisesTransactionalCatalog) {
    Audio::Host::Digi003FamilyAdapter adapter;
    auto policy = std::make_shared<ASFW::DeviceProfiles::Audio::ResolvedDevicePolicy>();
    policy->plan.family = ASFW::DeviceProfiles::Audio::AudioFamilyProviderId::Digi003;
    policy->plan.profileBuilder = ASFW::DeviceProfiles::Audio::ProfileBuilderId::Digi003;
    std::shared_ptr<Audio::IDeviceProtocol> owner = std::move(protocol);
    bool called = false;
    adapter.Describe({.record = *registry.SnapshotByGuid(rom.bib.guid),
                      .policy = policy, .protocol = owner},
        [&](Audio::Host::DescribeResult result) {
            called = true;
            if constexpr (Digi::kProductionWiringEnabled) {
                ASSERT_TRUE(std::holds_alternative<Audio::Model::ASFWAudioDevice>(result));
                const auto& model = std::get<Audio::Model::ASFWAudioDevice>(result);
                EXPECT_EQ(model.profileBuilderId,
                    static_cast<uint32_t>(ASFW::DeviceProfiles::Audio::ProfileBuilderId::Digi003));
                EXPECT_EQ(model.sampleRates, (std::vector<uint32_t>{44100, 48000, 88200, 96000}));
                EXPECT_TRUE(model.usesRateFormations);
                EXPECT_EQ(model.rateFormationCandidates.size(), 4U);
                EXPECT_EQ(model.inputChannelCount, 18U);
                EXPECT_EQ(model.outputChannelCount, 18U);
                EXPECT_TRUE(model.resolvedGeometryRequired);
            } else {
                EXPECT_TRUE(std::holds_alternative<Audio::Host::DescribeRefusal>(result));
                EXPECT_TRUE(bus.ops.empty());
            }
        });
    EXPECT_TRUE(called);
}

TEST_F(Digi003HostSession, ProductionAdapterCannotPublishTwoXAsAnEighteenChannelDevice) {
    Audio::Host::Digi003FamilyAdapter adapter;
    auto policy = std::make_shared<ASFW::DeviceProfiles::Audio::ResolvedDevicePolicy>();
    policy->plan.family = ASFW::DeviceProfiles::Audio::AudioFamilyProviderId::Digi003;
    policy->plan.profileBuilder = ASFW::DeviceProfiles::Audio::ProfileBuilderId::Digi003;
    bus.values[Reg::LocalRate] = 2;
    std::shared_ptr<Audio::IDeviceProtocol> owner = std::move(protocol);
    bool called = false;
    adapter.Describe({.record = *registry.SnapshotByGuid(rom.bib.guid),
                      .policy = policy, .protocol = owner},
        [&](Audio::Host::DescribeResult result) {
            called = true;
            if constexpr (Digi::kProductionWiringEnabled) {
                ASSERT_TRUE(std::holds_alternative<Audio::Model::ASFWAudioDevice>(result));
                const auto& model = std::get<Audio::Model::ASFWAudioDevice>(result);
                EXPECT_EQ(model.currentSampleRate, 88200U);
                EXPECT_EQ(model.inputChannelCount, 10U);
                EXPECT_EQ(model.outputChannelCount, 10U);
                EXPECT_EQ(model.captureStreams.front().am824Slots, 11U);
                EXPECT_EQ(model.captureStreams.front().midiPorts, 0U);
            } else {
                ASSERT_TRUE(std::holds_alternative<Audio::Host::DescribeRefusal>(result));
            }
        });
    EXPECT_TRUE(called);
}

TEST_F(Digi003HostSession, HostSourceNodeAndRouteReuseNeverUseAnInvalidOrRetiredRoute) {
    uint32_t node = 0;
    const auto route = *registry.CurrentRoute(rom.bib.guid);
    EXPECT_TRUE(protocol->CanUpdateRuntimeRoute(route));
    ASSERT_EQ(protocol->ReadHostSourceNode(node), kIOReturnSuccess);
    EXPECT_EQ(node, 1U);
    EXPECT_TRUE(bus.ops.empty());
    bus.localNode = 63;
    EXPECT_EQ(protocol->ReadHostSourceNode(node), kIOReturnNotReady);
    Invalidate();
    EXPECT_FALSE(protocol->CanUpdateRuntimeRoute(*registry.CurrentRoute(rom.bib.guid)));
    EXPECT_EQ(protocol->ReadHostSourceNode(node), kIOReturnOffline);
    EXPECT_TRUE(bus.ops.empty());
}

TEST_F(Digi003HostSession, DeferredProbeDoesNotBlockCallerAndCancellationCompletesExactlyOnce) {
    bus.holdAt = 0;
    uint32_t calls = 0;
    protocol->EnsureRuntimeStreamGeometry([&](IOReturn status) {
        ++calls;
        EXPECT_EQ(status, kIOReturnAborted);
    });
    EXPECT_EQ(calls, 0U);
    protocol->EnsureRuntimeStreamGeometry([](IOReturn status) { EXPECT_EQ(status, kIOReturnBusy); });
    protocol->CancelPendingPreparation();
    EXPECT_EQ(calls, 1U);
    bus.DeliverLate();
    EXPECT_EQ(calls, 1U);
    Audio::AudioStreamRuntimeCaps caps;
    EXPECT_FALSE(protocol->GetRuntimeAudioStreamCaps(caps));
}

TEST_F(Digi003HostSession, DestroyingProtocolCancelsProbeAndLateTransportCompletionIsHarmless) {
    bus.holdAt = 0;
    uint32_t calls = 0;
    protocol->EnsureRuntimeStreamGeometry([&](IOReturn status) {
        ++calls;
        EXPECT_EQ(status, kIOReturnAborted);
    });
    protocol.reset();
    EXPECT_EQ(calls, 1U);
    ASSERT_EQ(bus.cancelled.size(), 1U);
    bus.DeliverLate();
    EXPECT_EQ(calls, 1U);
    EXPECT_TRUE(bus.Writes().empty());
}

TEST_F(Digi003HostSession, GeometryRejectsInvalidRatesShortReadsAndStaleCompletion) {
    for (const auto value : {5U, 15U}) {
        bus.values[Reg::LocalRate] = value;
        protocol->EnsureRuntimeStreamGeometry([](IOReturn status) { EXPECT_EQ(status, kIOReturnBadArgument); });
    }
    bus.values[Reg::LocalRate] = 1;
    bus.shortRead = Reg::LocalRate;
    protocol->EnsureRuntimeStreamGeometry([](IOReturn status) { EXPECT_EQ(status, kIOReturnUnderrun); });
    bus.shortRead.reset();
    bus.holdAt = bus.ops.size();
    uint32_t calls = 0;
    protocol->EnsureRuntimeStreamGeometry([&](IOReturn status) {
        ++calls;
        EXPECT_EQ(status, kIOReturnOffline);
    });
    Invalidate();
    bus.CompletePending();
    EXPECT_EQ(calls, 1U);
}

TEST_F(Digi003HostSession, InlineDuplicateGeometryCompletionsCannotRepublishOrCallClientTwice) {
    bus.duplicateCompletions = true;
    uint32_t calls = 0;
    protocol->EnsureRuntimeStreamGeometry([&](IOReturn status) {
        ++calls;
        EXPECT_EQ(status, kIOReturnSuccess);
    });
    EXPECT_EQ(calls, 1U);
    Audio::AudioStreamRuntimeCaps caps;
    ASSERT_TRUE(protocol->GetRuntimeAudioStreamCaps(caps));
    EXPECT_EQ(caps.sampleRateHz, 48000U);
}

TEST_F(Digi003HostSession, FormationsNeverClaimHardwareValidationOrGenericMidiPorts) {
    const auto formations = protocol->RateFormations();
    ASSERT_TRUE(formations);
    ASSERT_EQ(formations->size(), 4U);
    for (const auto& formation : *formations) {
        EXPECT_FALSE(formation.hardwareValidated);
        EXPECT_TRUE(formation.protocolSupported);
        EXPECT_EQ(formation.mode, ASFW::Encoding::StreamMode::kNonBlocking);
        ASSERT_EQ(formation.playback.size(), 1U);
        const auto channels = formation.sampleRateHz <= 48000U ? 18U : 10U;
        EXPECT_EQ(formation.playback[0].dataBlockSize, channels + 1U);
        EXPECT_EQ(formation.playback[0].midiSlots, 0U);
        EXPECT_EQ(formation.playback[0].midiPortCount, 0U);
        EXPECT_EQ(formation.playback[0].pcmSlots.SlotFor(0), 1U);
        EXPECT_EQ(formation.capture[0].pcmSlots.SlotFor(channels - 1U), channels);
        const auto resolved = Audio::Runtime::ResolveAudioConfiguration(
            formation.sampleRateHz, *formations, {}, {}, 1);
        ASSERT_FALSE(resolved);
        EXPECT_EQ(resolved.error(), formation.protocolSupported
            ? Audio::Runtime::ConfigurationError::HardwareUnvalidated
            : Audio::Runtime::ConfigurationError::ProtocolUnsupported);
        const auto allocation = Audio::Runtime::MaximumFormationAllocation(*formations,
            {ASFW::IsochTransport::kAllocatedFrameRingFrames, 18, 18, 0});
        ASSERT_TRUE(allocation);
        const auto experimental = Audio::Runtime::ResolveAudioConfiguration(
                formation.sampleRateHz, *formations, {64, 64, 128, 128}, *allocation, 1,
                Audio::Runtime::ConfigurationValidationPolicy::HardwareBatch);
        ASSERT_TRUE(experimental);
        EXPECT_EQ(experimental->captureChannels, channels);
        EXPECT_EQ(experimental->playbackChannels, channels);
    }
}

TEST_F(Digi003HostSession, AllRatePairsStopApplyRebindAndConfirmWithNewGeometry) {
    for (const auto prior : {44100U, 48000U, 88200U, 96000U}) {
        for (const auto target : {44100U, 48000U, 88200U, 96000U}) {
            Start(prior);
            const auto oldEpoch = Session().Epoch();
            ASSERT_EQ(Session().Stop(), kIOReturnSuccess);
            ASSERT_TRUE(Session().ApplyClockIdle({.sampleRateHz = target}));
            const auto writes = bus.Writes().size();
            bool observed = false;
            protocol->ReadRateObservation([&](IOReturn status, Audio::RateHardwareObservation value) {
                observed = true;
                ASSERT_EQ(status, kIOReturnSuccess);
                EXPECT_TRUE(value.clockConfirmed);
                EXPECT_EQ(value.caps.sampleRateHz, target);
                EXPECT_EQ(value.caps.hostInputPcmChannels, *Digi::PcmChannels(target));
            });
            EXPECT_TRUE(observed);
            EXPECT_EQ(bus.Writes().size(), writes);
            Start(target);
            const auto epoch = Session().Epoch();
            EXPECT_GT(epoch, oldEpoch);
            EXPECT_EQ(Session().Produce(oldEpoch, provider, 0).error(), kIOReturnOffline);
            const auto packet = Session().Produce(epoch, provider, 0);
            ASSERT_TRUE(packet);
            const uint32_t frames = target <= 48000 ? 6U : 12U;
            EXPECT_EQ(packet->framesInPacket, frames);
            ASSERT_TRUE(Session().Receive(epoch, RxPacket(0, frames)));
            EXPECT_FLOAT_EQ(capture[0], 1.0f);
            ASSERT_EQ(Session().ObserveTransmitCompletion(epoch, 1), kIOReturnSuccess);
            ASSERT_TRUE(Session().Confirm());
            ASSERT_EQ(Session().Stop(), kIOReturnSuccess);
        }
    }
}

TEST_F(Digi003HostSession, RateObservationRejectsExternalClockFailuresAndRetiredRoutes) {
    bus.values[Reg::ClockSource] = 1;
    bus.values[Reg::ExternalClockDetected] = 0;
    protocol->ReadRateObservation([](IOReturn status, Audio::RateHardwareObservation value) {
        EXPECT_EQ(status, kIOReturnSuccess);
        EXPECT_FALSE(value.clockConfirmed);
    });
    bus.failAt = bus.ops.size();
    protocol->ReadRateObservation([](IOReturn status, Audio::RateHardwareObservation) {
        EXPECT_EQ(status, kIOReturnError);
    });
    Invalidate();
    const auto count = bus.ops.size();
    protocol->ReadRateObservation([](IOReturn status, Audio::RateHardwareObservation) {
        EXPECT_EQ(status, kIOReturnOffline);
    });
    EXPECT_EQ(bus.ops.size(), count);
    EXPECT_TRUE(bus.Writes().empty());
}

TEST_F(Digi003HostSession, RealFamilyStagesRequireBothTxCompletionAndCapturedPcmToConfirm) {
    Start();
    const auto epoch = Session().Epoch();
    ASSERT_NE(epoch, 0U);
    EXPECT_TRUE(protocol->AsFamilyDriver()->GetStopPolicy().stopHostContextsBeforeDevice);
    EXPECT_FALSE(Session().PacketsReady());
    ASSERT_TRUE(Session().Produce(epoch, provider, 0));
    // Provider admission is not transport completion.
    EXPECT_FALSE(Session().PacketsReady());
    ASSERT_TRUE(Session().Receive(epoch, RxPacket()));
    EXPECT_FLOAT_EQ(capture[0], 1.0f);
    EXPECT_EQ(control.inputProducedEndFrame.load(), 6U);
    EXPECT_FALSE(Session().PacketsReady());
    ASSERT_EQ(Session().ObserveTransmitCompletion(epoch, 1), kIOReturnSuccess);
    EXPECT_TRUE(protocol->AsFamilyDriver()->Confirm());
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
}

TEST_F(Digi003HostSession, HostSamplesAreOwnedAndFailureDoesNotConsumeQueuedPcm) {
    Start();
    const auto epoch = Session().Epoch();
    // Startup no-PCM primes a packet without altering DOT state.
    ASSERT_TRUE(Session().Produce(epoch, provider, 0));
    EXPECT_EQ(Session().NextPlaybackFrame(), 6U);
    ASSERT_EQ(Session().BeginPlayback(epoch), kIOReturnSuccess);
    std::array<float, 128 * 18> samples{};
    samples[0] = 1.0f;
    const Amdtp::HostAudioBufferView view{samples.data(), 6, 128, 0, 18};
    ASSERT_EQ(Session().SubmitPlayback(epoch, view), kIOReturnSuccess);
    samples.fill(-1.0f); // HAL may reuse its source immediately after submission.
    provider.acquire = false;
    EXPECT_FALSE(Session().Produce(epoch, provider, 1));
    provider.acquire = true;
    ASSERT_TRUE(Session().Produce(epoch, provider, 1));
    EXPECT_EQ(provider.bytes[13], 0x7f);
    EXPECT_EQ(provider.bytes[15], 0xff);
    ASSERT_TRUE(Session().Produce(epoch, provider, 2));
    EXPECT_EQ(Session().NextPlaybackFrame(), 18U);
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
}

TEST_F(Digi003HostSession, FractionalPacketsConsumeArbitraryHostChunksExactlyOnce) {
    Start(44100);
    const auto epoch = Session().Epoch();
    ASSERT_EQ(Session().BeginPlayback(epoch), kIOReturnSuccess);
    std::array<float, 441 * 18> samples{};
    for (size_t frame = 0; frame < 441; ++frame) samples[frame * 18] = frame % 2 ? -1.0f : 1.0f;
    ASSERT_EQ(Session().SubmitPlayback(epoch, {samples.data(), 0, 128, 0, 18}), kIOReturnSuccess);
    ASSERT_EQ(Session().SubmitPlayback(epoch, {samples.data() + 128 * 18, 128, 313, 0, 18}), kIOReturnSuccess);
    uint32_t frames = 0;
    for (uint32_t packet = 0; packet < 80; ++packet) {
        const auto result = Session().Produce(epoch, provider, packet);
        ASSERT_TRUE(result);
        EXPECT_EQ(result->firstAudioFrame, frames);
        frames += result->framesInPacket;
    }
    EXPECT_EQ(frames, 441U);
    const auto attempts = provider.acquireCalls;
    EXPECT_EQ(Session().Produce(epoch, provider, 80).error(), kIOReturnNotReady);
    EXPECT_EQ(provider.acquireCalls, attempts);
    EXPECT_EQ(Session().NextPlaybackFrame(), 441U);
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
}

TEST_F(Digi003HostSession, PublicationFailureClosesAdmissionForEveryHostSurfaceUntilStop) {
    Start();
    const auto epoch = Session().Epoch();
    provider.publish = false;
    EXPECT_FALSE(Session().Produce(epoch, provider, 0));
    EXPECT_EQ(Session().Produce(epoch, provider, 0).error(), kIOReturnOffline);
    EXPECT_EQ(Session().Receive(epoch, RxPacket()).error(), kIOReturnOffline);
    EXPECT_EQ(Session().BeginPlayback(epoch), kIOReturnOffline);
    EXPECT_EQ(Session().ObserveTransmitCompletion(epoch, 1), kIOReturnOffline);
    EXPECT_EQ(protocol->AsFamilyDriver()->Confirm().error(), kIOReturnNotReady);
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
}

TEST_F(Digi003HostSession, CompletionCursorsCannotInventReadinessOrMoveBackwards) {
    Start();
    const auto epoch = Session().Epoch();
    EXPECT_EQ(Session().ObserveTransmitCompletion(epoch, 1), kIOReturnBadArgument);
    ASSERT_TRUE(Session().Produce(epoch, provider, 0));
    ASSERT_EQ(Session().ObserveTransmitCompletion(epoch, 1), kIOReturnSuccess);
    EXPECT_EQ(Session().ObserveTransmitCompletion(epoch, 1), kIOReturnBadArgument);
    EXPECT_EQ(Session().ObserveTransmitCompletion(epoch, 0), kIOReturnBadArgument);
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
}

TEST_F(Digi003HostSession, HeaderOnlyAndNoDataPacketsNeverEstablishCaptureReadiness) {
    Start();
    const auto epoch = Session().Epoch();
    ASSERT_TRUE(Session().Produce(epoch, provider, 0));
    ASSERT_EQ(Session().ObserveTransmitCompletion(epoch, 1), kIOReturnSuccess);
    auto packet = RxPacket();
    ASFW::FW::WriteBE32(packet.data() + 12, 0x90ffffffU);
    ASSERT_TRUE(Session().Receive(epoch, packet));
    packet.resize(16);
    ASSERT_TRUE(Session().Receive(epoch, packet));
    EXPECT_FALSE(Session().PacketsReady());
    EXPECT_EQ(Session().AwaitPacketReadiness(0), kIOReturnTimeout);
    EXPECT_EQ(control.inputProducedEndFrame.load(), 0U);
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
}

TEST_F(Digi003HostSession, CaptureDiscontinuityAndPartialPacketsFaultBeforePublishingMorePcm) {
    Start();
    const auto epoch = Session().Epoch();
    ASSERT_TRUE(Session().Receive(epoch, RxPacket(250)));
    ASSERT_TRUE(Session().Receive(epoch, RxPacket(0))); // DBC wrapped after six frames.
    EXPECT_EQ(Session().Receive(epoch, RxPacket(0)).error(), kIOReturnUnderrun);
    EXPECT_EQ(control.inputProducedEndFrame.load(), 12U);
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
    Start();
    auto packet = RxPacket();
    packet.pop_back();
    EXPECT_EQ(Session().Receive(Session().Epoch(), packet).error(), kIOReturnBadArgument);
    EXPECT_EQ(control.inputProducedEndFrame.load(), 0U);
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
}

TEST_F(Digi003HostSession, CaptureAcceptsReferencePacketBoundWithoutChangingTransmitCadence) {
    for (const uint32_t rate : {44100U, 48000U}) {
        SCOPED_TRACE(rate);
        Start(rate);
        const auto epoch = Session().Epoch();
        ASSERT_TRUE(Session().Receive(epoch, RxPacket(250, 7)));
        ASSERT_TRUE(Session().Receive(epoch, RxPacket(1, 8)));
        EXPECT_EQ(control.inputProducedEndFrame.load(), 15U);
        EXPECT_EQ(Session().Receive(epoch, RxPacket(9, 9)).error(), kIOReturnBadArgument);
        EXPECT_EQ(control.inputProducedEndFrame.load(), 15U);
        EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
    }
}

TEST_F(Digi003HostSession, StopRestartNeverReusesEpochAndOldCallbacksCannotTouchNewBuffers) {
    Start();
    const auto old = Session().Epoch();
    ASSERT_TRUE(Session().Produce(old, provider, 0));
    ASSERT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
    EXPECT_EQ(Session().Receive(old, RxPacket()).error(), kIOReturnOffline);
    Start();
    const auto current = Session().Epoch();
    EXPECT_GT(current, old);
    const auto attempts = provider.acquireCalls;
    EXPECT_EQ(Session().Produce(old, provider, 0).error(), kIOReturnOffline);
    EXPECT_EQ(Session().ObserveTransmitCompletion(old, 1), kIOReturnOffline);
    EXPECT_EQ(Session().Receive(old, RxPacket()).error(), kIOReturnOffline);
    EXPECT_EQ(provider.acquireCalls, attempts);
    const auto packet = Session().Produce(current, provider, 0);
    ASSERT_TRUE(packet);
    EXPECT_EQ(packet->dbc, 0U);
    EXPECT_EQ(packet->firstAudioFrame, 0U);
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
}

TEST_F(Digi003HostSession, BusResetRequiresFreshProtocolAndNoOldRouteCleanupWrites) {
    Start();
    const auto epoch = Session().Epoch();
    Invalidate();
    const auto writes = bus.Writes().size();
    EXPECT_EQ(Session().Produce(epoch, provider, 0).error(), kIOReturnOffline);
    EXPECT_EQ(Session().Receive(epoch, RxPacket()).error(), kIOReturnOffline);
    protocol->UpdateRuntimeContext(*registry.CurrentRoute(rom.bib.guid), {});
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnOffline);
    EXPECT_EQ(bus.Writes().size(), writes);
    protocol.reset();
    MakeProtocol();
    Start();
    ASSERT_TRUE(Session().Produce(Session().Epoch(), provider, 0));
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
}

TEST_F(Digi003HostSession, CancelAndAdmissionCloseRejectCallbacksBeforeBorrowedMemoryIsReleased) {
    Start();
    const auto epoch = Session().Epoch();
    cancel.store(true);
    EXPECT_EQ(Session().Receive(epoch, RxPacket()).error(), kIOReturnOffline);
    EXPECT_EQ(Session().Produce(epoch, provider, 0).error(), kIOReturnOffline);
    cancel.store(false);
    Session().CloseAdmission();
    EXPECT_EQ(Session().Receive(epoch, RxPacket()).error(), kIOReturnOffline);
    EXPECT_EQ(protocol->Shutdown(), kIOReturnSuccess);
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
}

TEST_F(Digi003HostSession, InvalidBindingRatesAndExternalClockNeverStartStreaming) {
    auto bad = binding;
    bad.memory.inputChannels = 17;
    EXPECT_EQ(Session().BindHost(bad), kIOReturnBadArgument);
    EXPECT_FALSE(Session().Configure({}, {.sampleRateHz = 48000}));
    ASSERT_EQ(Session().BindHost(binding), kIOReturnSuccess);
    EXPECT_FALSE(Session().Configure({}, {.sampleRateHz = 96000}));
    bus.values[Reg::ClockSource] = 1;
    EXPECT_EQ(Session().Configure({}, {.sampleRateHz = 48000}).error(), kIOReturnUnsupported);
    EXPECT_EQ(Session().Epoch(), 0U);
    EXPECT_EQ(provider.acquireCalls, 0U);
}

TEST_F(Digi003HostSession, ReadinessWaitIsBoundedAndCanObserveConcurrentPacketCallbacks) {
    Start();
    const auto epoch = Session().Epoch();
    EXPECT_EQ(Session().AwaitPacketReadiness(2), kIOReturnTimeout);
    std::thread callbacks([&] {
        ASSERT_TRUE(Session().Produce(epoch, provider, 0));
        ASSERT_EQ(Session().ObserveTransmitCompletion(epoch, 1), kIOReturnSuccess);
        ASSERT_TRUE(Session().Receive(epoch, RxPacket()));
    });
    EXPECT_EQ(Session().AwaitPacketReadiness(500), kIOReturnSuccess);
    callbacks.join();
    EXPECT_TRUE(Session().Confirm());
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
}

TEST_F(Digi003HostSession, ConfirmationClockFailureDefersDeviceStopUntilHostHasQuiesced) {
    Start();
    const auto epoch = Session().Epoch();
    ASSERT_TRUE(Session().Produce(epoch, provider, 0));
    ASSERT_EQ(Session().ObserveTransmitCompletion(epoch, 1), kIOReturnSuccess);
    ASSERT_TRUE(Session().Receive(epoch, RxPacket()));
    bus.values[Reg::LocalRate] = 0;
    const auto writes = bus.Writes().size();
    EXPECT_EQ(Session().Confirm().error(), kIOReturnNotReady);
    EXPECT_EQ(bus.Writes().size(), writes);
    EXPECT_EQ(Session().Produce(epoch, provider, 1).error(), kIOReturnOffline);
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
    EXPECT_GT(bus.Writes().size(), writes);
}

TEST_F(Digi003HostSession, FailedFamilyStageClosesHostAdmissionAndFailedCleanupBlocksRestart) {
    ASSERT_EQ(Session().BindHost(binding), kIOReturnSuccess);
    ASSERT_TRUE(Session().Configure({}, {.sampleRateHz = 48000}));
    const auto epoch = Session().Epoch();
    bus.failAt = bus.ops.size();
    EXPECT_FALSE(Session().AssignChannels({.deviceToHostIsoChannel = 17, .hostToDeviceIsoChannel = 5}));
    EXPECT_EQ(Session().Produce(epoch, provider, 0).error(), kIOReturnOffline);
    ASSERT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
    bus.failAt.reset();
    Start();
    bus.failAt = bus.ops.size();
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnError);
    ASSERT_EQ(Session().BindHost(binding), kIOReturnSuccess);
    EXPECT_FALSE(Session().Configure({}, {.sampleRateHz = 48000}));
    EXPECT_EQ(provider.acquireCalls, 0U);
    bus.failAt.reset();
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
}

TEST_F(Digi003HostSession, ShutdownPermanentlyRetiresProtocolWithoutBusWrites) {
    Start();
    const auto writes = bus.Writes().size();
    EXPECT_EQ(protocol->Shutdown(), kIOReturnSuccess);
    EXPECT_EQ(bus.Writes().size(), writes);
    EXPECT_EQ(protocol->Initialize(), kIOReturnOffline);
    protocol->EnsureRuntimeStreamGeometry([](IOReturn status) { EXPECT_EQ(status, kIOReturnOffline); });
    EXPECT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
    EXPECT_EQ(Session().BindHost(binding), kIOReturnNotReady);
}

TEST_F(Digi003HostSession, PreSessionGeometryCannotResurfaceAfterRateChangeAndStop) {
    bus.values[Reg::LocalRate] = 0;
    protocol->EnsureRuntimeStreamGeometry([](IOReturn status) { EXPECT_EQ(status, kIOReturnSuccess); });
    Audio::AudioStreamRuntimeCaps caps;
    ASSERT_TRUE(protocol->GetRuntimeAudioStreamCaps(caps));
    EXPECT_EQ(caps.sampleRateHz, 44100U);
    Start(48000);
    ASSERT_TRUE(protocol->GetRuntimeAudioStreamCaps(caps));
    EXPECT_EQ(caps.sampleRateHz, 48000U);
    ASSERT_EQ(protocol->StopDuplex(), kIOReturnSuccess);
    EXPECT_FALSE(protocol->GetRuntimeAudioStreamCaps(caps));
    protocol->EnsureRuntimeStreamGeometry([](IOReturn status) { EXPECT_EQ(status, kIOReturnSuccess); });
    ASSERT_TRUE(protocol->GetRuntimeAudioStreamCaps(caps));
    EXPECT_EQ(caps.sampleRateHz, 48000U);
}

TEST(Digi003Handoff, FullOutOfOrderAndPartialWritesNeverOverwriteUnconsumedSamples) {
    Digi::Digi003PlaybackFifo fifo;
    fifo.Reset(1000);
    std::vector<float> source(1024 * 18, 0.5f);
    ASSERT_TRUE(fifo.Submit({source.data(), 1000, 1024, 0, 18}));
    EXPECT_EQ(fifo.Submit({source.data(), 2024, 1, 0, 18}).error(), Digi::PlaybackHandoffError::Full);
    EXPECT_EQ(fifo.Submit({source.data(), 0, 1, 0, 18}).error(), Digi::PlaybackHandoffError::OutOfOrder);
    std::array<float, 6 * 18> output{};
    ASSERT_TRUE(fifo.Peek(1000, output));
    EXPECT_TRUE(std::all_of(output.begin(), output.end(), [](auto value) { return value == 0.5f; }));
    fifo.Release(6);
    ASSERT_TRUE(fifo.Submit({source.data(), 2024, 6, 0, 18}));
    EXPECT_EQ(fifo.Peek(1000, output).error(), Digi::PlaybackHandoffError::OutOfOrder);
}

TEST(Digi003Handoff, RingViewsMissingChannelsAndInvalidSizesHaveExplicitBehavior) {
    Digi::Digi003PlaybackFifo fifo;
    fifo.Reset(7);
    std::array<float, 8> source{0.25f, 0, 0, 0, 0, 0, 0, 1};
    EXPECT_FALSE(fifo.Submit({source.data(), 7, 9, 8, 1}));
    EXPECT_FALSE(fifo.Submit({nullptr, 7, 1, 0, 1}));
    ASSERT_TRUE(fifo.Submit({source.data(), 7, 2, 8, 1}));
    std::array<float, 36> output{};
    ASSERT_TRUE(fifo.Peek(7, output));
    EXPECT_FLOAT_EQ(output[0], 1);
    EXPECT_FLOAT_EQ(output[18], 0.25f);
    EXPECT_FLOAT_EQ(output[1], 0);
    EXPECT_FALSE(fifo.Peek(7, std::span(output).first(1)));
    fifo.Reset(UINT64_MAX);
    EXPECT_EQ(fifo.Submit({source.data(), UINT64_MAX, 1, 0, 1}).error(),
              Digi::PlaybackHandoffError::Overflow);
}

TEST(Digi003Handoff, ConcurrentWriterAndConsumerKeepOwnershipAcrossRepeatedRingWraps) {
    Digi::Digi003PlaybackFifo fifo;
    std::atomic<bool> failed{false};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    std::thread writer([&] {
        std::array<float, 18> frame{};
        for (uint32_t index = 0; index < 20000; ++index) {
            frame.fill(static_cast<float>(index));
            const Amdtp::HostAudioBufferView view{frame.data(), index, 1, 0, 18};
            while (true) {
                const auto result = fifo.Submit(view);
                if (result) break;
                if (result.error() != Digi::PlaybackHandoffError::Full ||
                    failed.load() || std::chrono::steady_clock::now() >= deadline) {
                    failed.store(true);
                    return;
                }
                std::this_thread::yield();
            }
        }
    });
    for (uint32_t index = 0; index < 20000 && !failed.load(); ++index) {
        std::array<float, 18> frame{};
        while (true) {
            const auto result = fifo.Peek(index, frame);
            if (result) break;
            if (result.error() != Digi::PlaybackHandoffError::Empty ||
                failed.load() || std::chrono::steady_clock::now() >= deadline) {
                failed.store(true);
                break;
            }
            std::this_thread::yield();
        }
        if (failed.load()) break;
        for (const auto sample : frame) if (sample != static_cast<float>(index)) failed.store(true);
        fifo.Release(1);
    }
    writer.join();
    EXPECT_FALSE(failed.load());
}

TEST(Digi003Handoff, TimelineGapsAndOverlapsPreserveOwnedFramesAcrossRingWrap) {
    Digi::Digi003PlaybackQueue<8> fifo;
    ASSERT_TRUE(fifo.Configure(10));
    fifo.Reset(7);
    std::array<float, 8> ring{};
    ring[7] = 0.25f;
    ring[0] = 0.5f;
    ASSERT_TRUE(fifo.SubmitTimeline({ring.data(), 7, 2, 8, 1}));
    ring[3] = 0.75f;
    ring[4] = 1.0f;
    ASSERT_TRUE(fifo.SubmitTimeline({ring.data(), 11, 2, 8, 1}));
    std::array<float, 6 * 10> output{};
    ASSERT_TRUE(fifo.Peek(7, output));
    const std::array<float, 6> expected{0.25f, 0.5f, 0, 0, 0.75f, 1};
    for (size_t frame = 0; frame < expected.size(); ++frame) {
        EXPECT_EQ(output[frame * 10], expected[frame]);
        for (size_t channel = 1; channel < 10; ++channel) EXPECT_EQ(output[frame * 10 + channel], 0);
    }
    fifo.Release(6);
    const std::array<float, 4> overlap{-1, -1, 0.125f, 0.25f};
    ASSERT_TRUE(fifo.SubmitTimeline({overlap.data(), 11, 4, 0, 1}));
    std::array<float, 2 * 10> tail{};
    ASSERT_TRUE(fifo.Peek(13, tail));
    EXPECT_EQ(tail[0], 0.125f);
    EXPECT_EQ(tail[10], 0.25f);
}

TEST(Digi003Handoff, GapRecoveryCopiesFreshHalRingFramesWhenBothEdgesJoin) {
    Digi::Digi003PlaybackQueue<64> fifo;
    ASSERT_TRUE(fifo.Configure(10));
    fifo.SetGapRecovery(true);
    std::array<float, 16> ring{};
    for (size_t i = 0; i < ring.size(); ++i) ring[i] = 0.01f * static_cast<float>(i);
    ASSERT_TRUE(fifo.SubmitTimeline({ring.data(), 0, 4, 16, 1}));
    // A short WriteEnd that starts ahead, as CoreAudio issues once per
    // LCM(client, device) frames for a non-dividing client buffer.
    ASSERT_TRUE(fifo.SubmitTimeline({ring.data(), 7, 2, 16, 1}));
    std::array<float, 9 * 10> output{};
    ASSERT_TRUE(fifo.Peek(0, output));
    for (size_t frame = 0; frame < 9; ++frame) EXPECT_FLOAT_EQ(output[frame * 10], 0.01f * frame);
    EXPECT_EQ(fifo.GapsRecovered(), 1U);
    EXPECT_EQ(fifo.GapsFaded(), 0U);
}

TEST(Digi003Handoff, GapRecoveryFadesInsteadOfCopyingStaleHalRingFrames) {
    Digi::Digi003PlaybackQueue<64> fifo;
    ASSERT_TRUE(fifo.Configure(10));
    fifo.SetGapRecovery(true);
    std::array<float, 16> ring{};
    for (size_t i = 0; i < 4; ++i) ring[i] = 0.5f;
    for (size_t i = 4; i < 7; ++i) ring[i] = -0.9f;
    ring[7] = ring[8] = 0.5f;
    ASSERT_TRUE(fifo.SubmitTimeline({ring.data(), 0, 4, 16, 1}));
    ASSERT_TRUE(fifo.SubmitTimeline({ring.data(), 7, 2, 16, 1}));
    std::array<float, 9 * 10> output{};
    ASSERT_TRUE(fifo.Peek(0, output));
    const std::array<float, 9> expected{0.5f, 0.5f, 0.5f, 0.5f, 0.375f, 0.25f, 0.125f,
                                        0.5f / 33.0f, 1.0f / 33.0f};
    for (size_t frame = 0; frame < expected.size(); ++frame) {
        EXPECT_NEAR(output[frame * 10], expected[frame], 1e-6f) << frame;
    }
    EXPECT_EQ(fifo.GapsRecovered(), 0U);
    EXPECT_EQ(fifo.GapsFaded(), 1U);
}

TEST(Digi003Handoff, DuplicateAndPartialOverlapNeverReplacePublishedAudio) {
    Digi::Digi003PlaybackQueue<8> fifo;
    const std::array<float, 4> initial{1, 2, 3, 4};
    const std::array<float, 4> overlap{-1, -2, 5, 6};
    ASSERT_TRUE(fifo.SubmitTimeline({initial.data(), 0, 4, 0, 1}));
    ASSERT_TRUE(fifo.SubmitTimeline({overlap.data(), 0, 4, 0, 1}));
    ASSERT_TRUE(fifo.SubmitTimeline({overlap.data(), 2, 4, 0, 1}));
    std::array<float, 6 * 18> output{};
    ASSERT_TRUE(fifo.Peek(0, output));
    for (size_t frame = 0; frame < 6; ++frame) EXPECT_EQ(output[frame * 18], frame + 1);
}

TEST(Digi003Handoff, RejectedTimelineGapAndInvalidInputLeaveSamplesAndCursorsUntouched) {
    Digi::Digi003PlaybackQueue<8> fifo;
    const std::array<float, 4> initial{1, 2, 3, 4};
    ASSERT_TRUE(fifo.SubmitTimeline({initial.data(), 0, 4, 0, 1}));
    EXPECT_EQ(fifo.SubmitTimeline({initial.data(), 7, 2, 0, 1}).error(),
              Digi::PlaybackHandoffError::Full);
    EXPECT_EQ(fifo.SubmitTimeline({initial.data(), 1000000, 1, 0, 1}).error(),
              Digi::PlaybackHandoffError::Full);
    EXPECT_EQ(fifo.SubmitTimeline({nullptr, 0, 4, 0, 1}).error(),
              Digi::PlaybackHandoffError::InvalidView);
    EXPECT_EQ(fifo.SubmitTimeline({initial.data(), UINT64_MAX, 1, 0, 1}).error(),
              Digi::PlaybackHandoffError::Overflow);
    std::array<float, 4 * 18> output{};
    ASSERT_TRUE(fifo.Peek(0, output));
    for (size_t frame = 0; frame < 4; ++frame) EXPECT_EQ(output[frame * 18], initial[frame]);
    fifo.Release(4);
    ASSERT_TRUE(fifo.SubmitTimeline({initial.data(), 7, 2, 0, 1}));
    std::array<float, 5 * 18> next{};
    ASSERT_TRUE(fifo.Peek(4, next));
    for (size_t frame = 0; frame < 3; ++frame) EXPECT_EQ(next[frame * 18], 0);
    EXPECT_EQ(next[3 * 18], 1);
    EXPECT_EQ(next[4 * 18], 2);
}

TEST(Digi003Handoff, ConcurrentTimelineGapsKeepOwnershipAcrossRepeatedWraps) {
    Digi::Digi003PlaybackQueue<64> fifo;
    std::atomic<bool> failed{false};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    std::thread writer([&] {
        for (uint32_t index = 0; index < 20000 && !failed.load(); ++index) {
            const float sample = static_cast<float>(index + 1);
            for (;;) {
                const auto result = fifo.SubmitTimeline({&sample, index * 2U + 1, 1, 0, 1});
                if (result) break;
                if (result.error() != Digi::PlaybackHandoffError::Full ||
                    failed.load() || std::chrono::steady_clock::now() >= deadline) {
                    failed.store(true);
                    return;
                }
                std::this_thread::yield();
            }
        }
    });
    for (uint32_t index = 0; index < 20000 && !failed.load(); ++index) {
        std::array<float, 2 * 18> output{};
        for (;;) {
            const auto result = fifo.Peek(index * 2U, output);
            if (result) break;
            if (result.error() != Digi::PlaybackHandoffError::Empty ||
                failed.load() || std::chrono::steady_clock::now() >= deadline) {
                failed.store(true);
                break;
            }
            std::this_thread::yield();
        }
        if (failed.load()) break;
        if (output[0] != 0 || output[18] != static_cast<float>(index + 1)) failed.store(true);
        fifo.Release(2);
    }
    writer.join();
    EXPECT_FALSE(failed.load());
}

} // namespace
