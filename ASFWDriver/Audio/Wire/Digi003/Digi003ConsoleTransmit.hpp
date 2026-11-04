// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

namespace ASFW::Audio::Digi003 {

inline constexpr uint32_t kConsoleTransmitSelector = 1019;
inline constexpr uint32_t kConsoleTransmitVersion = 1;
inline constexpr uint32_t kConsoleTransmitVersionWithPort = 2;
inline constexpr uint32_t kConsoleTransmitRequestBytes = 48;
inline constexpr uint32_t kConsoleTransmitFlagClear = 1U << 0;
// Avid's own driver spaces words for one MIDI port by at least eight packets.
inline constexpr uint32_t kConsoleTransmitPacketSpacing = 8;
inline constexpr uint8_t kMidiPort1StreamIndex = 0;
inline constexpr uint8_t kMidiPort2StreamIndex = 1;
inline constexpr uint8_t kConsoleControlStreamIndex = 7;

// Local user-client ABI. MIDI bytes are opaque and are tagged for Port 3 by default.
struct ConsoleTransmitRequest {
    uint32_t version{kConsoleTransmitVersion};
    uint32_t length{};
    uint32_t flags{};
    uint32_t reserved{};
    std::array<uint8_t, kConsoleTransmitRequestBytes> bytes{};
};
static_assert(sizeof(ConsoleTransmitRequest) == 64);
static_assert(std::is_trivially_copyable_v<ConsoleTransmitRequest>);

// Version 2 preserves the 64-byte ABI while selecting a Digi003 MIDI stream.
struct ConsoleTransmitRequestWithPort {
    uint32_t version{kConsoleTransmitVersionWithPort};
    uint32_t length{};
    uint32_t flags{};
    uint32_t streamIndex{kConsoleControlStreamIndex};
    std::array<uint8_t, kConsoleTransmitRequestBytes> bytes{};
};
static_assert(sizeof(ConsoleTransmitRequestWithPort) == 64);
static_assert(std::is_trivially_copyable_v<ConsoleTransmitRequestWithPort>);

struct ConsoleTransmitStatus {
    uint32_t version{kConsoleTransmitVersion};
    uint32_t pendingBytes{};
    uint64_t acceptedBytes{};
    uint64_t sentBytes{};
    uint64_t sentWords{};
    uint64_t rejectedRequests{};
    uint64_t clearedBytes{};
    uint64_t contentionSkips{};
};
static_assert(sizeof(ConsoleTransmitStatus) == 56);

// Avid kext FW003DCLOutputProgram::ScheduleMidiPacket: label 0x80|n, bytes,
// then (stream index << 5)|n. Port 3 (Control) is stream index 7.
[[nodiscard]] constexpr uint32_t ConsoleTransmitWord(
    uint8_t first, uint8_t second, uint32_t count,
    uint8_t streamIndex = kConsoleControlStreamIndex) noexcept {
    if (count == 0 || count > 2 ||
        (streamIndex != kMidiPort1StreamIndex &&
         streamIndex != kMidiPort2StreamIndex &&
         streamIndex != kConsoleControlStreamIndex)) return 0x80000000U;
    return ((0x80U | count) << 24) | (uint32_t{first} << 16) |
        (count == 2 ? uint32_t{second} << 8 : 0U) |
        (uint32_t{streamIndex} << 5) | count;
}

class ConsoleTransmitQueue final {
public:
    static constexpr uint32_t kCapacity = 512;
    struct QueuedByte {
        uint8_t value{};
        uint8_t streamIndex{kConsoleControlStreamIndex};
    };

    static ConsoleTransmitQueue& Shared() noexcept {
        static constinit ConsoleTransmitQueue queue;
        return queue;
    }

    // All-or-nothing; never partially queues a request.
    [[nodiscard]] bool Enqueue(
        std::span<const uint8_t> bytes, bool clearFirst = false,
        uint8_t streamIndex = kConsoleControlStreamIndex) noexcept {
        if (streamIndex != kMidiPort1StreamIndex &&
            streamIndex != kMidiPort2StreamIndex &&
            streamIndex != kConsoleControlStreamIndex) return Reject();
        if (!Lock(1000)) return Reject();
        if (clearFirst) ClearLocked();
        if (bytes.size() > kCapacity - count_) {
            gate_.clear(std::memory_order_release);
            return Reject();
        }
        for (const auto byte : bytes) {
            storage_[(head_ + count_) % kCapacity] = {byte, streamIndex};
            ++count_;
        }
        accepted_ += bytes.size();
        gate_.clear(std::memory_order_release);
        return true;
    }

