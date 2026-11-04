// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

namespace ASFW::Audio::Digi003 {

inline constexpr uint32_t kConsoleCaptureSelector = 1018;
inline constexpr uint32_t kConsoleCaptureVersion = 1;
inline constexpr uint32_t kConsoleCapturePageRecords = 24;

// Local user-client ABI. Words are numeric big-endian wire values, not MIDI.
struct ConsoleSlotRecord {
    uint64_t sequence{};
    uint64_t streamToken{};
    uint64_t bindingGeneration{};
    uint64_t timelineEpoch{};
    uint64_t sampleFrame{};
    uint64_t drainHostTicks{};
    uint32_t drainCycleTimer{};
    uint32_t descriptorIndex{};
    uint32_t sampleRate{};
    uint16_t receiveTimestamp{};
    uint8_t dbc{};
    uint8_t frames{};
    std::array<uint32_t, 16> words{};
};
static_assert(sizeof(ConsoleSlotRecord) == 128);
static_assert(std::is_trivially_copyable_v<ConsoleSlotRecord>);

struct ConsoleCaptureRequest {
    uint32_t version{kConsoleCaptureVersion};
    uint32_t reserved{};
    uint64_t afterSequence{};
};

struct ConsoleCapturePage {
    uint32_t version{kConsoleCaptureVersion};
    uint32_t recordCount{};
    uint64_t oldestSequence{};
    uint64_t latestSequence{};
    uint64_t nextSequence{};
    uint64_t overwritten{};
    uint64_t contentionDrops{};
    std::array<ConsoleSlotRecord, kConsoleCapturePageRecords> records{};
};
static_assert(sizeof(ConsoleCapturePage) == 3120);

class ConsoleCaptureRing final {
public:
    static constexpr uint32_t kCapacity = 4096;

    static ConsoleCaptureRing& Shared() noexcept {
        static constinit ConsoleCaptureRing ring;
        return ring;
    }

    // The producer never waits for readers and never formats, allocates or logs.
    void Record(ConsoleSlotRecord record) noexcept {
        if (gate_.test_and_set(std::memory_order_acquire)) {
            contentionDrops_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        record.sequence = ++latest_;
        records_[(latest_ - 1) % kCapacity] = record;
        gate_.clear(std::memory_order_release);
    }

    // Non-destructive cursor query: independent readers cannot steal records.
    [[nodiscard]] bool Query(uint64_t after, ConsoleCapturePage& page) noexcept {
        if (gate_.test_and_set(std::memory_order_acquire)) return false;
        page = {};
        page.latestSequence = latest_;
        page.oldestSequence = latest_ > kCapacity ? latest_ - kCapacity + 1 : 1;
        page.overwritten = latest_ > kCapacity ? latest_ - kCapacity : 0;
        page.contentionDrops = contentionDrops_.load(std::memory_order_relaxed);
        page.nextSequence = after;
        if (after < latest_) {
            uint64_t sequence = after < page.oldestSequence
                ? page.oldestSequence : after + 1;
            while (sequence <= latest_ && page.recordCount < kConsoleCapturePageRecords) {
                page.records[page.recordCount++] = records_[(sequence - 1) % kCapacity];
                page.nextSequence = sequence++;
            }
        }
        gate_.clear(std::memory_order_release);
        return true;
    }

private:
    std::atomic_flag gate_ = ATOMIC_FLAG_INIT;
    std::atomic<uint64_t> contentionDrops_{0};
    uint64_t latest_{0};
    std::array<ConsoleSlotRecord, kCapacity> records_{};
};

// Only accepted Digi packets reach this seam. Still enforce bounds locally so
// this observer can never read a PCM slot or beyond the completed descriptor.
[[nodiscard]] inline bool CaptureConsoleSlots(
    ConsoleCaptureRing& ring, ConsoleSlotRecord record,
    std::span<const uint8_t> packet, uint32_t channels) noexcept {
    const uint32_t expectedChannels =
        record.sampleRate == 44100 || record.sampleRate == 48000 ? 18 :
        record.sampleRate == 88200 || record.sampleRate == 96000 ? 10 : 0;
    const uint32_t maximumFrames = channels == 18 ? 8 : 16;
    if (!expectedChannels || channels != expectedChannels || record.frames == 0 ||
        record.frames > maximumFrames ||
        packet.size() != 16U + record.frames * (channels + 1U) * 4U) return false;
    for (uint32_t frame = 0; frame < record.frames; ++frame) {
        const auto* word = packet.data() + 16 + frame * (channels + 1U) * 4;
        record.words[frame] = (uint32_t{word[0]} << 24) | (uint32_t{word[1]} << 16) |
            (uint32_t{word[2]} << 8) | word[3];
    }
    ring.Record(record);
    return true;
}

} // namespace ASFW::Audio::Digi003
