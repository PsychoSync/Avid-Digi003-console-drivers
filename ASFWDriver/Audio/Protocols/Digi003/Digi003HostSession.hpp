// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (c) 2026 ASFireWire Project
// Private session composition using the GPL playback codec. See NOTICE.
#pragma once

#include "Digi003FamilyDriver.hpp"
#include "../../Wire/Digi003/Digi003PlaybackFifo.hpp"
#include "../../Wire/Digi003/Digi003TxPacketProducer.hpp"
#include "../../Wire/Digi003/Digi003RxPayloadCodec.hpp"
#include "../../Engine/Direct/Rx/RxAudioPacketProcessor.hpp"
#include "../../DriverKit/Runtime/DirectAudioBindingSource.hpp"

namespace ASFW::Audio::Digi003 {

// Explicit FamilyDriver binding, selected only by the experimental build policy.
// Control stages have one serialized owner, never the Default queue.
// TX, RX and SubmitPlayback each have one separate caller. Configure, BindHost,
// BeginPlayback and Stop require all three callers quiescent. CloseAdmission
// may race callbacks; close, stop host contexts, join, then Stop/unmap/destroy.
class Digi003HostSession final : public FamilyDriver {
public:
    Digi003HostSession(const Protocols::Ports::ProtocolRegisterIO& io,
                       Protocols::Ports::FireWireBusInfo& bus,
                       Digi003Notifications& notifications)
        : io_(io), bus_(bus), family_(io, bus, notifications), rx_(input_) {}

    ~Digi003HostSession() override { CloseAdmission(); }

    IOReturn BindHostStream(Runtime::IDirectAudioBindingSource* source) override {
        Runtime::DirectAudioBindingSnapshot snapshot{};
        if (configured_ || !source || !source->CopyDirectAudioBinding(snapshot) ||
            !snapshot.IsValidDuplex()) return Error("production binding unavailable", kIOReturnNotReady);
        const auto channels = PcmChannels(snapshot.sampleRateHz);
        if (!channels || snapshot.inputChannels != *channels || snapshot.outputChannels != *channels)
            return Error("production binding geometry mismatch", kIOReturnBadArgument);
        Runtime::AudioGraphBinding binding{};
        binding.guid = io_.Route().guid;
        binding.sampleRateHz = snapshot.sampleRateHz;
        binding.control = snapshot.control;
        binding.deviceToHostAm824Slots = binding.hostToDeviceAm824Slots = *channels + 1U;
        binding.memory.inputBase = snapshot.inputBase;
        binding.memory.inputFrameCapacity = snapshot.inputFrames;
        binding.memory.inputChannels = snapshot.inputChannels;
        binding.memory.storage = Runtime::AudioSampleStorage::kFloat32Native;
        const auto status = BindHost(binding);
        if (status == kIOReturnSuccess) {
            productionSource_ = source;
            productionGeneration_ = snapshot.generation;
        }
        return status;
    }

    [[nodiscard]] IOReturn BindHost(const Runtime::AudioGraphBinding& binding) {
        if (configured_ || retired_.load(std::memory_order_acquire)) {
            return Error("bind requires stopped current session", kIOReturnNotReady);
        }
        const auto channels = PcmChannels(binding.sampleRateHz);
        if (!channels || binding.guid != io_.Route().guid || !binding.control ||
            !binding.HasInput() || binding.memory.inputChannels != *channels ||
            binding.deviceToHostAm824Slots != *channels + 1U ||
            binding.memory.storage != Runtime::AudioSampleStorage::kFloat32Native) {
            return Error("invalid host binding", kIOReturnBadArgument);
        }
        binding_ = binding;
        productionSource_ = nullptr;
        productionGeneration_ = 0;
        input_.Bind(&binding_);
        bound_ = true;
        return kIOReturnSuccess;
    }

    // Tokens are never reused by this instance. Every callback names its epoch.
    [[nodiscard]] uint64_t Epoch() const noexcept { return epoch_.load(std::memory_order_acquire); }
    [[nodiscard]] uint32_t SessionRate() const noexcept { return rate_.load(std::memory_order_acquire); }
    void CloseAdmission() noexcept { accepting_.store(false, std::memory_order_release); }
    void Retire() noexcept {
        retired_.store(true, std::memory_order_release);
        CloseAdmission();
    }

