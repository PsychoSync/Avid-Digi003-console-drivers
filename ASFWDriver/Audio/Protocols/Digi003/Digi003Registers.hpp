// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 ASFireWire Project

#pragma once

#include <array>
#include <cstdint>
#include <expected>

namespace ASFW::Audio::Digi003 {

// Behavioral references and qualification boundary: README.md in this directory.
inline constexpr uint64_t kRegisterBase = 0xffffe0000000ULL;
inline constexpr uint64_t kNotificationWindowStart = 0xffffe0000000ULL;
inline constexpr uint64_t kNotificationWindowEnd = 0xffffe000ffffULL; // exclusive

enum class Register : uint32_t {
    StreamingState = 0x0000,
    StreamingCommand = 0x0004,
    NotificationAddress = 0x0014,
    IsochChannels = 0x0100,
    LocalRate = 0x0110,
    ExternalRate = 0x0114,
    ClockSource = 0x0118,
    OpticalMode = 0x011c,
    ExternalClockDetected = 0x012c,
};

[[nodiscard]] constexpr uint64_t Address(Register reg) noexcept {
    return kRegisterBase + static_cast<uint32_t>(reg);
}

enum class ValueError : uint8_t {
    UnsupportedRate,
    InvalidClockSource,
    InvalidIsochChannel,
    InvalidNotificationAddress,
};

inline constexpr std::array<uint32_t, 4> kSampleRates{44100, 48000, 88200, 96000};

[[nodiscard]] constexpr std::expected<uint32_t, ValueError>
DecodeRate(uint32_t registerValue) noexcept {
    const uint32_t code = registerValue & 0x0fU;
    if (code >= kSampleRates.size()) {
        return std::unexpected(ValueError::UnsupportedRate);
    }
    return kSampleRates[code];
}

[[nodiscard]] constexpr std::expected<uint32_t, ValueError>
EncodeRate(uint32_t sampleRateHz) noexcept {
    for (uint32_t code = 0; code < kSampleRates.size(); ++code) {
        if (kSampleRates[code] == sampleRateHz) return code;
    }
    return std::unexpected(ValueError::UnsupportedRate);
}

enum class ClockSource : uint8_t {
    Internal = 0,
    Spdif = 1,
    Adat = 2,
    WordClock = 3,
};

[[nodiscard]] constexpr std::expected<ClockSource, ValueError>
DecodeClockSource(uint32_t registerValue) noexcept {
    const uint32_t code = registerValue & 0x0fU;
    if (code > static_cast<uint32_t>(ClockSource::WordClock)) {
        return std::unexpected(ValueError::InvalidClockSource);
    }
    return static_cast<ClockSource>(code);
}

// High half: device TX (host capture). Low half: device RX (host playback).
// Result is host-order; ProtocolRegisterIO owns conversion to wire bytes.
[[nodiscard]] constexpr std::expected<uint32_t, ValueError>
EncodeIsochChannels(uint32_t hostPlaybackChannel, uint32_t hostCaptureChannel) noexcept {
    if (hostPlaybackChannel > 63U || hostCaptureChannel > 63U) {
        return std::unexpected(ValueError::InvalidIsochChannel);
    }
    return (hostCaptureChannel << 16U) | hostPlaybackChannel;
}

[[nodiscard]] constexpr std::expected<std::array<uint8_t, 8>, ValueError>
EncodeNotificationAddress(uint16_t localPhysicalNode, uint64_t offset) noexcept {
    if (localPhysicalNode >= 63U || offset < kNotificationWindowStart ||
        offset > kNotificationWindowEnd - 4U || (offset & 3U) != 0) {
        return std::unexpected(ValueError::InvalidNotificationAddress);
    }
    const uint64_t address =
        (uint64_t{0xffc0U | localPhysicalNode} << 48U) | offset;
    std::array<uint8_t, 8> bytes{};
    for (uint32_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<uint8_t>(address >> (56U - 8U * i));
    }
    return bytes;
}

} // namespace ASFW::Audio::Digi003
