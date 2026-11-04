// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 ASFireWire Project
#pragma once

#include "../../Wire/Digi003/Digi003CaptureCodec.hpp"
#include "../Duplex/DuplexControlTypes.hpp"
#include "../../Runtime/ResolvedAudioConfiguration.hpp"

#include <array>
#include <expected>
#include <optional>
#include <span>
#include <vector>

namespace ASFW::Audio::Digi003 {

[[nodiscard]] inline std::expected<AudioStreamRuntimeCaps, CaptureDecodeError> MakeRuntimeCaps(
    uint32_t rate, std::optional<AudioDuplexChannels> channels = std::nullopt) {
    const auto pcm = PcmChannels(rate);
    if (!pcm) return std::unexpected(pcm.error());
    AudioStreamRuntimeCaps caps{.hostInputPcmChannels = *pcm, .hostOutputPcmChannels = *pcm,
        .deviceToHostAm824Slots = *pcm + 1U, .hostToDeviceAm824Slots = *pcm + 1U,
        .sampleRateHz = rate,
        .deviceToHostIsoChannel = channels ? channels->CaptureChannel(0) : AudioStreamWireInfo::kInvalidIsoChannel,
        .hostToDeviceIsoChannel = channels ? channels->PlaybackChannel(0) : AudioStreamWireInfo::kInvalidIsoChannel,
        .deviceToHostStreamCount = 1, .hostToDeviceStreamCount = 1};
    caps.deviceToHostStreams[0] = {.isoChannel = caps.deviceToHostIsoChannel,
        .pcmChannels = static_cast<uint16_t>(*pcm), .am824Slots = static_cast<uint16_t>(*pcm + 1U)};
    caps.hostToDeviceStreams[0] = {.isoChannel = caps.hostToDeviceIsoChannel,
        .pcmChannels = static_cast<uint16_t>(*pcm), .am824Slots = static_cast<uint16_t>(*pcm + 1U)};
    return caps;
}

// Candidates, not HAL advertisement or qualification. The normal configuration
// resolver refuses them under ValidatedOnly until hardware evidence exists.
[[nodiscard]] inline std::vector<Runtime::RateFormation> SessionFormations() {
    std::vector<Runtime::RateFormation> formations;
    for (const auto rate : {44100U, 48000U, 88200U, 96000U}) {
        const auto channels = *PcmChannels(rate);
        // Slot zero is reserved proprietary data, not a standard AM824 MIDI
        // port. Keep it out of the generic MIDI endpoint/MPX decoder.
        Runtime::RateWireStream stream{.pcmChannels = channels, .dataBlockSize = channels + 1U};
        std::array<uint8_t, 18> slots{};
        for (uint8_t channel = 0; channel < channels; ++channel) slots[channel] = channel + 1U;
        (void)stream.pcmSlots.SetSlots(std::span(slots).first(channels));
        formations.push_back({.sampleRateHz = rate,
            .mode = Encoding::StreamMode::kNonBlocking, .playback = {stream}, .capture = {stream},
            .protocolSupported = true, .hardwareValidated = false});
    }
    return formations;
}

} // namespace ASFW::Audio::Digi003