    [[nodiscard]] bool PacketsReady() const noexcept {
        if (productionSource_) {
            Runtime::DirectAudioBindingSnapshot snapshot{};
            return Current(Epoch()) && enabled_.load(std::memory_order_acquire) &&
                productionSource_->CopyDirectAudioBinding(snapshot) && snapshot.IsValidDuplex() &&
                snapshot.generation == productionGeneration_ &&
                snapshot.control->transmitTimingReady.load(std::memory_order_acquire) != 0 &&
                snapshot.control->rxSequenceReplay.IsEstablished() &&
                snapshot.control->inputProducedEndFrame.load(std::memory_order_acquire) != 0;
        }
        return Current(Epoch()) && enabled_.load(std::memory_order_acquire) &&
            completedEnd_.load(std::memory_order_acquire) != 0 &&
            receivedFrames_.load(std::memory_order_acquire) != 0;
    }

    [[nodiscard]] IOReturn AwaitPacketReadiness(uint32_t timeoutMs) {
        const auto epoch = Epoch();
        const auto deadline = Session::UptimeMilliseconds() + timeoutMs;
        for (;;) {
            if (!Current(epoch) || !enabled_.load(std::memory_order_acquire)) {
                return Error("packet readiness cancelled", kIOReturnNotReady);
            }
            if (PacketsReady()) return kIOReturnSuccess;
            if (Session::UptimeMilliseconds() >= deadline) return Error("packet readiness timeout", kIOReturnTimeout);
            IOSleep(1);
        }
    }

    [[nodiscard]] IOReturn BeginPlayback(uint64_t epoch) {
        if (!Current(epoch)) return Error("stale playback epoch", kIOReturnOffline);
        if (playback_.load(std::memory_order_acquire)) return Error("playback already attached", kIOReturnBusy);
        fifo_.Reset(tx_.NextFrame());
        playback_.store(true, std::memory_order_release);
        return kIOReturnSuccess;
    }
    [[nodiscard]] uint64_t NextPlaybackFrame() const noexcept { return tx_.NextFrame(); }

    [[nodiscard]] IOReturn SubmitPlayback(uint64_t epoch, const Amdtp::HostAudioBufferView& view) {
        if (!Current(epoch)) return Error("stale host write", kIOReturnOffline);
        if (!playback_.load(std::memory_order_acquire)) return Error("playback not attached", kIOReturnNotReady);
        const auto submitted = fifo_.Submit(view);
        if (!submitted) return Error("host handoff rejected", submitted.error() == PlaybackHandoffError::Full
            ? kIOReturnNoSpace : kIOReturnBadArgument);
        return kIOReturnSuccess;
    }

    [[nodiscard]] std::expected<Amdtp::PreparedTxPacket, IOReturn> Produce(
        uint64_t epoch, Amdtp::IAmdtpTxSlotProvider& provider, uint64_t packetIndex) {
        if (!Current(epoch)) return std::unexpected(Error("stale TX", kIOReturnOffline));
        std::array<float, Digi003TxPacketProducer::kMaximumPacketFrames *
            Digi003TxPacketProducer::kMaximumChannels> frames{};
        const auto count = tx_.NextFrameCount();
        const auto channels = tx_.Channels();
        Amdtp::HostAudioBufferView view{};
        const bool hasPlayback = playback_.load(std::memory_order_acquire);
        if (hasPlayback) {
            const auto peek = fifo_.Peek(tx_.NextFrame(), std::span(frames).first(count * channels));
            if (!peek) return std::unexpected(Error("playback not ready", kIOReturnNotReady));
            view = {frames.data(), tx_.NextFrame(), count, 0, channels};
        }
        const auto packet = tx_.Produce(provider, packetIndex, hasPlayback ? &view : nullptr);
        if (!packet) {
            if (packet.error() == PacketProduceError::PublishFailed ||
                packet.error() == PacketProduceError::RestartRequired ||
                packet.error() == PacketProduceError::CodecRejected ||
                packet.error() == PacketProduceError::PacketizerRejected) CloseAdmission();
            return std::unexpected(Error("packet production failed", kIOReturnError));
        }
        if (hasPlayback) fifo_.Release(count);
        publishedEnd_.store(tx_.NextPacket(), std::memory_order_release);
        return *packet;
    }

