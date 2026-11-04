// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "../AudioStreamProfile.hpp"
#include "../../../../Shared/Isoch/AudioTimingGeometry.hpp"

namespace ASFW::Isoch::Audio {
class Digi003Profile final : public IAudioStreamProfile {
public:
    const char* Name() const noexcept override { return "Digidesign 003 (experimental)"; }
    Encoding::AudioWireFormat TxWireFormat() const noexcept override { return Encoding::AudioWireFormat::kDigi003; }
    Encoding::AudioWireFormat RxWireFormat() const noexcept override { return Encoding::AudioWireFormat::kDigi003; }
    bool BuildDefaultTxStreamConfig(AudioStreamConfig& out) const noexcept override {
        out = {};
        out.sampleRate = 48000;
        out.streamMode = Encoding::StreamMode::kNonBlocking;
        out.pcmChannels = 18;
        out.dbs = 19;
        out.midiSlots = 1;
        out.framesPerDataPacket = 6;
        out.fmt = 0x10;
        out.fdf = 2;
        return true;
    }
    bool BuildDefaultRxStreamConfig(AudioStreamConfig& out) const noexcept override {
        return BuildDefaultTxStreamConfig(out);
    }
    uint32_t TxMidiPorts() const noexcept override { return 0; }
    uint32_t RxMidiPorts() const noexcept override { return 0; }
    std::vector<uint32_t> SupportedSampleRates() const override { return {44100, 48000, 88200, 96000}; }
    // Scheduling bounds, not a measured converter delay. Immutable packets
    // must be encoded before the producer's entire initial shared-ring lap.
    uint32_t TxSafetyOffsetFrames(double rate) const noexcept override {
        return IsochTransport::AudioTimingGeometry::kTxPreparationLeadPackets * (rate > 48000 ? 12U : 6U) +
            IsochTransport::AudioTimingGeometry::kMaxClientIoFrames;
    }
    uint32_t RxSafetyOffsetFrames(double rate) const noexcept override {
        return IsochTransport::AudioTimingGeometry::kRxPacketsPerGroup * (rate > 48000 ? 12U : 6U);
    }
    uint32_t TxReportedLatencyFrames(double) const noexcept override { return 0; }
    uint32_t RxReportedLatencyFrames(double) const noexcept override { return 0; }
};
}
