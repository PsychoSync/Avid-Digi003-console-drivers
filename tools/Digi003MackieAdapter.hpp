// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "../ASFWDriver/Audio/Wire/Digi003/Digi003SurfaceInput.hpp"
#include "../ASFWDriver/Audio/Wire/Digi003/Digi003SurfaceCommand.hpp"
#include <algorithm>
#include <cstdlib>
#include <optional>
#include <utility>
#include <vector>

namespace ASFW::Audio::Digi003::Mackie {

using Message = std::vector<uint8_t>;
struct CaptureFollow {
    uint64_t cursor{}, drops{};
    bool Observe(uint64_t latest, uint64_t contentionDrops, uint64_t firstSequence) {
        const bool loss = latest < cursor || contentionDrops != drops ||
            (firstSequence && firstSequence != cursor + 1);
        drops = contentionDrops;
        if (loss) cursor = firstSequence ? firstSequence - 1 : latest;
        return loss;
    }
    bool Behind(uint64_t latest) const { return cursor < latest; }
};
struct Button {
    uint32_t column, row;
    uint8_t note;
};
// Native addresses match Digi003SurfaceLayout; notes are Mackie Control.
inline constexpr Button buttons[]{
    {10, 0, 0x2a}, {10, 1, 0x29}, {10, 2, 0x2b},
    {10, 8, 0x46}, {10, 9, 0x47}, {10, 10, 0x48}, {10, 11, 0x49},
    {10, 14, 0x4b}, {10, 15, 0x4a}, {10, 16, 0x4d},
    {10, 18, 0x4e},
    {11, 0, 0x2c}, {11, 2, 0x2b}, {11, 7, 0x52},
    {12, 0, 0x53}, {12, 1, 0x51}, {12, 2, 0x50},
    {13, 0, 0x32}, {13, 4, 0x64}, {13, 5, 0x2e}, {13, 6, 0x2f},
    {13, 7, 0x60}, {13, 8, 0x61},
    {14, 3, 0x56}, {14, 7, 0x5b}, {14, 8, 0x5c},
    {14, 9, 0x5d}, {14, 10, 0x5e}, {14, 11, 0x5f}
};

class Adapter {
public:
    explicit Adapter(bool allowMotor = false) : allowMotor_(allowMotor) {
        Reset();
    }
    void Reset() {
        touched_.fill(false);
        known_.fill(false);
        desired_.fill(std::nullopt);
        for (auto& column : held_) column.fill(std::nullopt);
        lcd_.fill(' ');
        meterClip_.fill(0);
        meterLevel_.fill(0);
        meterAge_.fill(0);
        nudge_ = false;
    }
    // Clear Logic's held controls before abandoning an interrupted native stream.
    std::vector<Message> ReleaseAll() {
        std::vector<Message> messages;
        for (auto& column : held_) {
            for (auto note : column) if (note) messages.push_back({0x90, *note, 0});
        }
        Reset();
        return messages;
    }
    std::optional<Message> Input(const SurfaceEvent& event) {
        if (event.kind == SurfaceEventKind::Fader) {
            if (event.column >= 8 || event.value < 0 || event.value > 1023) return {};
            known_[event.column] = true;
            const auto value = (event.value * 16383 + 511) / 1023;
            return Message{static_cast<uint8_t>(0xe0 + event.column),
                           static_cast<uint8_t>(value & 127), static_cast<uint8_t>(value >> 7)};
        }
        if (event.kind == SurfaceEventKind::Encoder || event.kind == SurfaceEventKind::Jog) {
            if (event.value == 0 || event.value < -64 || event.value > 63) return {};
            if (event.kind == SurfaceEventKind::Encoder && event.column >= 8) return {};
            const auto delta = std::min(63, std::abs(event.value)) | (event.value < 0 ? 0x40 : 0);
            return Message{0xb0, static_cast<uint8_t>(event.kind == SurfaceEventKind::Jog
                ? 0x3c : 0x10 + event.column), static_cast<uint8_t>(delta)};
        }
        if (event.kind != SurfaceEventKind::Switch || event.column >= 16 ||
            event.row >= 32 || (event.value != 0 && event.value != 1)) return {};
        if (event.column == 13 && (event.row == 2 || event.row == 3)) {
            if (event.value) nudge_ = event.row == 3;
            return {};
        }
        std::optional<uint8_t> note;
        if (event.column < 8 && event.row <= 3) {
            constexpr uint8_t base[]{0x18, 0x08, 0x10, 0x68};
            note = base[event.row] + event.column;
            if (event.row == 3) {
                touched_[event.column] = event.value != 0;
            }
        } else {
            for (auto button : buttons) {
                if (event.column == button.column && event.row == button.row) note = button.note;
            }
            if (note && event.column == 13 && (event.row == 5 || event.row == 6) && nudge_) {
                *note += 2; // Channel-left/right instead of bank-left/right.
            }
        }
        auto& held = held_[event.column][event.row];
        if (!event.value) {
            note = held; // Release the note selected at press, even if the mode changed.
            held.reset();
        } else {
            held = note;
        }
        if (!note) return {};
        return Message{0x90, *note, static_cast<uint8_t>(event.value ? 127 : 0)};
    }
    std::optional<SurfaceCommandRequest> PendingMotor(uint32_t channel) const {
        if (channel >= 8 || !allowMotor_ || !known_[channel] ||
            touched_[channel] || !desired_[channel]) return {};
        return SurfaceCommandRequest{.kind = SurfaceCommandKind::Motor,
            .flags = kSurfaceCommandAllowMotor, .component = channel, .value = *desired_[channel]};
    }
    std::vector<SurfaceCommandRequest> Feedback(std::span<const uint8_t> message) {
        std::vector<SurfaceCommandRequest> commands;
        if (message.size() == 3 && message[1] < 128 && message[2] < 128) {
            const auto status = message[0];
            const auto id = message[1];
            const auto value = message[2];
            if (status >= 0xe0 && status <= 0xe7) {
                const auto channel = status - 0xe0;
                desired_[channel] = ((int(value) << 7 | id) * 1023 + 8191) / 16383;
                if (auto motor = PendingMotor(channel)) commands.push_back(*motor);
            } else if (status == 0x90 || status == 0x80) {
                const uint32_t state = status == 0x80 || value == 0 ? 0 : value == 1 ? 3 : 1;
                const auto led = [&](uint32_t column, uint32_t row) {
                    commands.push_back({.kind = SurfaceCommandKind::Button,
                        .component = column, .value = row, .auxiliary = state});
                };
                if (id >= 8 && id < 32) {
                    const uint32_t row = id < 16 ? 1 : id < 24 ? 2 : 0;
                    led(id & 7, row);
                } else {
                    for (auto button : buttons) {
                        if (id == button.note) led(button.column, button.row);
                    }
                }
            } else if (status == 0xb0 && id >= 0x30 && id < 0x38) {
                // MCU mode 0=single, 1=boost/cut, 2=wrap, 3=spread.
                const uint32_t position = value & 15;
                const uint32_t mode = (value >> 4) & 3;
                if (position <= 11) {
                    uint32_t bitmap = 0;
                    if (position) {
                        constexpr uint32_t nativeMode[]{1, 2, 0, 3};
                        const auto step = mode == 3 ? std::min(5U, position - 1) : position - 1;
                        bitmap = kSurfaceRingPatterns[nativeMode[mode]][step];
                    }
                    commands.push_back({.kind = SurfaceCommandKind::Ring,
                        .component = uint32_t(id - 0x30), .value = bitmap});
                }
            }
        } else if (message.size() == 2 && message[0] == 0xd0 && message[1] < 128) {
            const uint32_t channel = message[1] >> 4, level = message[1] & 15;
            if (level == 14) meterClip_[channel] = 1;
            else if (level == 15) meterClip_[channel] = 0;
            else { meterLevel_[channel] = std::min(level, 12U); meterAge_[channel] = 0; }
            const auto step = (meterLevel_[channel] * 4 + 6) / 12;
            commands.push_back({.kind = SurfaceCommandKind::MeterLevels,
                .component = channel, .value = step,
                .auxiliary = step, .extra = meterClip_[channel]});
        } else if (message.size() >= 8 && message.size() <= 120 &&
                   message[0] == 0xf0 && message[1] == 0 && message[2] == 0 &&
                   message[3] == 0x66 && message[4] == 0x14 &&
                   message[5] == 0x12 && message.back() == 0xf7) {
            const size_t offset = message[6], count = message.size() - 8;
            if (offset + count > lcd_.size()) return commands;
            if (std::any_of(message.begin() + 7, message.end() - 1,
                            [](uint8_t byte) { return byte >= 128; })) return commands;
            std::array<bool, 16> dirty{};
            for (size_t i = 0; i < count; ++i) {
                const auto index = offset + i;
                lcd_[index] = message[7 + i] >= 32 && message[7 + i] <= 126 ? message[7 + i] : ' ';
                dirty[index / 7] = true;
            }
            for (size_t cell = 0; cell < dirty.size(); ++cell) if (dirty[cell]) {
                SurfaceCommandRequest command{.kind = SurfaceCommandKind::SystemDisplay,
                    .component = static_cast<uint32_t>((cell / 8) * 16 + cell % 8)};
                std::copy_n(lcd_.begin() + cell * 7, 7, command.characters.begin());
                if (cell % 8 == 7) command.characters[6] = ' ';
                commands.push_back(command);
            }
        }
        return commands;
    }
    std::vector<SurfaceCommandRequest> DecayMeters(uint32_t elapsedMilliseconds) {
        std::vector<SurfaceCommandRequest> commands;
        for (uint32_t channel = 0; channel < 8; ++channel) {
            if (!meterLevel_[channel]) continue;
            const auto before = (meterLevel_[channel] * 4 + 6) / 12;
            meterAge_[channel] += std::min(elapsedMilliseconds, 4000U);
            while (meterAge_[channel] >= 300 && meterLevel_[channel]) {
                meterAge_[channel] -= 300;
                --meterLevel_[channel];
            }
            const auto after = (meterLevel_[channel] * 4 + 6) / 12;
            if (before != after) commands.push_back({.kind = SurfaceCommandKind::MeterLevels,
                .component = channel, .value = after, .auxiliary = after, .extra = meterClip_[channel]});
        }
        return commands;
    }
private:
    bool allowMotor_, nudge_{};
    std::array<bool, 8> touched_{}, known_{};
    std::array<std::optional<uint32_t>, 8> desired_{};
    std::array<std::array<std::optional<uint8_t>, 32>, 16> held_{};
    std::array<uint8_t, 112> lcd_{};
    std::array<uint32_t, 8> meterClip_{}, meterLevel_{}, meterAge_{};
};

// The emulator supplies its own identity/challenge; no Avid identifiers or keys.
class Handshake {
public:
    static Message Query() {
        Message message{0xf0, 0, 0, 0x66, 0x14, 1};
        message.insert(message.end(), serial.begin(), serial.end());
        message.insert(message.end(), challenge.begin(), challenge.end());
        message.push_back(0xf7);
        return message;
    }
    std::expected<std::optional<Message>, const char*> Receive(std::span<const uint8_t> message) {
        if (message.size() < 7 || message[0] != 0xf0 || message[1] || message[2] ||
            message[3] != 0x66 || message[4] != 0x14 || message.back() != 0xf7) return std::nullopt;
        if (message[5] == 0 && message.size() == 7) return std::optional<Message>{Query()};
        if (message[5] != 2) return std::nullopt;
        if (message.size() != 18 ||
            !std::equal(serial.begin(), serial.end(), message.begin() + 6) ||
            !std::equal(response.begin(), response.end(), message.begin() + 13)) {
            return std::unexpected("Logic returned an invalid MCU handshake response");
        }
        Message confirmation{0xf0, 0, 0, 0x66, 0x14, 3};
        confirmation.insert(confirmation.end(), serial.begin(), serial.end());
        confirmation.push_back(0xf7);
        return std::optional<Message>{std::move(confirmation)};
    }
    inline static constexpr std::array<uint8_t, 7> serial{'A', 'S', 'F', 'W', '0', '0', '3'};
    inline static constexpr std::array<uint8_t, 4> challenge{1, 2, 3, 4};
    // Standard MCU challenge calculation evaluated for the emulator's challenge.
    inline static constexpr std::array<uint8_t, 4> response{5, 5, 123, 47};
};

// Bounded MIDI 1.0 framing for Logic feedback, including fragmented SysEx.
class Framer {
public:
    void Reset() { status_ = 0; pending_.clear(); }
    std::expected<std::optional<Message>, const char*> Feed(uint8_t byte) {
        if (byte >= 0xf8) { if (byte == 0xff) Reset(); return std::nullopt; }
        if (!pending_.empty() && pending_[0] == 0xf0) {
            if (byte == 0xf7) {
                pending_.push_back(byte);
                Message result = std::move(pending_);
                pending_.clear();
                return std::optional<Message>{std::move(result)};
            }
            if (byte >= 128 || pending_.size() >= 256) {
                Reset();
                return std::unexpected("interrupted or oversized MCU SysEx");
            }
            pending_.push_back(byte);
            return std::nullopt;
        }
        if (byte >= 128) {
            if (!pending_.empty()) {
                Reset();
                return std::unexpected("interrupted MCU message");
            }
            status_ = byte;
            if (byte == 0xf0) { status_ = 0; pending_.push_back(byte); }
            return std::nullopt;
        }
        if (!status_) return std::unexpected("MCU data without status");
        pending_.push_back(byte);
        const size_t needed = status_ < 0xf0 ? ((status_ & 0xe0) == 0xc0 ? 1 : 2)
            : status_ == 0xf2 ? 2 : status_ == 0xf1 || status_ == 0xf3 ? 1 : 0;
        if (!needed) { Reset(); return std::unexpected("unsupported MCU status"); }
        if (pending_.size() != needed) return std::nullopt;
        Message result{status_};
        result.insert(result.end(), pending_.begin(), pending_.end());
        pending_.clear();
        if (status_ >= 0xf0) status_ = 0;
        return std::optional<Message>{std::move(result)};
    }
private:
    uint8_t status_{};
    Message pending_;
};
} // namespace ASFW::Audio::Digi003::Mackie
