// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

namespace ASFW::Audio::Digi003 {

enum class SurfaceFeedbackError : uint8_t {
    ComponentOutOfRange,
    ValueOutOfRange,
    InvalidCharacterCount,
    InvalidCommand,
    MotorPermissionRequired,
};

using SurfaceShortMessage = std::array<uint8_t, 7>;
using SurfaceDisplayMessage = std::array<uint8_t, 15>;

// Ring IDs 0-7 were hardware-qualified left to right.
[[nodiscard]] inline std::expected<SurfaceShortMessage, SurfaceFeedbackError>
EncodeRingBitmap(uint32_t component, uint32_t bitmap) noexcept {
    if (component > 7) return std::unexpected(SurfaceFeedbackError::ComponentOutOfRange);
    if (bitmap > 0x7ff) return std::unexpected(SurfaceFeedbackError::ValueOutOfRange);
    return SurfaceShortMessage{0xf0, 0x13, 0x02, 0x00,
        static_cast<uint8_t>(((bitmap >> 4) & 0x78) | component),
        static_cast<uint8_t>(bitmap & 0x7f), 0xf7};
}

// Historical parameter names: state = plane A, segments = plane B.
[[nodiscard]] inline std::expected<SurfaceShortMessage, SurfaceFeedbackError>
EncodeMeterBitmap(uint32_t component, uint32_t segments, uint32_t state) noexcept {
    if (component > 15) return std::unexpected(SurfaceFeedbackError::ComponentOutOfRange);
    if (segments > 0x1f || state > 0x1f) {
        return std::unexpected(SurfaceFeedbackError::ValueOutOfRange);
    }
    return SurfaceShortMessage{0xf0, 0x13, 0x02, 0x10,
        static_cast<uint8_t>(((state & 0x1c) << 2) | component),
        static_cast<uint8_t>(((state & 3) << 5) | segments), 0xf7};
}

// Accept a complete seven-byte cell, avoiding the binary's ambiguous length
// field. Address is the serialized five-bit address, not a physical LCD line.
[[nodiscard]] inline std::expected<SurfaceDisplayMessage, SurfaceFeedbackError>
EncodeDisplayCell(uint32_t address, std::span<const uint8_t> characters) noexcept {
    if (address > 0x1f) return std::unexpected(SurfaceFeedbackError::ComponentOutOfRange);
    if (characters.size() != 7) {
        return std::unexpected(SurfaceFeedbackError::InvalidCharacterCount);
    }
    SurfaceDisplayMessage message{0xf0, 0x13, 0x02, 0x40,
        static_cast<uint8_t>(address), 0x7f, 0};
    for (uint32_t i = 0; i < 7; ++i) {
        message[6] |= static_cast<uint8_t>(((characters[i] >> 7) & 1) << (6 - i));
        message[7 + i] = characters[i] & 0x7f;
    }
    message[14] = 0xf7;
    return message;
}

// DAE's separate host-status display family, not native personality feedback.
[[nodiscard]] inline std::expected<SurfaceDisplayMessage, SurfaceFeedbackError>
EncodeSystemDisplayCell(uint32_t address, std::span<const uint8_t> characters) noexcept {
    if ((address & ~0x17U) != 0 || address > 0x17) {
        return std::unexpected(SurfaceFeedbackError::ComponentOutOfRange);
    }
    const size_t width = (address & 7U) == 7U ? 6U : 7U;
    if (characters.size() != 7) {
        return std::unexpected(SurfaceFeedbackError::InvalidCharacterCount);
    }
    for (size_t i = 0; i < characters.size(); ++i) {
        if (characters[i] < 0x20 || characters[i] > 0x7e ||
            (i >= width && characters[i] != ' ')) {
            return std::unexpected(SurfaceFeedbackError::ValueOutOfRange);
        }
    }
    auto message = EncodeDisplayCell(address, characters);
    if (!message) return message;
    (*message)[2] = 0;
    (*message)[5] = width == 6 ? 0x7e : 0x7f;
    return message;
}

// Preserve the two independent state flags without assigning blink semantics.
[[nodiscard]] inline std::expected<std::array<uint8_t, 3>, SurfaceFeedbackError>
EncodeButtonLed(uint32_t column, uint32_t row, uint32_t stateFlags) noexcept {
    if (column > 15 || row > 31) {
        return std::unexpected(SurfaceFeedbackError::ComponentOutOfRange);
    }
    if (stateFlags > 3) return std::unexpected(SurfaceFeedbackError::ValueOutOfRange);
    return std::array<uint8_t, 3>{0x90, static_cast<uint8_t>(row),
        static_cast<uint8_t>(column | (stateFlags << 5))};
}

[[nodiscard]] inline std::expected<std::array<uint8_t, 3>, SurfaceFeedbackError>
EncodeMotorFader(uint32_t channel, uint32_t position) noexcept {
    if (channel > 7) return std::unexpected(SurfaceFeedbackError::ComponentOutOfRange);
    if (position > 1023) return std::unexpected(SurfaceFeedbackError::ValueOutOfRange);
    return std::array<uint8_t, 3>{0xb0,
        static_cast<uint8_t>(((position & 7) << 3) | channel),
        static_cast<uint8_t>(position >> 3)};
}

enum class SurfaceLedClass : uint32_t { Plain, RedGreenSwitch, RedGreenLed };

[[nodiscard]] inline std::expected<std::array<uint8_t, 3>, SurfaceFeedbackError>
EncodeLedProperty(uint32_t column, uint32_t row, SurfaceLedClass kind,
                  uint32_t property, bool enabled) noexcept {
    if (property > 2) return std::unexpected(SurfaceFeedbackError::ValueOutOfRange);
    uint32_t flags{};
    switch (kind) {
    case SurfaceLedClass::Plain:
        if (property != 0) return std::unexpected(SurfaceFeedbackError::ValueOutOfRange);
        flags = enabled ? 1 : 0;
        break;
    case SurfaceLedClass::RedGreenSwitch:
        flags = enabled ? (property == 0 ? 2 : property == 1 ? 1 : 3) : 0;
        break;
    case SurfaceLedClass::RedGreenLed:
        flags = (enabled ? 1U : 0U) | (property == 1 ? 0U : 2U);
        break;
    default:
        return std::unexpected(SurfaceFeedbackError::ValueOutOfRange);
    }
    return EncodeButtonLed(column, row, flags);
}

inline constexpr std::array<std::array<uint16_t, 11>, 4> kSurfaceRingPatterns{{
    {0x400, 0x600, 0x700, 0x780, 0x7c0, 0x7e0, 0x7f0, 0x7f8, 0x7fc, 0x7fe, 0x7ff},
    {0x400, 0x200, 0x100, 0x080, 0x040, 0x020, 0x010, 0x008, 0x004, 0x002, 0x001},
    {0x7e0, 0x3e0, 0x1e0, 0x0e0, 0x060, 0x020, 0x030, 0x038, 0x03c, 0x03e, 0x03f},
    {0x020, 0x070, 0x0f8, 0x1fc, 0x3fe, 0x7ff}
}};

[[nodiscard]] inline std::expected<SurfaceShortMessage, SurfaceFeedbackError>
EncodeRingPattern(uint32_t channel, uint32_t mode, uint32_t step) noexcept {
    if (mode > 3 || step >= (mode == 3 ? 6U : 11U)) {
        return std::unexpected(SurfaceFeedbackError::ValueOutOfRange);
    }
    return EncodeRingBitmap(channel, kSurfaceRingPatterns[mode][step]);
}

[[nodiscard]] inline std::expected<SurfaceShortMessage, SurfaceFeedbackError>
EncodeMeterPlanes(uint32_t channel, uint32_t lit, uint32_t maskA, uint32_t maskB) noexcept {
    if (lit > 31 || maskA > 31 || maskB > 31) {
        return std::unexpected(SurfaceFeedbackError::ValueOutOfRange);
    }
    return EncodeMeterBitmap(channel, lit & maskB, lit & maskA);
}

[[nodiscard]] inline std::expected<SurfaceShortMessage, SurfaceFeedbackError>
EncodeMeterLevels(uint32_t channel, uint32_t levelStep, uint32_t peakStep,
                  uint32_t clip, uint32_t displayMode) noexcept {
    if (levelStep > 4 || peakStep > 4 || clip > 1 || displayMode > 1) {
        return std::unexpected(SurfaceFeedbackError::ValueOutOfRange);
    }
    constexpr std::array<uint32_t, 5> level{0, 1, 3, 7, 15};
    constexpr std::array<uint32_t, 5> peak{0, 1, 2, 4, 8};
    const uint32_t lit = level[levelStep] | peak[peakStep] | (clip ? 16U : 0U);
    return EncodeMeterPlanes(channel, lit, displayMode ? 3 : 15, displayMode ? 28 : 24);
}

[[nodiscard]] inline std::expected<std::array<uint8_t, 7>, SurfaceFeedbackError>
DisplayTextCharacters(std::string_view text) noexcept {
    if (text.size() > 7) return std::unexpected(SurfaceFeedbackError::InvalidCharacterCount);
    std::array<uint8_t, 7> bytes{' ', ' ', ' ', ' ', ' ', ' ', ' '};
    for (size_t i = 0; i < text.size(); ++i) {
        const auto ch = static_cast<unsigned char>(text[i]);
        if (ch < 0x20 || ch > 0x7e) {
            return std::unexpected(SurfaceFeedbackError::ValueOutOfRange);
        }
        bytes[i] = ch;
    }
    return bytes;
}

[[nodiscard]] inline std::expected<SurfaceDisplayMessage, SurfaceFeedbackError>
EncodeDisplayText(uint32_t address, std::string_view text) noexcept {
    const auto bytes = DisplayTextCharacters(text);
    if (!bytes) return std::unexpected(bytes.error());
    return EncodeDisplayCell(address, *bytes);
}

[[nodiscard]] inline std::expected<SurfaceDisplayMessage, SurfaceFeedbackError>
EncodeSystemDisplayText(uint32_t address, std::string_view text) noexcept {
    const auto bytes = DisplayTextCharacters(text);
    if (!bytes) return std::unexpected(bytes.error());
    return EncodeSystemDisplayCell(address, *bytes);
}

} // namespace ASFW::Audio::Digi003
