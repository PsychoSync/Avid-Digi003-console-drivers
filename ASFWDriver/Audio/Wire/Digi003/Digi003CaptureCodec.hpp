// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 ASFireWire Project

#pragma once

#include "../RawPcm24In32/RawPcm24In32Decoder.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

namespace ASFW::Audio::Digi003 {

enum class CaptureDecodeError : uint8_t {
    UnsupportedRate,
    InvalidFrameSize,
    InvalidOutputSize,
};

[[nodiscard]] constexpr std::expected<uint32_t, CaptureDecodeError>
PcmChannels(uint32_t sampleRateHz) noexcept {
    switch (sampleRateHz) {
        case 44100:
        case 48000:
            return 18U;
        case 88200:
        case 96000:
            return 10U;
        default:
            return std::unexpected(CaptureDecodeError::UnsupportedRate);
    }
}

// One data block, after CIP removal: a MIDI slot followed by PCM slots.
// Capture is low-aligned signed 24-bit BE PCM; DOT is a playback-only transform.
// No writes to `samples` occur on invalid rate/geometry.
[[nodiscard]] inline std::expected<void, CaptureDecodeError>
DecodeCaptureFrame(uint32_t sampleRateHz, std::span<const uint32_t> frameBE,
                   std::span<int32_t> samples) noexcept {
    const auto channels = PcmChannels(sampleRateHz);
    if (!channels) return std::unexpected(channels.error());
    if (frameBE.size() != *channels + 1U) {
        return std::unexpected(CaptureDecodeError::InvalidFrameSize);
    }
    if (samples.size() != *channels) {
        return std::unexpected(CaptureDecodeError::InvalidOutputSize);
    }
    for (std::size_t channel = 0; channel < samples.size(); ++channel) {
        samples[channel] = *Encoding::RawPcm24In32::Decode(frameBE[channel + 1U]);
    }
    return {};
}

} // namespace ASFW::Audio::Digi003
