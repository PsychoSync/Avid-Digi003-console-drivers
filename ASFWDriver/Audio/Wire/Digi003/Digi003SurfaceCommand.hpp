// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "Digi003SurfaceFeedback.hpp"
#include <algorithm>
#include <type_traits>

namespace ASFW::Audio::Digi003 {

inline constexpr uint32_t kSurfaceCommandSelector = 1020;
inline constexpr uint32_t kSurfaceCommandVersion = 1;
inline constexpr uint32_t kSurfaceCommandAllowMotor = 1;

enum class SurfaceCommandKind : uint32_t {
    Button, Ring, Meter, Display, Motor, LedProperty, RingPattern, MeterPlanes, MeterLevels,
    SystemDisplay
};

// Local fixed-size ABI. Unused fields must be zero.
struct SurfaceCommandRequest {
    uint32_t version{kSurfaceCommandVersion};
    SurfaceCommandKind kind{};
    uint32_t flags{};
    uint32_t component{};
    uint32_t value{};
    uint32_t auxiliary{};
    uint32_t extra{};
    uint32_t property{};
    std::array<uint8_t, 7> characters{};
    uint8_t reserved{};
};
static_assert(sizeof(SurfaceCommandRequest) == 40);
static_assert(std::is_trivially_copyable_v<SurfaceCommandRequest>);

struct SurfaceCommandReply {
    uint32_t version{kSurfaceCommandVersion};
    uint32_t acceptedBytes{};
};
static_assert(sizeof(SurfaceCommandReply) == 8);

struct SurfaceCommandMessage {
    uint32_t length{};
    std::array<uint8_t, 15> bytes{};
};

template <size_t N>
[[nodiscard]] inline std::expected<SurfaceCommandMessage, SurfaceFeedbackError>
SurfaceCommandResult(const std::expected<std::array<uint8_t, N>, SurfaceFeedbackError>& result) noexcept {
    if (!result) return std::unexpected(result.error());
    SurfaceCommandMessage message{.length = N};
    std::copy(result->begin(), result->end(), message.bytes.begin());
    return message;
}

[[nodiscard]] inline std::expected<SurfaceCommandMessage, SurfaceFeedbackError>
EncodeSurfaceCommand(const SurfaceCommandRequest& request) noexcept {
    if (request.version != kSurfaceCommandVersion || request.reserved ||
        request.flags & ~kSurfaceCommandAllowMotor ||
        (request.kind != SurfaceCommandKind::Motor && request.flags) ||
        (request.kind != SurfaceCommandKind::Display && request.kind != SurfaceCommandKind::SystemDisplay &&
         std::any_of(request.characters.begin(), request.characters.end(), [](uint8_t b) { return b != 0; }))) {
        return std::unexpected(SurfaceFeedbackError::InvalidCommand);
    }
    switch (request.kind) {
    case SurfaceCommandKind::Button:
        if (request.extra || request.property) break;
        return SurfaceCommandResult(EncodeButtonLed(request.component, request.value, request.auxiliary));
    case SurfaceCommandKind::Ring:
        if (request.auxiliary || request.extra || request.property) break;
        return SurfaceCommandResult(EncodeRingBitmap(request.component, request.value));
    case SurfaceCommandKind::Meter:
        if (request.extra || request.property) break;
        return SurfaceCommandResult(EncodeMeterBitmap(request.component, request.value, request.auxiliary));
    case SurfaceCommandKind::Display:
        if (request.value || request.auxiliary || request.extra || request.property) break;
        return SurfaceCommandResult(EncodeDisplayCell(request.component, request.characters));
    case SurfaceCommandKind::SystemDisplay:
        if (request.value || request.auxiliary || request.extra || request.property) break;
        return SurfaceCommandResult(EncodeSystemDisplayCell(request.component, request.characters));
    case SurfaceCommandKind::Motor:
        if (request.auxiliary || request.extra || request.property) break;
        if (!(request.flags & kSurfaceCommandAllowMotor)) {
            return std::unexpected(SurfaceFeedbackError::MotorPermissionRequired);
        }
        return SurfaceCommandResult(EncodeMotorFader(request.component, request.value));
    case SurfaceCommandKind::LedProperty:
        if (request.auxiliary > 1) break;
        return SurfaceCommandResult(EncodeLedProperty(request.component, request.value,
            static_cast<SurfaceLedClass>(request.extra), request.property, request.auxiliary != 0));
    case SurfaceCommandKind::RingPattern:
        if (request.extra || request.property) break;
        return SurfaceCommandResult(EncodeRingPattern(request.component, request.value, request.auxiliary));
    case SurfaceCommandKind::MeterPlanes:
        if (request.property) break;
        return SurfaceCommandResult(EncodeMeterPlanes(request.component, request.value,
            request.auxiliary, request.extra));
    case SurfaceCommandKind::MeterLevels:
        return SurfaceCommandResult(EncodeMeterLevels(request.component, request.value,
            request.auxiliary, request.extra, request.property));
    }
    return std::unexpected(SurfaceFeedbackError::InvalidCommand);
}

} // namespace ASFW::Audio::Digi003
