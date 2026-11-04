// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "FamilyAdapter.hpp"
#include "../Protocols/IDeviceProtocol.hpp"
#include "../Protocols/Digi003/Digi003BuildPolicy.hpp"
#include "../Protocols/Digi003/Digi003StreamGeometry.hpp"
#include "../Model/RateConfiguration.hpp"

namespace ASFW::Audio::Host {

class Digi003FamilyAdapter final : public FamilyAdapter {
public:
    const char* Name() const noexcept override { return "Digi003"; }
    void Describe(const DescribeInput& in, DescribeDone done) override {
        if (!Digi003::kProductionWiringEnabled || !in.policy || !in.protocol ||
            in.policy->plan.family != DeviceProfiles::Audio::AudioFamilyProviderId::Digi003 ||
            in.policy->plan.profileBuilder != DeviceProfiles::Audio::ProfileBuilderId::Digi003) {
            done(DescribeRefusal{kIOReturnUnsupported, "not-an-enabled-digi003-policy"});
            return;
        }
        in.protocol->EnsureRuntimeStreamGeometry(
            [record = in.record, protocol = in.protocol, done = std::move(done)](IOReturn status) mutable {
                AudioStreamRuntimeCaps caps{};
                if (status != kIOReturnSuccess || !protocol->GetRuntimeAudioStreamCaps(caps)) {
                    done(DescribeRefusal{status == kIOReturnSuccess ? kIOReturnNotReady : status,
                                         "digi003-geometry"});
                    return;
                }
                const auto pcm = Digi003::PcmChannels(caps.sampleRateHz);
                if (!pcm || caps.hostInputPcmChannels != *pcm || caps.hostOutputPcmChannels != *pcm ||
                    caps.deviceToHostAm824Slots != *pcm + 1U || caps.hostToDeviceAm824Slots != *pcm + 1U) {
                    done(DescribeRefusal{kIOReturnUnsupported, "digi003-unqualified-formation"});
                    return;
                }
                Model::ASFWAudioDevice config{};
                config.guid = record.guid;
                config.vendorId = record.vendorId;
                config.modelId = record.modelId;
                config.profileBuilderId = static_cast<uint32_t>(DeviceProfiles::Audio::ProfileBuilderId::Digi003);
                config.deviceName = protocol->GetName();
                config.inputPlugName = "Input";
                config.outputPlugName = "Output";
                config.inputChannelCount = config.outputChannelCount = config.channelCount = *pcm;
                config.sampleRates = {44100, 48000, 88200, 96000};
                config.currentSampleRate = caps.sampleRateHz;
                config.streamMode = Model::StreamMode::kNonBlocking;
                config.rateFormationCandidates = Digi003::SessionFormations();
                config.rateRouteIncarnation = record.deviceIncarnation;
                config.rateRouteEpoch = record.routeEpoch;
                config.rateBusGeneration = record.gen.value;
                config.usesRateFormations = true;
                config.deviceSampleRates = true;
                config.resolvedGeometryRequired = true;
                const auto selected = Model::WithRateFormation(config, caps.sampleRateHz);
                if (!selected) {
                    done(DescribeRefusal{kIOReturnUnsupported, "digi003-invalid-formation"});
                    return;
                }
                done(*selected);
            });
    }
    bool ActsOn(DuplexRestartReason) const noexcept override { return true; }
    FaultVerdict JudgeRuntimeFault(uint64_t, DuplexRestartReason, FaultContext&) override {
        return FaultVerdict::kRestart;
    }
    void SetEventSink(DeviceEventSink*) noexcept override {}
};
}