    void Clear() noexcept {
        if (!Lock(100000)) return;
        ClearLocked();
        gate_.clear(std::memory_order_release);
    }

    // Real-time side: never waits. Returns an empty-slot word when idle/contended.
    [[nodiscard]] uint32_t TakeWord(uint8_t& streamIndex) noexcept {
        if (gate_.test_and_set(std::memory_order_acquire)) {
            contention_.fetch_add(1, std::memory_order_relaxed);
            return 0x80000000U;
        }
        streamIndex = kConsoleControlStreamIndex;
        const uint32_t word = TakeWordLocked(streamIndex);
        gate_.clear(std::memory_order_release);
        return word;
    }

    [[nodiscard]] uint32_t TakeWord(
        uint8_t dbc, uint8_t frames, uint8_t& streamIndex, uint8_t& frame) noexcept {
        if (gate_.test_and_set(std::memory_order_acquire)) {
            contention_.fetch_add(1, std::memory_order_relaxed);
            return 0x80000000U;
        }
        streamIndex = kConsoleControlStreamIndex;
        frame = 0;
        if (!count_) {
            gate_.clear(std::memory_order_release);
            return 0x80000000U;
        }
        streamIndex = storage_[head_].streamIndex;
        const uint8_t portPosition =
            streamIndex == kConsoleControlStreamIndex ? 2 : streamIndex;
        frame = static_cast<uint8_t>((portPosition + 8U - (dbc & 7U)) & 7U);
        if (frame >= frames) {
            gate_.clear(std::memory_order_release);
            return 0x80000000U;
        }
        const uint32_t word = TakeWordLocked(streamIndex);
        gate_.clear(std::memory_order_release);
        return word;
    }

    [[nodiscard]] bool Snapshot(ConsoleTransmitStatus& status) noexcept {
        if (!Lock(1000)) return false;
        status = {};
        status.pendingBytes = count_;
        status.acceptedBytes = accepted_;
        status.sentBytes = sentBytes_;
        status.sentWords = sentWords_;
        status.rejectedRequests = rejected_.load(std::memory_order_relaxed);
        status.clearedBytes = cleared_;
        status.contentionSkips = contention_.load(std::memory_order_relaxed);
        gate_.clear(std::memory_order_release);
        return true;
    }

private:
    [[nodiscard]] uint32_t TakeWordLocked(uint8_t& streamIndex) noexcept {
        if (!count_) return 0x80000000U;
        streamIndex = storage_[head_].streamIndex;
        uint32_t n = count_ < 2 ? count_ : 2;
        if (n == 2 && storage_[(head_ + 1) % kCapacity].streamIndex != streamIndex) n = 1;
        const uint32_t word = ConsoleTransmitWord(
            storage_[head_].value,
            n == 2 ? storage_[(head_ + 1) % kCapacity].value : 0,
            n, streamIndex);
        head_ = (head_ + n) % kCapacity;
        count_ -= n;
        sentBytes_ += n;
        ++sentWords_;
        return word;
    }

    [[nodiscard]] bool Lock(uint32_t attempts) noexcept {
        for (uint32_t i = 0; i < attempts; ++i) {
            if (!gate_.test_and_set(std::memory_order_acquire)) return true;
        }
        return false;
    }
    void ClearLocked() noexcept {
        cleared_ += count_;
        head_ = 0;
        count_ = 0;
    }
    [[nodiscard]] bool Reject() noexcept {
        rejected_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    std::atomic_flag gate_ = ATOMIC_FLAG_INIT;
    std::atomic<uint64_t> contention_{0};
    std::atomic<uint64_t> rejected_{0};
    uint32_t head_{0}, count_{0};
    uint64_t accepted_{0}, sentBytes_{0}, sentWords_{0}, cleared_{0};
    std::array<QueuedByte, kCapacity> storage_{};
};

} // namespace ASFW::Audio::Digi003
