// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 ASFireWire Project
#pragma once

#include "../AMDTP/AmdtpTypes.hpp"
#include "../../../Logging/Logging.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <expected>
#include <limits>
#include <span>

namespace ASFW::Audio::Digi003 {

enum class PlaybackHandoffError : uint8_t { InvalidView, OutOfOrder, Full, Empty, Overflow };

// One HAL writer / one packet producer. Owned samples cannot be overwritten
// until Release; rejected writes change no samples or cursors. Reset is quiescent.
template<uint32_t Capacity = 1024>
class Digi003PlaybackQueue final {
public:
    static constexpr uint32_t kCapacity = Capacity;
    static constexpr uint32_t kChannels = 18;
    using Frame = std::array<float, kChannels>;

    [[nodiscard]] std::expected<void, PlaybackHandoffError> Configure(uint32_t channels) noexcept {
        if (channels != 10 && channels != kChannels) return Failure(PlaybackHandoffError::InvalidView);
        channels_ = channels;
        Reset(0);
        return {};
    }

    void Reset(uint64_t firstFrame) noexcept {
        read_.store(firstFrame, std::memory_order_relaxed);
        written_.store(firstFrame, std::memory_order_relaxed);
    }

    // Build-51 experiment. CoreAudio clients with a buffer size that does not
    // divide the device IO size (Cog: 882 on a 512 device) produce one short
    // WriteEnd per LCM(client, device) frames whose start skips ahead; the
    // skipped frames were zero-filled and clicked. When enabled, a forward gap
    // is first recovered from the HAL ring if both edges join smoothly
    // (fresh mix), else faded out/in instead of a hard PCM-zero cut.
    void SetGapRecovery(bool enabled) noexcept { gapRecovery_ = enabled; }
    [[nodiscard]] uint64_t GapsRecovered() const noexcept {
        return gapsRecovered_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] uint64_t GapsFaded() const noexcept {
        return gapsFaded_.load(std::memory_order_relaxed);
    }
    static constexpr uint32_t kGapFadeOutFrames = 64;
    static constexpr uint32_t kGapFadeInFrames = 32;
    static constexpr float kGapEdgeFloor = 0.02f;
    static constexpr float kGapEdgeSlopeFactor = 8.0f;

    [[nodiscard]] std::expected<void, PlaybackHandoffError> Submit(
        const Protocols::Audio::AMDTP::HostAudioBufferView& view) noexcept {
        return Submit(view, false);
    }