    // Completion cursor is exclusive and comes from the transport, not provider
    // admission. Call only for this epoch's actual completed packet range.
    [[nodiscard]] IOReturn ObserveTransmitCompletion(uint64_t epoch, uint64_t completedEnd) {
        if (!Current(epoch)) return Error("stale TX completion", kIOReturnOffline);
        if (completedEnd <= completedEnd_.load(std::memory_order_relaxed) ||
            completedEnd > publishedEnd_.load(std::memory_order_acquire)) {
            return Error("invalid TX completion cursor", kIOReturnBadArgument);
        }
        completedEnd_.store(completedEnd, std::memory_order_release);
        return kIOReturnSuccess;
    }

    [[nodiscard]] std::expected<AudioEngine::Direct::Rx::RxAudioPacketProcessorResult, IOReturn>
    Receive(uint64_t epoch, std::span<const uint8_t> packet) {
        if (!Current(epoch) || !enabled_.load(std::memory_order_acquire)) {
            return std::unexpected(Error("RX outside active epoch", kIOReturnOffline));
        }
        if (packet.size() > rxCodec_.MaximumReceivePacketBytes() ||
            rxFrame_ > UINT64_MAX - rxCodec_.MaximumFramesPerPacket()) {
            CloseAdmission();
            return std::unexpected(Error("capture range invalid", kIOReturnBadArgument));
        }
        // Check continuity before the processor can publish PCM.
        if (packet.size() >= 16) {
            uint32_t words[2]{};
            std::memcpy(words, packet.data() + 8, sizeof(words));
            const auto header = rxCodec_.DecodeHeader(words[0], words[1]);
            if (header && header->fdf != 0xff && packet.size() > 16 &&
                nextRxDbc_ && header->dataBlockCounter != *nextRxDbc_) {
                CloseAdmission();
                return std::unexpected(Error("capture DBC discontinuity", kIOReturnUnderrun));
            }
        }
        auto result = rx_.ProcessPacket(packet.data(), packet.size(), rxFrame_,
                                       binding_.memory.inputChannels, rxCodec_);
        if (result.status != AudioEngine::Direct::Rx::DirectRxWriteStatus::kAvailable) {
            CloseAdmission();
            return std::unexpected(Error("capture packet rejected", kIOReturnBadArgument));
        }
        if (result.framesDecoded != 0) {
            nextRxDbc_ = static_cast<uint8_t>(result.dbc + result.framesDecoded);
            rxFrame_ += result.framesDecoded;
            receivedFrames_.store(rxFrame_, std::memory_order_release);
        }
        return result;
    }

    void SetTeardownCancelToken(const std::atomic<bool>* cancel) noexcept override {
        cancel_ = cancel;
        family_.SetTeardownCancelToken(cancel);
    }
    IOReturn LoadGeometry() override { return family_.LoadGeometry(); }
    std::optional<AudioStreamRuntimeCaps> RuntimeCaps() const override { return family_.RuntimeCaps(); }
    ResourcePolicy GetResourcePolicy() const noexcept override { return family_.GetResourcePolicy(); }
    StopPolicy GetStopPolicy() const noexcept override { return family_.GetStopPolicy(); }
    IOReturn QuiesceBeforeHostStop() override {
        return family_.QuiesceBeforeHostStop();
    }
    std::optional<uint32_t> PostEnableDelayMs() const noexcept override { return family_.PostEnableDelayMs(); }
    std::expected<DuplexHealthResult, IOReturn> ReadHealth(uint32_t timeout) override {
        return family_.ReadHealth(timeout);
    }

