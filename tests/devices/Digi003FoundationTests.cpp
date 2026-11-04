// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 ASFireWire Project

#include "Audio/Protocols/Digi003/Digi003Registers.hpp"
#include "Audio/Protocols/Digi003/Digi003BuildPolicy.hpp"
#include "Audio/DriverKit/Config/Digi003/Digi003Profile.hpp"
#include "Audio/DriverKit/Config/ProfileTimingGeometry.hpp"
#include "Audio/Protocols/DeviceProtocolChoice.hpp"
#include "Audio/Protocols/SelectProbeBootstrap.hpp"
#include "Audio/Wire/Digi003/Digi003CaptureCodec.hpp"
#include "ConfigROM/ConfigROMParser.hpp"
#include "DeviceProfiles/Audio/AudioDeviceCatalog.hpp"
#include "DeviceProfiles/Audio/ResolvedDevicePolicy.hpp"
#include "Discovery/DeviceRegistry.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <span>
#include <vector>

namespace {

namespace Digi = ASFW::Audio::Digi003;
namespace Catalog = ASFW::DeviceProfiles::Audio;
namespace Discovery = ASFW::Discovery;
using Parser = Discovery::ConfigROMParser;

// Complete ROM Explorer capture, 2026-10-21; numeric BE quadlets, not host memory.
constexpr std::array<uint32_t, 26> kCapturedRom{
    0x04046741, 0x31333934, 0x60647002, 0x00a07e00,
    0x00aa0000, 0x00058a39, 0x0c0043a0, 0x04000001,
    0x0300a07e, 0x81000007, 0xd1000001, 0x0004284d,
    0x120000aa, 0x13000001, 0x17000001, 0x81000007,
    0x00055913, 0x000050f2, 0x80000000, 0x44696769,
    0x64657369, 0x676e0000, 0x0003f14e, 0x00000000,
    0x00000000, 0x20303033,
};

[[nodiscard]] auto WireRom() {
    auto words = kCapturedRom;
    for (auto& word : words) word = OSSwapHostToBigInt32(word);
    return words;
}

[[nodiscard]] Discovery::ConfigROM ParsedRom() {
    const auto wire = WireRom();
    const std::span<const uint32_t> bytes{wire};
    Discovery::ConfigROM rom{};
    rom.bib = Parser::ParseBIB(bytes).value().bib;
    rom.rawQuadlets.assign(wire.begin(), wire.end());
    rom.gen = Discovery::Generation{1};
    rom.nodeId = 0;
    const uint32_t root = rom.bib.busInfoLength + 1U;
    rom.rootDirMinimal = Parser::ParseRootDirectory(bytes.subspan(root), 64).value();
    for (const auto& entry : rom.rootDirMinimal) {
        if (entry.key != Discovery::CfgKey::Unit_Directory) continue;
        Discovery::UnitDirectory unit{};
        unit.offsetQuadlets = entry.leafOffsetQuadlets;
        const uint32_t absolute = root + unit.offsetQuadlets;
        const auto entries = Parser::ParseDirectory(bytes.subspan(absolute), 64).value();
        for (const auto& field : entries) {
            if (field.keyType == 0) {
                switch (static_cast<Discovery::CfgKey>(field.keyId)) {
                    case Discovery::CfgKey::Unit_Spec_Id: unit.unitSpecId = field.value; break;
                    case Discovery::CfgKey::Unit_Sw_Version: unit.unitSwVersion = field.value; break;
                    case Discovery::CfgKey::ModelId: unit.modelId = field.value; break;
                    default: break;
                }
            } else if (field.keyId == 1 && field.keyType == 2) {
                unit.modelName = Parser::ParseTextDescriptorLeaf(
                    bytes, absolute + field.targetRel).value();
            }
        }
        rom.unitDirectories.push_back(unit);
    }
    return rom;
}

[[nodiscard]] Discovery::DeviceRecord CapturedDevice() {
    Discovery::DeviceRegistry registry;
    return registry.UpsertFromROM(ParsedRom(), Discovery::LinkPolicy{});
}

TEST(Digi003Identity, CapturedRomParsesWithoutInventingARootModel) {
    const auto wire = WireRom();
    const auto bib = Parser::ParseBIB(wire);
    ASSERT_TRUE(bib);
    EXPECT_EQ(bib->crcStatus, Parser::CRCStatus::Ok);
    EXPECT_EQ(bib->bib.guid, 0x00a07e0000aa0000ULL);
    const auto device = CapturedDevice();
    EXPECT_EQ(device.identity.rootVendorId, 0x00a07eU);
    EXPECT_FALSE(device.identity.rootModelId);
    ASSERT_EQ(device.identity.units.size(), 1U);
    const auto& unit = device.identity.units.front();
    EXPECT_EQ(unit.unitDirectoryOffset, 6U);
    EXPECT_EQ(unit.specifierId, 0x0000aaU);
    EXPECT_EQ(unit.version, 1U);
    EXPECT_EQ(unit.modelId, 1U);
    ASSERT_TRUE(unit.modelName);
    EXPECT_EQ(*unit.modelName, " 003");
}

TEST(Digi003Identity, RecognitionFollowsExplicitBuildPolicyAndAlwaysBlocksAvc) {
    const auto device = CapturedDevice();
    ASSERT_NE(device.audioPolicy, nullptr);
    const auto& plan = device.audioPolicy->plan;
    ASSERT_EQ(plan.candidates.size(), 1U);
    EXPECT_EQ(plan.candidates.front(), Catalog::DeviceDefinitionId::Digi003Console);
    EXPECT_EQ(device.avcCommandFilter, Discovery::AvcCommandFilterId::BlockAll);
    if constexpr (Digi::kProductionWiringEnabled) {
        EXPECT_EQ(plan.support, Catalog::SupportDisposition::Supported);
        EXPECT_EQ(plan.family, Catalog::AudioFamilyProviderId::Digi003);
        EXPECT_EQ(plan.profileBuilder, Catalog::ProfileBuilderId::Digi003);
        EXPECT_EQ(plan.protocolImplementation, Catalog::ProtocolImplementationId::Digi003);
        EXPECT_EQ(plan.probePolicy, Catalog::ProbePolicyId::Digi003Register);
        EXPECT_TRUE(device.isAudioCandidate);
        EXPECT_TRUE(ASFW::Audio::ChooseDeviceProtocol(plan));
        EXPECT_EQ(ASFW::Audio::ChooseAudioBackend(plan), ASFW::Audio::AudioBackendKind::Digi003);
        EXPECT_EQ(ASFW::Audio::SelectProbeBootstrap(plan), ASFW::Audio::ProbeBootstrap::Digi003Register);
        EXPECT_TRUE(Catalog::AudioDeviceCatalog::Validate().empty());
        return;
    }
    EXPECT_EQ(plan.support, Catalog::SupportDisposition::RecognizedUnsupported);
    EXPECT_EQ(plan.family, Catalog::AudioFamilyProviderId::None);
    EXPECT_EQ(plan.probePolicy, Catalog::ProbePolicyId::NoAutomaticTraffic);
    EXPECT_EQ(plan.profileBuilder, Catalog::ProfileBuilderId::None);
    EXPECT_EQ(plan.protocolImplementation, Catalog::ProtocolImplementationId::None);
    EXPECT_EQ(device.modelName, "003");
    EXPECT_FALSE(device.isAudioCandidate);
    EXPECT_EQ(device.avcCommandFilter, Discovery::AvcCommandFilterId::BlockAll);
    EXPECT_FALSE(Catalog::AllowsAudioRuntime(plan.support));
    EXPECT_FALSE(ASFW::Audio::ChooseDeviceProtocol(plan));
    EXPECT_FALSE(ASFW::Audio::ChooseAudioBackend(plan));
    EXPECT_EQ(ASFW::Audio::SelectProbeBootstrap(plan), ASFW::Audio::ProbeBootstrap::Unsupported);
}

TEST(Digi003Identity, ExplicitProfileHasNoGenericFallbackOrInventedMidiPorts) {
    ASFW::Isoch::Audio::Digi003Profile profile;
    EXPECT_EQ(profile.TxWireFormat(), ASFW::Encoding::AudioWireFormat::kDigi003);
    EXPECT_EQ(profile.RxWireFormat(), ASFW::Encoding::AudioWireFormat::kDigi003);
    EXPECT_EQ(profile.TxChannelCount(), 18U);
    EXPECT_EQ(profile.RxChannelCount(), 18U);
    EXPECT_EQ(profile.TxMidiPorts(), 0U);
    EXPECT_EQ(profile.RxMidiPorts(), 0U);
    EXPECT_FALSE(profile.RetainsWireAcrossStopIO());
    for (const auto rate : {44100U, 48000U}) {
        const auto timing = ASFW::Audio::DriverKit::ResolveProfileTimingGeometry(profile, rate, 0);
        ASSERT_TRUE(timing);
        EXPECT_LT(timing->outputSafetyOffsetFrames, timing->frameRingFrames);
        EXPECT_GE(timing->outputSafetyOffsetFrames,
            ASFW::IsochTransport::AudioTimingGeometry::kTxSharedSlotPackets * 6U);
        EXPECT_EQ(timing->outputLatencyFrames, 0U);
        EXPECT_EQ(timing->inputLatencyFrames, 0U);
    }
}

TEST(Digi003Identity, EveryUnitConstraintIsRequiredAndMustComeFromTheSameUnit) {
    const auto original = CapturedDevice().identity;
    for (int field = 0; field < 5; ++field) {
        auto evidence = original;
        switch (field) {
            case 0: evidence.rootVendorId.reset(); break;
            case 1: evidence.units[0].specifierId.reset(); break;
            case 2: evidence.units[0].version.reset(); break;
            case 3: evidence.units[0].modelId.reset(); break;
            case 4: evidence.units[0].modelName.reset(); break;
        }
        const auto plan = Catalog::AudioDeviceCatalog::Resolve(evidence);
        ASSERT_FALSE(plan) << field;
        EXPECT_EQ(plan.error(), Catalog::CatalogResolutionError::NoMatch);
    }
    auto split = original;
    split.units.push_back(split.units.front());
    split.units[1].unitDirectoryOffset = 20;
    split.units[0].modelId.reset();
    split.units[1].specifierId.reset();
    EXPECT_FALSE(Catalog::AudioDeviceCatalog::Resolve(split));
}

TEST(Digi003Identity, DoesNotClaimARackMboxOrDifferentProtocolVersion) {
    const auto original = CapturedDevice().identity;
    for (uint32_t model : {0U, 2U, 4U}) {
        auto evidence = original;
        evidence.units[0].modelId = model;
        EXPECT_FALSE(Catalog::AudioDeviceCatalog::Resolve(evidence)) << model;
    }
    auto differentVersion = original;
    differentVersion.units[0].version = 2U;
    EXPECT_FALSE(Catalog::AudioDeviceCatalog::Resolve(differentVersion));
    auto digi002 = original;
    digi002.units[0].modelName = " 002";
    EXPECT_FALSE(Catalog::AudioDeviceCatalog::Resolve(digi002));

    auto mbox = original;
    mbox.rootModelId = 4U;
    mbox.units[0].modelId = 4U;
    mbox.units[0].specifierId = 0x00a07eU;
    const auto plan = Catalog::AudioDeviceCatalog::Resolve(mbox);
    ASSERT_TRUE(plan);
    EXPECT_EQ(plan->profileBuilder, Catalog::ProfileBuilderId::AvidMboxPro);
    EXPECT_EQ(plan->support, Catalog::SupportDisposition::Supported);
}

TEST(Digi003Identity, RecognitionDoesNotDependOnTheCapturedSerialNumber) {
    auto evidence = CapturedDevice().identity;
    evidence.observedGuid = 0x00a07e0000123456ULL;
    const auto plan = Catalog::AudioDeviceCatalog::Resolve(evidence);
    ASSERT_TRUE(plan);
    ASSERT_EQ(plan->candidates.size(), 1U);
    EXPECT_EQ(plan->candidates.front(), Catalog::DeviceDefinitionId::Digi003Console);
}

TEST(Digi003Registers, RateCodesAndGeometryAreExplicit) {
    constexpr std::array<uint32_t, 4> rates{44100, 48000, 88200, 96000};
    constexpr std::array<uint32_t, 4> channels{18, 18, 10, 10};
    for (uint32_t code = 0; code < rates.size(); ++code) {
        EXPECT_EQ(Digi::DecodeRate(code).value(), rates[code]);
        EXPECT_EQ(Digi::DecodeRate(0xa000U | code).value(), rates[code]);
        EXPECT_EQ(Digi::EncodeRate(rates[code]).value(), code);
        EXPECT_EQ(Digi::PcmChannels(rates[code]).value(), channels[code]);
    }
    for (uint32_t code = 4; code < 16; ++code) {
        EXPECT_EQ(Digi::DecodeRate(code), std::unexpected(Digi::ValueError::UnsupportedRate));
    }
    for (uint32_t rate : {0U, 32000U, 192000U}) {
        EXPECT_EQ(Digi::EncodeRate(rate), std::unexpected(Digi::ValueError::UnsupportedRate));
        EXPECT_EQ(Digi::PcmChannels(rate),
                  std::unexpected(Digi::CaptureDecodeError::UnsupportedRate));
    }
}

TEST(Digi003Registers, ClockCodesAndChannelDirectionsAreNotInterchanged) {
    EXPECT_EQ(Digi::DecodeClockSource(0).value(), Digi::ClockSource::Internal);
    EXPECT_EQ(Digi::DecodeClockSource(1).value(), Digi::ClockSource::Spdif);
    EXPECT_EQ(Digi::DecodeClockSource(2).value(), Digi::ClockSource::Adat);
    EXPECT_EQ(Digi::DecodeClockSource(0x1003).value(), Digi::ClockSource::WordClock);
    for (uint32_t code = 4; code < 16; ++code) {
        EXPECT_EQ(Digi::DecodeClockSource(code),
                  std::unexpected(Digi::ValueError::InvalidClockSource));
    }
    EXPECT_EQ(Digi::EncodeIsochChannels(5, 17).value(), 0x00110005U);
    EXPECT_EQ(Digi::EncodeIsochChannels(0, 63).value(), 0x003f0000U);
    EXPECT_EQ(Digi::EncodeIsochChannels(63, 0).value(), 0x0000003fU);
    EXPECT_EQ(Digi::EncodeIsochChannels(64, 0),
              std::unexpected(Digi::ValueError::InvalidIsochChannel));
    EXPECT_EQ(Digi::EncodeIsochChannels(0, 64),
              std::unexpected(Digi::ValueError::InvalidIsochChannel));
    EXPECT_EQ(Digi::EncodeIsochChannels(0xffffffffU, 0),
              std::unexpected(Digi::ValueError::InvalidIsochChannel));
    EXPECT_EQ(Digi::Address(Digi::Register::IsochChannels), 0xffffe0000100ULL);
    EXPECT_EQ(Digi::Address(Digi::Register::ClockSource), 0xffffe0000118ULL);
}

TEST(Digi003CaptureCodec, SkipsMidiAndDecodesSigned24BitSamplesInWireOrder) {
    for (uint32_t rate : {44100U, 48000U, 88200U, 96000U}) {
        const auto channels = Digi::PcmChannels(rate).value();
        std::vector<uint32_t> frame(channels + 1U, OSSwapHostToBigInt32(0x40000000U));
        frame[0] = OSSwapHostToBigInt32(0x809001e2U);
        frame[1] = OSSwapHostToBigInt32(0x407fffffU);
        frame[2] = OSSwapHostToBigInt32(0x40800000U);
        frame[3] = OSSwapHostToBigInt32(0x40ffffffU);
        frame[4] = OSSwapHostToBigInt32(0x40000001U);
        frame[5] = OSSwapHostToBigInt32(0xa5123456U);
        std::vector<int32_t> samples(channels, 123);
        ASSERT_TRUE(Digi::DecodeCaptureFrame(rate, frame, samples));
        EXPECT_EQ(samples[0], 8388607);
        EXPECT_EQ(samples[1], -8388608);
        EXPECT_EQ(samples[2], -1);
        EXPECT_EQ(samples[3], 1);
        EXPECT_EQ(samples[4], 0x123456);
        EXPECT_TRUE(std::all_of(samples.begin() + 5, samples.end(),
                               [](int32_t sample) { return sample == 0; }));
    }
}

TEST(Digi003CaptureCodec, InvalidGeometryNeverPartiallyWritesOutput) {
    const std::vector<uint32_t> frame(19, OSSwapHostToBigInt32(0x40000000U));
    std::vector<int32_t> samples(18, 123);
    EXPECT_EQ(Digi::DecodeCaptureFrame(32000, frame, samples),
              std::unexpected(Digi::CaptureDecodeError::UnsupportedRate));
    EXPECT_EQ(Digi::DecodeCaptureFrame(48000, std::span(frame).first(18), samples),
              std::unexpected(Digi::CaptureDecodeError::InvalidFrameSize));
    EXPECT_EQ(Digi::DecodeCaptureFrame(48000, frame, std::span(samples).first(17)),
              std::unexpected(Digi::CaptureDecodeError::InvalidOutputSize));
    EXPECT_EQ(Digi::DecodeCaptureFrame(96000, frame, samples),
              std::unexpected(Digi::CaptureDecodeError::InvalidFrameSize));
    EXPECT_EQ(Digi::DecodeCaptureFrame(48000, {}, samples),
              std::unexpected(Digi::CaptureDecodeError::InvalidFrameSize));
    const std::vector<uint32_t> oversizedFrame(20);
    EXPECT_EQ(Digi::DecodeCaptureFrame(48000, oversizedFrame, samples),
              std::unexpected(Digi::CaptureDecodeError::InvalidFrameSize));
    std::vector<int32_t> oversizedOutput(19, 456);
    EXPECT_EQ(Digi::DecodeCaptureFrame(48000, frame, oversizedOutput),
              std::unexpected(Digi::CaptureDecodeError::InvalidOutputSize));
    EXPECT_TRUE(std::all_of(oversizedOutput.begin(), oversizedOutput.end(),
                           [](int32_t sample) { return sample == 456; }));
    EXPECT_TRUE(std::all_of(samples.begin(), samples.end(),
                           [](int32_t sample) { return sample == 123; }));
}

} // namespace
