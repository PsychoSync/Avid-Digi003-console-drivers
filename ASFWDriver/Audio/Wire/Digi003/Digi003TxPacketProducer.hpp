// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (c) 2026 ASFireWire Project
// Private test path using the GPL DOT transform. See repository NOTICE.
#pragma once

#include "Digi003ConsoleTransmit.hpp"
#include "Digi003PlaybackCodec.hpp"
#include "../../Ports/IAmdtpTxSlotProvider.hpp"
#include "../AMDTP/AmdtpTxPacketizer.hpp"
#include "../AMDTP/PcmSlotCodec.hpp"
#include "../../../Logging/Logging.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace ASFW::Audio::Digi003 {

namespace Amdtp = ::ASFW::Protocols::Audio::AMDTP;

enum class PacketProduceError : uint8_t {
    NotConfigured, UnsupportedRate, InvalidNode, InvalidHostView,
    OutOfOrder, CounterOverflow, AcquireFailed, InvalidSlot, PacketizerRejected,
    CodecRejected, PublishFailed, RestartRequired,
    HostFramesNotReady,
    InvalidReplayFrames,
};

// Single producer, off the HAL IO thread. Reads stable caller-owned host frames,
// completes DOT in wire order, then publishes immutable packet bytes once.
// The provider must keep an acquired slot private until PublishSlot. Never use
// this alongside the generic exposed-packet RT writer for the same stream.
// Configure/Reset require stopped/drained transport. Join the producer before
// detaching the provider or host memory; it retains neither between calls.
class Digi003TxPacketProducer final {
public:
    static constexpr uint32_t kMaximumPacketFrames = 13;
    static constexpr uint32_t kMaximumChannels = 18;
    static constexpr uint32_t kMaximumPacketBytes = 8U + 13U * 11U * 4U;

    [[nodiscard]] static constexpr uint32_t MaximumFrames(uint32_t rate) noexcept {
        return (rate + 7999U) / 8000U + 1U;
    }

    Digi003TxPacketProducer() = default;
    Digi003TxPacketProducer(const Digi003TxPacketProducer&) = delete;
    Digi003TxPacketProducer& operator=(const Digi003TxPacketProducer&) = delete;

    [[nodiscard]] std::expected<void, PacketProduceError> Configure(
        uint32_t rate, uint8_t sourceNode) noexcept {
        const auto channels = PcmChannels(rate);
        const auto geometry = Encoding::AmdtpRateGeometryForSampleRate(rate);
        if (!channels || !geometry) return Failure(PacketProduceError::UnsupportedRate);
        if (sourceNode >= 63U) return Failure(PacketProduceError::InvalidNode);
        Amdtp::AmdtpStreamConfig config{.sampleRate = rate,
            .streamMode = Amdtp::StreamMode::NonBlocking, .sid = sourceNode,
            .dbs = static_cast<uint8_t>(*channels + 1U),
            .pcmChannels = static_cast<uint8_t>(*channels), .midiSlots = 1,
            .framesPerDataPacket = static_cast<uint8_t>(MaximumFrames(rate)),
            .maxPacketBytes = kMaximumPacketBytes};
        // All payload defaults are replaced before publication. No exposed
        // timeline is used: only the neutral slot-provider sees final packets.
        packetizer_.BindTimeline(&unexposedTimeline_);
        if (!packetizer_.Configure(config, {})) return Failure(PacketProduceError::PacketizerRejected);
        if (!codec_.Configure(rate)) return Failure(PacketProduceError::CodecRejected);
        channels_ = *channels;
        configured_ = true;
        Reset();
        return {};
    }

    // Caller has stopped/drained publication and retired all prior slots.
    void Reset(uint64_t firstPacket = 0, uint64_t firstFrame = 0, uint8_t dbc = 0) noexcept {
        packetizer_.Reset(dbc);
        codec_.Reset();
        nextPacket_ = firstPacket;
        nextFrame_ = firstFrame;
        faulted_ = false;
        published_ = 0;
        consoleCooldown_ = 0;
    }

    // Optional console-port byte source, drained into the data block at port
    // position 2 of at most one packet in every kConsoleTransmitPacketSpacing.
    void AttachConsoleTransmit(ConsoleTransmitQueue* queue) noexcept { console_ = queue; }

    [[nodiscard]] uint32_t NextFrameCount() const noexcept {
        return configured_ && !faulted_ ? packetizer_.CurrentCycleDataFrames() : 0U;
    }
    [[nodiscard]] uint64_t NextPacket() const noexcept { return nextPacket_; }
    [[nodiscard]] uint64_t NextFrame() const noexcept { return nextFrame_; }
    [[nodiscard]] uint64_t PublishedPackets() const noexcept { return published_; }
    [[nodiscard]] uint32_t Channels() const noexcept { return channels_; }

