// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <span>

namespace ASFW::Testing::Digi003 {

// Offline behavioral model, not a wire-qualified schedule or DriverKit adapter.
class AvidSchedulerModel final {
public:
    static constexpr uint32_t kRxEntries = 2048;
    static constexpr uint32_t kMaximumSlots = 374;
    static constexpr uint32_t kFrameBudget = 2048;
    enum class Error { UnsupportedRate, InvalidGroup, InvalidRxSnapshot };
    struct Parameters {
        uint32_t rate;
        uint16_t fullFrames;
        uint8_t fdf;
        uint16_t base;
        uint16_t fraction;
        uint32_t slots;
    };
    struct Packet {
        uint32_t slot;
        uint32_t label;
        uint16_t frames;
        uint16_t syt;
        uint8_t dbc;
    };
    struct Batch {
        std::array<Packet, kMaximumSlots> packets{};
        uint32_t prepared{0};
        uint32_t audioFrames{0};
        uint32_t skippedPrefix{0};
        uint32_t rxConsumed{0};
        uint32_t rxSkipped{0};
        bool usedRx{false};
    };

    [[nodiscard]] static std::expected<Parameters, Error> ParametersFor(uint32_t rate) {
        switch (rate) {
            case 44100: return Parameters{rate, 8, 1, 5, 0x626, 374};
            case 48000: return Parameters{rate, 8, 2, 5, 0xbea, 344};
            case 88200: return Parameters{rate, 16, 3, 10, 0xbfe, 188};
            case 96000: return Parameters{rate, 16, 4, 11, 0xbea, 173};
            default: return std::unexpected(Error::UnsupportedRate);
        }
    }

    explicit AvidSchedulerModel(Parameters parameters) : parameters_(parameters) { Reset(); }

    void Reset() {
        phase_ = 0;
        accumulator_ = 0;
        dbc_ = 0;
        // Two label alternatives per slot; both final alternatives reach
        // the next group, including group 3 -> 0.
        for (uint32_t group = 0; group < 4; ++group) {
            for (uint32_t slot = 0; slot < parameters_.slots; ++slot) {
                const uint32_t next = slot + 1 == parameters_.slots
                    ? Label((group + 1) % 4, 0, true) : Label(group, slot + 1, true);
                jumps_[Label(group, slot, true)] = next;
                jumps_[Label(group, slot, false)] = next;
            }
        }
    }

    // Snapshot of the original 2048-entry RX count ring. Cursors wrap at
    // 32 bits, indices at 11 bits. No concurrent publication is modeled.
    [[nodiscard]] std::expected<Batch, Error> Prepare(
        uint32_t group, bool startup, bool running,
        std::span<const uint16_t, kRxEntries> rx,
        uint32_t write, uint32_t& read) {
        if (group >= 4) return std::unexpected(Error::InvalidGroup);
        const uint32_t available = write - read;
        if (available > kRxEntries) return std::unexpected(Error::InvalidRxSnapshot);
        Batch batch{};
        if (!startup && !running) return batch;
        batch.usedRx = !startup && available >= parameters_.slots;
        uint32_t cursor = read;
        if (batch.usedRx && available > 3 * parameters_.slots) {
            cursor = write - parameters_.slots - 4;
            batch.rxSkipped = cursor - read;
        }
        auto phase = phase_;
        auto accumulator = accumulator_;
        auto dbc = dbc_;
        while (batch.prepared < parameters_.slots && batch.audioFrames < kFrameBudget) {
            uint16_t incoming = parameters_.base;
            if (batch.usedRx) {
                incoming = rx[cursor++ & (kRxEntries - 1)];
                ++batch.rxConsumed;
            } else {
                accumulator += parameters_.fraction;
                if (accumulator >= 0xc00) {
                    accumulator -= 0xc00;
                    ++incoming;
                }
            }
            phase += incoming;
            const bool data = phase > 0;
            if (data) {
                phase -= parameters_.fullFrames;
                batch.audioFrames += parameters_.fullFrames;
            }
            batch.packets[batch.prepared++] = {
                0, 0, static_cast<uint16_t>(data ? parameters_.fullFrames : 0),
                static_cast<uint16_t>(data ? 0 : 0xffff), dbc};
            if (data) dbc = static_cast<uint8_t>(dbc + parameters_.fullFrames);
        }
        batch.skippedPrefix = parameters_.slots - batch.prepared;
        for (uint32_t index = 0; index < batch.prepared; ++index) {
            auto& packet = batch.packets[index];
            packet.slot = batch.skippedPrefix + index;
            packet.label = Label(group, packet.slot, packet.frames != 0);
            if (index != 0) jumps_[batch.packets[index - 1].label] = packet.label;
        }
        const uint32_t previous = (group + 3) % 4;
        jumps_[Label(previous, parameters_.slots - 1, true)] = batch.packets[0].label;
        jumps_[Label(previous, parameters_.slots - 1, false)] = batch.packets[0].label;
        phase_ = phase;
        accumulator_ = accumulator;
        dbc_ = dbc;
        read = cursor;
        return batch;
    }

    [[nodiscard]] uint32_t Label(uint32_t group, uint32_t slot, bool data) const {
        return 2 * (group * parameters_.slots + slot) + (data ? 0 : 1);
    }
    [[nodiscard]] uint32_t NextLabel(uint32_t label) const { return jumps_[label]; }
    [[nodiscard]] int64_t Phase() const { return phase_; }
    [[nodiscard]] uint32_t Accumulator() const { return accumulator_; }
    [[nodiscard]] uint8_t Dbc() const { return dbc_; }
private:
    Parameters parameters_;
    int64_t phase_{0};
    uint32_t accumulator_{0};
    uint8_t dbc_{0};
    std::array<uint32_t, 4 * kMaximumSlots * 2> jumps_{};
};

} // namespace ASFW::Testing::Digi003
