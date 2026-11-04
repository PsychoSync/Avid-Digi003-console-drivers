// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 ASFireWire Project
#pragma once

#include "Digi003CaptureCodec.hpp"
#include "../../Ports/IWirePayloadCodec.hpp"
#include "../RawPcm24In32/RawPcm24In32PayloadCodec.hpp"

#include <cstring>

namespace ASFW::Audio::Digi003 {

// Fixed Digi wire order: slot zero is MIDI, followed by all PCM channels.
// Capture needs no DOT transform and imports no GPL playback code.
class Digi003RxPayloadCodec final : public IRxPayloadCodec {
public:
    [[nodiscard]] std::expected<void, CaptureDecodeError> Configure(uint32_t rate) noexcept {
        const auto channels = PcmChannels(rate);
        const auto geometry = Encoding::AmdtpRateGeometryForSampleRate(rate);
        if (!channels || !geometry) return std::unexpected(CaptureDecodeError::UnsupportedRate);
        channels_ = *channels;
        fdf_ = geometry->fdf;
        maximumFrames_ = geometry->sytIntervalFrames;
        return {};
    }

    [[nodiscard]] uint32_t MaximumFramesPerPacket() const noexcept { return maximumFrames_; }
    // Linux amdtp_stream_get_max_payload uses the SYT interval as the receive
    // bound, even for SYT-unaware streams. Includes the 8-byte receive prefix.
    [[nodiscard]] uint32_t MaximumReceivePacketBytes() const noexcept {
        return 16U + maximumFrames_ * (channels_ + 1U) * 4U;
    }

    [[nodiscard]] std::optional<Isoch::CIPHeader> DecodeHeader(
        uint32_t q0BE, uint32_t q1BE) const noexcept override {
        const auto header = IRxPayloadCodec::DecodeHeader(q0BE, q1BE);
        if (!header || channels_ == 0 || header->format != 0x10 ||
            header->sourcePacketHeader || (header->fdf != fdf_ && header->fdf != 0xff) ||
            // No fraction number, padding, SPH, reserved bits or alternate forms.
            (OSSwapBigToHostInt32(q0BE) & 0x4000ff00U) != 0 ||
            (OSSwapBigToHostInt32(q1BE) & 0x40000000U) != 0) {
            return std::nullopt;
        }
        return header;
    }

    [[nodiscard]] uint32_t StrideQuadlets(uint8_t cipDbs) const noexcept override {
        return cipDbs;
    }

    [[nodiscard]] bool SupportsMpxMidi() const noexcept override { return false; }

    [[nodiscard]] bool ValidateGeometry(uint32_t channels, uint32_t channelOffset,
                                        uint32_t strideQuadlets, uint8_t cipDbs) const noexcept override {
        return channels_ != 0 && channels == channels_ && channelOffset == 0 &&
            strideQuadlets == channels_ + 1U && cipDbs == strideQuadlets;
    }

    [[nodiscard]] bool ValidatePayload(
        size_t bytes, uint32_t stride,
        const AudioEngine::Direct::Rx::RxCaptureChannelMap& map) const noexcept override {
        if (channels_ == 0 || stride != channels_ + 1U ||
            bytes % (stride * 4U) != 0 || bytes / (stride * 4U) > maximumFrames_) return false;
        if (map.slotCount != 0) {
            if (!map.FitsWithin(channels_, stride)) return false;
            for (uint32_t channel = 0; channel < channels_; ++channel) {
                if (map.SlotFor(channel) == 0) return false;
            }
        }
        return true;
    }

    void DecodeBlock(std::span<const uint8_t> block, uint32_t channels, uint32_t channelOffset,
                     const AudioEngine::Direct::Rx::RxCaptureChannelMap& map,
                     float* frameOut, float* delayedOut) const noexcept override {
        (void)channelOffset;
        // Empty map selects Digi's intrinsic order; explicit maps name wire
        // slots and have already been checked to exclude the leading MIDI slot.
        for (uint32_t channel = 0; channel < channels; ++channel) {
            const uint32_t slot = map.slotCount == 0 ? channel + 1U : map.SlotFor(channel);
            uint32_t wordBE{};
            std::memcpy(&wordBE, block.data() + slot * 4U, sizeof(wordBE));
            const float value = Wire::RawPcm24In32RxPayloadCodec::DecodeSlotToFloat32(wordBE);
            if (map.HasDelay() && map.IsDelayed(channel)) {
                if (delayedOut) delayedOut[channel] = value;
            } else {
                frameOut[channel] = value;
            }
        }
    }

private:
    uint32_t channels_{0};
    uint8_t fdf_{0};
    uint32_t maximumFrames_{0};
};

} // namespace ASFW::Audio::Digi003