    // null host = reference no-PCM literal silence (DOT state is preserved).
    // Host view is exactly this packet's scheduled frame window, not a future
    // range to be rewritten. Retryable failures publish nothing and advance no
    // state. After uncertain provider publication, Reset is mandatory.
    [[nodiscard]] std::expected<Amdtp::PreparedTxPacket, PacketProduceError> Produce(
        Amdtp::IAmdtpTxSlotProvider& provider, uint64_t packetIndex,
        const Amdtp::HostAudioBufferView* host = nullptr,
        std::optional<uint32_t> replayFrames = std::nullopt) noexcept {
        if (!configured_) return Failure(PacketProduceError::NotConfigured);
        if (faulted_) return Failure(PacketProduceError::RestartRequired);
        if (packetIndex != nextPacket_) return Failure(PacketProduceError::OutOfOrder);
        const uint32_t frames = replayFrames.value_or(NextFrameCount());
        if (frames > MaximumFrames(packetizer_.StreamConfig().sampleRate)) {
            return Failure(PacketProduceError::InvalidReplayFrames);
        }
        if (nextPacket_ == UINT64_MAX || nextFrame_ > UINT64_MAX - frames) {
            return Failure(PacketProduceError::CounterOverflow);
        }
        if (host && (!host->interleavedFloat32 || host->channels == 0 ||
                     host->firstFrame != nextFrame_ || host->frameCount != frames ||
                     (host->frameCapacity != 0 && host->frameCapacity < frames) ||
                     std::max<uint64_t>(host->frameCapacity, frames) >
                         SIZE_MAX / sizeof(float) / host->channels)) {
            return Failure(PacketProduceError::InvalidHostView);
        }

        Amdtp::TxPacketSlotView destination{};
        if (!provider.AcquireWritableSlot(packetIndex, destination)) {
            return Failure(PacketProduceError::AcquireFailed);
        }
        const uint32_t packetBytes = 8U + frames * (channels_ + 1U) * 4U;
        if (!destination.bytes || destination.packetIndex != packetIndex ||
            destination.capacityBytes < packetBytes) {
            return Failure(PacketProduceError::InvalidSlot);
        }
        std::array<uint8_t, kMaximumPacketBytes> bytes{};
        Amdtp::TxPacketSlotView scratch{packetIndex, bytes.data(), kMaximumPacketBytes};
        Amdtp::PreparedTxPacket packet{};
        const Amdtp::TxPresentationPlan plan{.cycleOrdinal = packetIndex,
            .firstAudioFrame = nextFrame_, .frameCount = frames,
            .disposition = frames ? Amdtp::AmdtpPacketDisposition::Data
                                  : Amdtp::AmdtpPacketDisposition::NoData};
        // SYT-unaware: never attach a synthesized presentation timestamp.
        if (!packetizer_.PrepareNextPacket(scratch, {}, plan, packet)) {
            faulted_ = true;
            return Failure(PacketProduceError::PacketizerRejected);
        }
        auto candidateCodec = codec_;
        std::expected<void, PlaybackEncodeError> encoded;
        auto payload = std::span(bytes).subspan(8, packetBytes - 8U);
        if (host) {
            std::array<int32_t, kMaximumPacketFrames * kMaximumChannels> samples{};
            for (uint32_t frame = 0; frame < frames; ++frame) {
                const uint64_t sourceFrame = host->frameCapacity
                    ? (nextFrame_ + frame) % host->frameCapacity : frame;
                const auto* source = host->interleavedFloat32 + sourceFrame * host->channels;
                for (uint32_t channel = 0; channel < channels_; ++channel) {
                    const float sample = channel < host->channels ? source[channel] : 0.0f;
                    samples[frame * channels_ + channel] = Amdtp::PcmSlotCodec::Float32ToSigned24(
                        sample == sample ? sample : 0.0f);
                }
            }
            encoded = candidateCodec.EncodeFrames(std::span(samples).first(frames * channels_), frames, payload);
        } else {
            encoded = candidateCodec.EncodeSilence(frames, payload);
        }
        if (!encoded) {
            faulted_ = true;
            return Failure(PacketProduceError::CodecRejected);
        }
        // MIDI bytes taken here are lost if publication then fails; that
        // failure faults the stream and requires a restart anyway. Port stream
        // tags and DBC positions follow Avid/Linux's three-port mapping.
        bool consoleSent = false;
        if (frames && console_ && consoleCooldown_ == 0) {
            uint8_t streamIndex{};
            uint8_t consoleBlock{};
            const uint32_t word = console_->TakeWord(
                packet.dbc, static_cast<uint8_t>(frames), streamIndex, consoleBlock);
            if (word != 0x80000000U) {
                FW::WriteBE32(bytes.data() + 8U + consoleBlock * (channels_ + 1U) * 4U, word);
                consoleSent = true;
            }
        }
        std::memcpy(destination.bytes, bytes.data(), packet.byteCount);
        if (!provider.PublishSlot(packet)) {
            faulted_ = true; // Admission failure may be uncertain: do not guess rollback.
            return Failure(PacketProduceError::PublishFailed);
        }
        if (consoleSent) consoleCooldown_ = kConsoleTransmitPacketSpacing - 1U;
        else if (consoleCooldown_) --consoleCooldown_;
        codec_ = candidateCodec;
        ++nextPacket_;
        nextFrame_ += frames;
        ++published_;
        return packet;
    }

private:
    [[nodiscard]] static std::unexpected<PacketProduceError> Failure(PacketProduceError error) noexcept {
        ASFW_LOG(Audio, "[Digi003TX] failure=%u", static_cast<unsigned>(error));
        return std::unexpected(error);
    }

    Amdtp::AmdtpPacketTimeline unexposedTimeline_;
    Amdtp::AmdtpTxPacketizer packetizer_;
    Digi003PlaybackCodec codec_;
    ConsoleTransmitQueue* console_{nullptr};
    uint32_t consoleCooldown_{0};
    uint64_t nextPacket_{0}, nextFrame_{0}, published_{0};
    uint32_t channels_{0};
    bool configured_{false}, faulted_{false};
};

} // namespace ASFW::Audio::Digi003
