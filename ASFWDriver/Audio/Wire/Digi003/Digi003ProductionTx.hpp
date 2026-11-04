// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (c) 2026 ASFireWire Project
// Private experimental ordered ADK production path. See NOTICE.
#pragma once

#include "Digi003PlaybackFifo.hpp"
#include "../../Protocols/Digi003/Digi003BuildPolicy.hpp"
#include "Digi003TxPacketProducer.hpp"
#include "../AMDTP/RxSequenceReplay.hpp"

namespace ASFW::Audio::Digi003 {

// Linux digi00x-stream.c:384 enables on-the-fly replay; amdtp-stream.c:506-558
// caches/replays data-block counts, not RX DBC or audio-frame origins.
class Digi003ReplayCadence final {
public:
    std::expected<uint32_t, PacketProduceError> Preview(
        const Runtime::RxSequenceReplayState& replay, uint32_t nominal,
        uint32_t maximum) noexcept {
        if (!pending_) {
            Runtime::RxSequenceEntry entry{};
            Runtime::RxSequenceReplayReadDiagnostic diagnostic{};
            if (reader_.IsActive() && reader_.TryRead(replay, entry, &diagnostic)) {
                replayed_ = true;
            } else {
                failure_ = reader_.IsActive() ? diagnostic.failure
                    : Runtime::RxSequenceReplayReadFailure::kReaderInactive;
                if (!reader_.IsActive() ||
                    failure_ == Runtime::RxSequenceReplayReadFailure::kEpochChanged ||
                    failure_ == Runtime::RxSequenceReplayReadFailure::kHistoryOverwritten) {
                    reader_.Reset();
                    if (reader_.Begin(replay)) {
                        ++anchors_;
                        replayed_ = reader_.TryRead(replay, entry, &diagnostic);
                        failure_ = diagnostic.failure;
                    }
                }
            }
            if (replayed_) failure_ = Runtime::RxSequenceReplayReadFailure::kNone;
            pending_ = replayed_ ? entry.dataBlocks : nominal;
        }
        const uint32_t frames = *pending_;
        if (frames > maximum) {
            ASFW_LOG_ERROR(Audio, "[DigiTxClock] invalid blocks=%u max=%u cursor=%llu",
                           frames, maximum, reader_.NextCursor());
            return std::unexpected(PacketProduceError::InvalidReplayFrames);
        }
        return frames;
    }
    void Commit() noexcept {
        if (replayed_) ++replayedPackets_;
        else ++nominalPackets_;
        pending_.reset();
        replayed_ = false;
    }
    uint64_t ReplayedPackets() const noexcept { return replayedPackets_; }
    uint64_t NominalPackets() const noexcept { return nominalPackets_; }
    uint64_t Anchors() const noexcept { return anchors_; }
    uint64_t Cursor() const noexcept { return reader_.NextCursor(); }
    Runtime::RxSequenceReplayReadFailure Failure() const noexcept { return failure_; }
private:
    Runtime::RxSequenceReplayReader reader_;
    std::optional<uint32_t> pending_;
    Runtime::RxSequenceReplayReadFailure failure_{Runtime::RxSequenceReplayReadFailure::kReaderInactive};
    uint64_t replayedPackets_{0}, nominalPackets_{0}, anchors_{0};
    bool replayed_{false};
};

// Owned exclusively by ADK: one HAL writer, one preparation-queue reader.
// Construction/destruction/configuration require both callbacks joined.
// The first write publishes its absolute HAL frame origin; wire pre-roll is
// literal DATA silence, never an invented SYT or a late-mutated packet.
class Digi003ProductionTx final {
public:
    bool Configure(uint32_t rate, uint8_t sid) noexcept {
        submitted_.store(false, std::memory_order_relaxed);
        firstWrite_ = true;
        consuming_ = false;
        cadence_ = {};
        waits_ = 0;
        rate_ = rate;
        if (!producer_.Configure(rate, sid)) return false;
        // Never replay bytes queued for an earlier stream/rate.
        ConsoleTransmitQueue::Shared().Clear();
        producer_.AttachConsoleTransmit(&ConsoleTransmitQueue::Shared());
        if (!queue_.Configure(producer_.Channels())) return false;
        queue_.SetGapRecovery(kTxGapRecoveryEnabled);
        return true;
    }
    std::expected<void, PlaybackHandoffError> Submit(
        const Protocols::Audio::AMDTP::HostAudioBufferView& view) noexcept {
        if (firstWrite_) queue_.Reset(view.firstFrame);
        const auto status = queue_.SubmitTimeline(view);
        if (!status) return status;
        if (firstWrite_) {
            firstFrame_ = view.firstFrame;
            firstWrite_ = false;
            submitted_.store(true, std::memory_order_release);
        }
        return {};
    }
    std::expected<Protocols::Audio::AMDTP::PreparedTxPacket, PacketProduceError> Produce(
        Protocols::Audio::AMDTP::IAmdtpTxSlotProvider& provider, uint64_t packet,
        const Runtime::RxSequenceReplayState* replay = nullptr) noexcept {
        const auto first = producer_.NextFrame();
        auto count = producer_.NextFrameCount();
        std::optional<uint32_t> replayFrames;
        if (kTxRxCadenceEnabled && replay) {
            const auto planned = cadence_.Preview(
                *replay, count, Digi003TxPacketProducer::MaximumFrames(rate_));
            if (!planned) return std::unexpected(planned.error());
            count = *planned;
            replayFrames = count;
        }
        const auto channels = producer_.Channels();
        std::array<float, Digi003TxPacketProducer::kMaximumPacketFrames *
            Digi003TxPacketProducer::kMaximumChannels> samples{};
        Protocols::Audio::AMDTP::HostAudioBufferView view{samples.data(), first, count, 0, channels};
        uint32_t consume = 0;
        if (!consuming_ && submitted_.load(std::memory_order_acquire)) {
            readFrame_ = firstFrame_;
            consuming_ = true;
        }
        if (count && consuming_ && first + count > readFrame_) {
            if (readFrame_ < first) return std::unexpected(PacketProduceError::InvalidHostView);
            const auto prefix = static_cast<uint32_t>(readFrame_ - first);
            consume = count - prefix;
            const auto peek = queue_.Peek(
                readFrame_, std::span(samples).subspan(prefix * channels, consume * channels), false);
            if (!peek) {
                if (peek.error() == PlaybackHandoffError::Empty) {
                    ++waits_;
                    ASFW_LOG_RING_ONLY_RL(Audio, "digi-host-wait", 1000u,
                        ::ASFW::Logging::LogLevel::Warning,
                        "[DigiTxWait] packet=%llu frame=%llu count=%u written=%llu waits=%llu",
                        packet, readFrame_, consume, queue_.WrittenFrame(), waits_);
                }
                return std::unexpected(peek.error() == PlaybackHandoffError::Empty
                    ? PacketProduceError::HostFramesNotReady : PacketProduceError::InvalidHostView);
            }
        }
        const auto result = producer_.Produce(provider, packet, consume ? &view : nullptr, replayFrames);
        if (result && replayFrames) cadence_.Commit();
        if (result && consume) {
            queue_.Release(consume);
            readFrame_ += consume;
        }
        return result;
    }
    uint64_t NextPacket() const noexcept { return producer_.NextPacket(); }
    uint64_t NextFrame() const noexcept { return producer_.NextFrame(); }
    uint64_t WrittenFrame() const noexcept { return queue_.WrittenFrame(); }
    uint64_t HostWaits() const noexcept { return waits_; }
    const Digi003ReplayCadence& Cadence() const noexcept { return cadence_; }
private:
    Digi003TxPacketProducer producer_;
    Digi003PlaybackQueue<16384> queue_;
    Digi003ReplayCadence cadence_;
    std::atomic<bool> submitted_{false};
    uint64_t firstFrame_{0}, readFrame_{0};
    uint64_t waits_{0};
    uint32_t rate_{0};
    bool firstWrite_{true}, consuming_{false};
};
}