    // HAL timestamps need not be contiguous: preserve published samples,
    // append only new frames, and represent bounded forward gaps as PCM zero.
    [[nodiscard]] std::expected<void, PlaybackHandoffError> SubmitTimeline(
        const Protocols::Audio::AMDTP::HostAudioBufferView& view) noexcept {
        return Submit(view, true);
    }

private:
    [[nodiscard]] std::expected<void, PlaybackHandoffError> Submit(
        const Protocols::Audio::AMDTP::HostAudioBufferView& view,
        bool allowDiscontinuity) noexcept {
        if (!view.interleavedFloat32 || view.channels == 0 || view.frameCount == 0 ||
            view.frameCount > kCapacity ||
            (view.frameCapacity != 0 && view.frameCount > view.frameCapacity) ||
            std::max<uint64_t>(view.frameCapacity, view.frameCount) >
                SIZE_MAX / sizeof(float) / view.channels) {
            return Failure(PlaybackHandoffError::InvalidView);
        }
        const auto written = written_.load(std::memory_order_relaxed);
        const auto read = read_.load(std::memory_order_acquire);
        if (!allowDiscontinuity && view.firstFrame != written) {
            return Failure(PlaybackHandoffError::OutOfOrder);
        }
        if (view.firstFrame > UINT64_MAX - view.frameCount) {
            return Failure(PlaybackHandoffError::Overflow);
        }
        const auto end = view.firstFrame + view.frameCount;
        if (allowDiscontinuity && end <= written) {
            ASFW_LOG(Audio, "[Digi003Handoff] stale HAL range first=%llu end=%llu written=%llu",
                     view.firstFrame, end, written);
            return {};
        }
        const auto append = end - written;
        if (append > kCapacity || written - read > kCapacity - append) {
            ASFW_LOG_ERROR(Audio, "[Digi003Handoff] capacity first=%llu end=%llu written=%llu read=%llu capacity=%u",
                           view.firstFrame, end, written, read, kCapacity);
            return Failure(PlaybackHandoffError::Full);
        }
        const uint64_t gap = view.firstFrame > written ? view.firstFrame - written : 0;
        const auto copyChannels = std::min(channels_, view.channels);
        const auto ringFrame = [&](uint64_t frame) noexcept {
            return view.interleavedFloat32 + (frame % view.frameCapacity) * view.channels;
        };
        Frame previous{};
        bool recovered = false;
        bool faded = false;
        float startJump = 0.0f, endJump = 0.0f, threshold = 0.0f;
        if (allowDiscontinuity && gapRecovery_ && gap != 0 && written != 0) {
            previous = frames_[(written - 1) % kCapacity];
            faded = true;
            if (view.frameCapacity != 0 && gap + view.frameCount <= view.frameCapacity) {
                float slope = 0.0f;
                const auto* gapStart = ringFrame(written);
                const auto* gapLast = ringFrame(view.firstFrame - 1);
                const auto* fresh = ringFrame(view.firstFrame);
                const auto* freshNext = view.frameCount > 1 ? ringFrame(view.firstFrame + 1) : nullptr;
                const Frame* older = written >= 2 ? &frames_[(written - 2) % kCapacity] : nullptr;
                for (uint32_t channel = 0; channel < copyChannels; ++channel) {
                    startJump = std::max(startJump, Magnitude(previous[channel] - gapStart[channel]));
                    endJump = std::max(endJump, Magnitude(gapLast[channel] - fresh[channel]));
                    if (freshNext) slope = std::max(slope, Magnitude(fresh[channel] - freshNext[channel]));
                    if (older) slope = std::max(slope, Magnitude((*older)[channel] - previous[channel]));
                }
                threshold = std::max(kGapEdgeFloor, kGapEdgeSlopeFactor * slope);
                recovered = startJump <= threshold && endJump <= threshold;
                faded = !recovered;
            }
        }
        const auto fadeOut = static_cast<uint64_t>(std::min<uint64_t>(gap, kGapFadeOutFrames));
        for (uint64_t frame = written; frame < end; ++frame) {
            auto& target = frames_[frame % kCapacity];
            if (frame < view.firstFrame) {
                if (recovered) {
                    const auto* source = ringFrame(frame);
                    for (uint32_t channel = 0; channel < channels_; ++channel) {
                        target[channel] = channel < view.channels ? source[channel] : 0.0f;
                    }
                } else if (faded && frame - written < fadeOut) {
                    const float gain = 1.0f - static_cast<float>(frame - written + 1) /
                        static_cast<float>(fadeOut + 1);
                    for (uint32_t channel = 0; channel < channels_; ++channel) {
                        target[channel] = previous[channel] * gain;
                    }
                } else {
                    target.fill(0.0f);
                }
                continue;
            }
            const auto sourceIndex = view.frameCapacity
                ? frame % view.frameCapacity : frame - view.firstFrame;
            const auto* source = view.interleavedFloat32 + sourceIndex * view.channels;
            const auto offset = frame - view.firstFrame;
            const float gain = faded && offset < kGapFadeInFrames
                ? static_cast<float>(offset + 1) / static_cast<float>(kGapFadeInFrames + 1)
                : 1.0f;
            for (uint32_t channel = 0; channel < channels_; ++channel) {
                target[channel] = channel < view.channels ? source[channel] * gain : 0.0f;
            }
        }
        written_.store(end, std::memory_order_release);
        if (recovered) gapsRecovered_.fetch_add(1, std::memory_order_relaxed);
        if (faded) gapsFaded_.fetch_add(1, std::memory_order_relaxed);
        if (allowDiscontinuity && view.firstFrame != written) {
            ASFW_LOG(Audio, "[Digi003Handoff] HAL discontinuity first=%llu expected=%llu end=%llu gap=%llu overlap=%llu "
                     "repair=%{public}s startJump=%d endJump=%d threshold=%d recovered=%llu faded=%llu",
                     view.firstFrame, written, end, gap,
                     view.firstFrame < written ? written - view.firstFrame : 0ULL,
                     recovered ? "ring" : (faded ? "fade" : "zero"),
                     static_cast<int>(startJump * 1.0e6f), static_cast<int>(endJump * 1.0e6f),
                     static_cast<int>(threshold * 1.0e6f),
                     gapsRecovered_.load(std::memory_order_relaxed),
                     gapsFaded_.load(std::memory_order_relaxed));
        }
        return {};
    }

public:
    [[nodiscard]] uint64_t WrittenFrame() const noexcept {
        return written_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::expected<void, PlaybackHandoffError> Peek(
        uint64_t firstFrame, std::span<float> output, bool reportEmpty = true) const noexcept {
        const auto read = read_.load(std::memory_order_relaxed);
        if (firstFrame != read) return Failure(PlaybackHandoffError::OutOfOrder);
        if (output.empty() || output.size() % channels_ != 0 || output.size() / channels_ > kCapacity) {
            return Failure(PlaybackHandoffError::InvalidView);
        }
        const auto count = output.size() / channels_;
        const auto written = written_.load(std::memory_order_acquire);
        if (count > written - read) {
            return reportEmpty ? Failure(PlaybackHandoffError::Empty)
                               : std::unexpected(PlaybackHandoffError::Empty);
        }
        for (size_t frame = 0; frame < count; ++frame) {
            const auto& source = frames_[(read + frame) % kCapacity];
            std::copy_n(source.begin(), channels_, output.subspan(frame * channels_, channels_).begin());
        }
        return {};
    }

    // Only release a previously peeked range, after successful slot publication.
    void Release(uint32_t frames) noexcept {
        read_.store(read_.load(std::memory_order_relaxed) + frames, std::memory_order_release);
    }

private:
    [[nodiscard]] static constexpr float Magnitude(float value) noexcept {
        return value < 0.0f ? -value : value;
    }
    [[nodiscard]] static std::unexpected<PlaybackHandoffError> Failure(PlaybackHandoffError error) noexcept {
        ASFW_LOG(Audio, "[Digi003Handoff] failure=%u", static_cast<unsigned>(error));
        return std::unexpected(error);
    }
    std::array<Frame, kCapacity> frames_{};
    uint32_t channels_{kChannels};
    bool gapRecovery_{false};
    std::atomic<uint64_t> gapsRecovered_{0}, gapsFaded_{0};
    std::atomic<uint64_t> read_{0}, written_{0};
};
using Digi003PlaybackFifo = Digi003PlaybackQueue<>;

} // namespace ASFW::Audio::Digi003
