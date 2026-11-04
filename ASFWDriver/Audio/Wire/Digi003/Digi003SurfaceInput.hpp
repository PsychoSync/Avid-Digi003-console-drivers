// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

namespace ASFW::Audio::Digi003 {

enum class SurfaceEventKind : uint32_t { Switch, Fader, Encoder, Jog, Shuttle };
struct SurfaceEvent {
    SurfaceEventKind kind{};
    uint32_t column{};
    uint32_t row{};
    int32_t value{};
};
enum class SurfaceInputError {
    InvalidMessage, UnsupportedMessage, InterruptedMessage, UnexpectedData, SysExTooLong
};

[[nodiscard]] inline std::expected<SurfaceEvent, SurfaceInputError>
DecodeSurfaceMessage(std::span<const uint8_t> bytes) noexcept {
    if (bytes.size() != 3 || bytes[1] > 127 || bytes[2] > 127) {
        return std::unexpected(SurfaceInputError::InvalidMessage);
    }
    if (bytes[0] == 0x90) {
        return SurfaceEvent{SurfaceEventKind::Switch, uint32_t{bytes[2] & 31U},
            uint32_t{bytes[1] & 31U}, (bytes[2] >> 6) & 1};
    }
    if (bytes[0] != 0xb0) return std::unexpected(SurfaceInputError::UnsupportedMessage);
    const auto cc = bytes[1];
    if (cc < 0x40) {
        return SurfaceEvent{SurfaceEventKind::Fader, uint32_t{cc & 7U}, 3,
            ((bytes[2] & 127) << 3) | ((cc >> 3) & 7)};
    }
    if (cc < 0x60) {
        const uint32_t column = cc & 15;
        if (column != 14) {
            return SurfaceEvent{SurfaceEventKind::Encoder, column, 4, int32_t{bytes[2]} - 64};
        }
        if (!(cc & 0x10)) return SurfaceEvent{SurfaceEventKind::Jog, column, 14, int32_t{bytes[2]} - 64};
        const int32_t value = int32_t{bytes[2]} - 8;
        return SurfaceEvent{SurfaceEventKind::Shuttle, column, 13, value < -7 ? -7 : value > 7 ? 7 : value};
    }
    return std::unexpected(SurfaceInputError::UnsupportedMessage);
}

// MIDI framing without Note On/zero normalization. Instances are per input stream.
class SurfaceInputDecoder {
public:
    void Reset() noexcept { *this = {}; }
    [[nodiscard]] bool HasPartialMessage() const noexcept { return used_ != 0 || sysex_; }

    [[nodiscard]] std::expected<std::optional<SurfaceEvent>, SurfaceInputError>
    Feed(uint8_t byte) noexcept {
        if (byte >= 0xf8) {
            if (byte == 0xff) Reset();
            return std::nullopt;
        }
        if (sysex_) {
            if (byte == 0xf7) {
                sysex_ = false;
                return std::nullopt;
            }
            if (!(byte & 0x80)) {
                if (!sysexOverflow_ && ++sysexBytes_ > 256) {
                    sysexOverflow_ = true;
                    return std::unexpected(SurfaceInputError::SysExTooLong);
                }
                return std::nullopt;
            }
            Reset();
            Start(byte);
            return std::unexpected(SurfaceInputError::InterruptedMessage);
        }
        if (byte & 0x80) {
            const bool interrupted = used_ != 0;
            Start(byte);
            if (interrupted) return std::unexpected(SurfaceInputError::InterruptedMessage);
            return std::nullopt;
        }
        if (!needed_) return std::unexpected(SurfaceInputError::UnexpectedData);
        data_[used_++] = byte;
        if (used_ < needed_) return std::nullopt;
        const std::array<uint8_t, 3> message{status_, data_[0], data_[1]};
        const auto count = needed_;
        used_ = 0;
        if (status_ >= 0xf0) needed_ = 0;
        if (count != 2) return std::unexpected(SurfaceInputError::UnsupportedMessage);
        const auto result = DecodeSurfaceMessage(message);
        if (!result) return std::unexpected(result.error());
        return std::optional<SurfaceEvent>{*result};
    }

private:
    void Start(uint8_t status) noexcept {
        status_ = status;
        used_ = 0;
        needed_ = 0;
        sysex_ = status == 0xf0;
        sysexOverflow_ = false;
        sysexBytes_ = 0;
        if (status < 0xf0) needed_ = (status & 0xe0) == 0xc0 ? 1 : 2;
        else if (status == 0xf1 || status == 0xf3) needed_ = 1;
        else if (status == 0xf2) needed_ = 2;
    }
    uint8_t status_{}, needed_{}, used_{};
    std::array<uint8_t, 2> data_{};
    bool sysex_{}, sysexOverflow_{};
    uint32_t sysexBytes_{};
};

struct SurfaceWordBytes {
    uint32_t count{};
    std::array<uint8_t, 2> bytes{};
};

[[nodiscard]] inline std::expected<SurfaceWordBytes, SurfaceInputError>
DecodeSurfaceReceiveWord(uint32_t word) noexcept {
    // RX uses label 0x80, and stream/count in the trailer, unlike TX's 0x80|count.
    const uint32_t trailer = word & 255;
    if ((trailer >> 5) != 7) return SurfaceWordBytes{};
    const uint32_t count = trailer & 31;
    if (word >> 24 != 0x80 || count > 2) {
        return std::unexpected(SurfaceInputError::InvalidMessage);
    }
    return SurfaceWordBytes{count, {
        static_cast<uint8_t>(word >> 16), static_cast<uint8_t>(word >> 8)}};
}

} // namespace ASFW::Audio::Digi003