    std::expected<DuplexPrepareResult, IOReturn> Configure(
        const AudioDuplexChannels& channels, const AudioClockConfig& clock) override {
        if (configured_ || retired_.load(std::memory_order_acquire) ||
            !bound_ || binding_.sampleRateHz != clock.sampleRateHz ||
            Epoch() == UINT64_MAX) {
            return std::unexpected(Error("session binding not ready", kIOReturnNotReady));
        }
        const auto node = bus_.GetLocalNodeID().value;
        if (node >= 63 || !tx_.Configure(clock.sampleRateHz, static_cast<uint8_t>(node)) ||
            !rxCodec_.Configure(clock.sampleRateHz) || !fifo_.Configure(tx_.Channels())) {
            return std::unexpected(Error("wire configuration rejected", kIOReturnUnsupported));
        }
        const auto prepared = family_.Configure(channels, clock);
        if (!prepared) return prepared;
        configured_ = true;
        rate_.store(clock.sampleRateHz, std::memory_order_release);
        playback_.store(false, std::memory_order_relaxed);
        enabled_.store(false, std::memory_order_relaxed);
        fifo_.Reset(0);
        publishedEnd_.store(0, std::memory_order_relaxed);
        completedEnd_.store(0, std::memory_order_relaxed);
        receivedFrames_.store(0, std::memory_order_relaxed);
        rxFrame_ = 0;
        nextRxDbc_.reset();
        binding_.control->inputProducedEndFrame.store(0, std::memory_order_relaxed);
        if (productionSource_) binding_.control->transmitTimingReady.store(0, std::memory_order_release);
        binding_.control->captureRingWriteFrame.store(0, std::memory_order_relaxed);
        binding_.control->captureRingReadFrame.store(0, std::memory_order_relaxed);
        epoch_.fetch_add(1, std::memory_order_release);
        accepting_.store(true, std::memory_order_release);
        return prepared;
    }
    std::expected<AudioDuplexChannels, IOReturn> AssignChannels(const AudioDuplexChannels& channels) override {
        const auto result = family_.AssignChannels(channels);
        if (!result) CloseAdmission();
        return result;
    }
    std::expected<DuplexStageResult, IOReturn> ArmDeviceRx() override {
        const auto result = family_.ArmDeviceRx();
        if (!result) CloseAdmission();
        return result;
    }
    std::expected<DuplexStageResult, IOReturn> ArmDeviceTxAndEnable() override {
        const auto result = family_.ArmDeviceTxAndEnable();
        if (result) enabled_.store(true, std::memory_order_release);
        else CloseAdmission();
        return result;
    }
    std::expected<DuplexConfirmResult, IOReturn> Confirm() override {
        const auto ready = AwaitPacketReadiness(1000);
        if (ready != kIOReturnSuccess) {
            CloseAdmission();
            return std::unexpected(ready);
        }
        const auto result = family_.Confirm();
        if (!result) CloseAdmission();
        return result;
    }
    std::expected<DuplexClockApplyResult, IOReturn> ApplyClockIdle(const AudioClockConfig& clock) override {
        return family_.ApplyClockIdle(clock);
    }
    IOReturn DisconnectPlayback() override { return Stop(); }
    IOReturn DisconnectCapture() override { return Stop(); }
    IOReturn BreakConnections() override { return Stop(); }
    IOReturn Stop() override {
        CloseAdmission();
        enabled_.store(false, std::memory_order_release);
        const auto status = family_.Stop();
        // Caller has already stopped/joined callbacks; release borrowed mapping.
        input_.Unbind();
        binding_ = {};
        bound_ = false;
        productionSource_ = nullptr;
        productionGeneration_ = 0;
        configured_ = false;
        rate_.store(0, std::memory_order_release);
        return status;
    }

private:
    [[nodiscard]] bool Current(uint64_t epoch) const noexcept {
        return epoch != 0 && epoch == Epoch() && accepting_.load(std::memory_order_acquire) &&
            !retired_.load(std::memory_order_acquire) &&
            (!cancel_ || !cancel_->load(std::memory_order_acquire)) &&
            io_.IsRouteCurrent() && bus_.GetGeneration() == io_.Generation();
    }
    static IOReturn Error(const char* operation, IOReturn status) {
        ASFW_LOG(Audio, "[Digi003Session] op=%{public}s kr=0x%08x", operation, status);
        return status;
    }

    Protocols::Ports::ProtocolRegisterIO io_;
    Protocols::Ports::FireWireBusInfo& bus_;
    Digi003FamilyDriver family_;
    Runtime::AudioGraphBinding binding_{};
    AudioEngine::Direct::DirectInputWriter input_;
    AudioEngine::Direct::Rx::RxAudioPacketProcessor rx_;
    Digi003RxPayloadCodec rxCodec_;
    Digi003TxPacketProducer tx_;
    Digi003PlaybackFifo fifo_;
    const std::atomic<bool>* cancel_{nullptr};
    std::atomic<uint64_t> epoch_{0}, publishedEnd_{0}, completedEnd_{0}, receivedFrames_{0};
    std::atomic<bool> accepting_{false}, enabled_{false}, playback_{false}, retired_{false};
    std::atomic<uint32_t> rate_{0};
    uint64_t rxFrame_{0};
    std::optional<uint8_t> nextRxDbc_;
    bool bound_{false}, configured_{false};
    Runtime::IDirectAudioBindingSource* productionSource_{nullptr};
    uint64_t productionGeneration_{0};
};

} // namespace ASFW::Audio::Digi003
