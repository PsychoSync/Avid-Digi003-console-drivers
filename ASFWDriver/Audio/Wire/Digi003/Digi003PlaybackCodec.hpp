// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (c) 2026 ASFireWire Project
// Uses the GPL DOT transform; this private test path is not Apache-2.0.
#pragma once

#include "Digi003CaptureCodec.hpp"
#include "Digi003DotTransform.hpp"
#include "../AM824/AM824Encoder.hpp"
#include "../../../Common/WireFormat.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <span>

namespace ASFW::Audio::Digi003 {

enum class PlaybackEncodeError : uint8_t {
    NotConfigured,
    UnsupportedRate,
    InvalidSampleCount,
    InvalidOutputSize,
    SizeOverflow,
};

// Post-CIP data blocks only. No MIDI events, scheduling, bus I/O or allocation.
// Single owner; output storage must not overlap input samples.
class Digi003PlaybackCodec final {
public:
    [[nodiscard]] std::expected<void, PlaybackEncodeError> Configure(uint32_t rate) noexcept {
        const auto channels = PcmChannels(rate);
        if (!channels) return std::unexpected(PlaybackEncodeError::UnsupportedRate);
        channels_ = *channels;
        Reset();
        return {};
    }

    void Reset() noexcept { transform_.Reset(); }

    [[nodiscard]] std::expected<std::size_t, PlaybackEncodeError>
    PayloadBytes(std::size_t frames) const noexcept {
        if (!channels_) return std::unexpected(PlaybackEncodeError::NotConfigured);
        const std::size_t frameBytes = (*channels_ + 1U) * sizeof(uint32_t);
        if (frames > std::numeric_limits<std::size_t>::max() / frameBytes) {
            return std::unexpected(PlaybackEncodeError::SizeOverflow);
        }
        return frames * frameBytes;
    }

    // Samples use ASFW's low-aligned 24-in-32 convention; upper bits are masked.
    // Validation completes before touching either output or transform state.
    [[nodiscard]] std::expected<void, PlaybackEncodeError> EncodeFrames(
        std::span<const int32_t> samples, std::size_t frames, std::span<uint8_t> output) noexcept {
        const auto bytes = PayloadBytes(frames);
        if (!bytes) return std::unexpected(bytes.error());
        if (samples.size() != frames * *channels_) {
            return std::unexpected(PlaybackEncodeError::InvalidSampleCount);
        }
        if (output.size() != *bytes) return std::unexpected(PlaybackEncodeError::InvalidOutputSize);
        std::size_t sampleIndex = 0;
        std::size_t offset = 0;
        for (std::size_t frame = 0; frame < frames; ++frame) {
            FW::WriteBE32(output.data() + offset, 0x80000000U); // Empty Digi MIDI slot.
            offset += 4U;
            for (uint32_t channel = 0; channel < *channels_; ++channel) {
                const uint32_t word = OSSwapBigToHostInt32(Encoding::AM824Encoder::encode(samples[sampleIndex++]));
                FW::WriteBE32(output.data() + offset, word);
                output[offset + 2U] = transform_.Encode(output[offset + 2U]);
                offset += 4U;
            }
        }
        return {};
    }

    // Reference no-PCM path: literal MBLA silence, without advancing/resetting
    // DOT state. This differs from actively encoding zero PCM after a nonzero.
    [[nodiscard]] std::expected<void, PlaybackEncodeError> EncodeSilence(
        std::size_t frames, std::span<uint8_t> output) const noexcept {
        const auto bytes = PayloadBytes(frames);
        if (!bytes) return std::unexpected(bytes.error());
        if (output.size() != *bytes) return std::unexpected(PlaybackEncodeError::InvalidOutputSize);
        std::size_t offset = 0;
        for (std::size_t frame = 0; frame < frames; ++frame) {
            FW::WriteBE32(output.data() + offset, 0x80000000U);
            offset += 4U;
            for (uint32_t channel = 0; channel < *channels_; ++channel) {
                FW::WriteBE32(output.data() + offset, 0x40000000U);
                offset += 4U;
            }
        }
        return {};
    }

private:
    std::optional<uint32_t> channels_;
    DotTransform transform_;
};

} // namespace ASFW::Audio::Digi003
