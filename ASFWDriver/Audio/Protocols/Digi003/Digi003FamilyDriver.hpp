// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 ASFireWire Project
#pragma once

#include "Digi003DeviceControl.hpp"
#include "Digi003Notifications.hpp"
#include "Digi003StreamGeometry.hpp"
#include "../Duplex/FamilyDriver.hpp"
#include "../../Wire/Digi003/Digi003CaptureCodec.hpp"

namespace ASFW::Audio::Digi003 {

// Control-plane adapter composed by the default-off experimental host session.
// Calls/destruction/token changes are serialized off the completion queue.
// The notification handler and bus info must outlive this family.
class Digi003FamilyDriver final : public FamilyDriver {
public:
    Digi003FamilyDriver(const Protocols::Ports::ProtocolRegisterIO& io,
                        Protocols::Ports::FireWireBusInfo& busInfo,
                        Digi003Notifications& notifications)
        : io_(io), busInfo_(busInfo), notifications_(notifications), control_(io) {}

    ~Digi003FamilyDriver() override { CloseNotifications(); }

    void SetTeardownCancelToken(const std::atomic<bool>* cancel) noexcept override {
        cancel_ = cancel;
        control_.SetTeardownCancelToken(cancel);
    }

    [[nodiscard]] IOReturn LoadGeometry() override {
        if (const auto status = Admission(); status != kIOReturnSuccess) return Error("geometry", status);
        if (control_.CurrentState() != Digi003DeviceControl::State::Idle) {
            return Error("geometry requires idle", kIOReturnNotReady);
        }
        const auto clock = control_.InspectClock();
        if (!clock) return clock.error();
        caps_ = *MakeRuntimeCaps(clock->localRateHz);
        return kIOReturnSuccess;
    }

    [[nodiscard]] std::optional<AudioStreamRuntimeCaps> RuntimeCaps() const override {
        return io_.IsRouteCurrent() ? caps_ : std::nullopt;
    }

    [[nodiscard]] StopPolicy GetStopPolicy() const noexcept override {
        return {.stopHostContextsBeforeDevice = true,
                .quiesceDeviceBeforeHostStop = kAvidLifecycleEnabled};
    }

    [[nodiscard]] IOReturn QuiesceBeforeHostStop() override {
        return control_.QuiesceBeforeHostStop();
    }

    [[nodiscard]] std::optional<uint32_t> PostEnableDelayMs() const noexcept override {
        return 0; // The device-control sequence already owns its settling waits.
    }

    [[nodiscard]] std::expected<DuplexPrepareResult, IOReturn> Configure(
        const AudioDuplexChannels& channels, const AudioClockConfig& clock) override {
        if (const auto status = Admission(); status != kIOReturnSuccess) {
            return std::unexpected(Error("configure", status));
        }
        if (control_.CurrentState() != Digi003DeviceControl::State::Idle || mailbox_) {
            return std::unexpected(Error("configure requires idle", kIOReturnNotReady));
        }
        if (!PcmChannels(clock.sampleRateHz)) {
            return std::unexpected(Error("unqualified session rate", kIOReturnUnsupported));
        }
        if (channels.captureStreamCount != 1 || channels.playbackStreamCount != 1) {
            return std::unexpected(Error("single-stream duplex required", kIOReturnBadArgument));
        }
        const auto localNode = busInfo_.GetLocalNodeID().value;
        if (localNode >= 63U) return std::unexpected(Error("invalid local node", kIOReturnOffline));
        const auto registered = notifications_.Register(io_.Route());
        if (!registered) return std::unexpected(registered.error());
        mailbox_ = *registered;
        if (const auto status = control_.RegisterNotifications(localNode, mailbox_->Offset());
            status != kIOReturnSuccess) {
            return std::unexpected(Abort(status));
        }
        if (const auto status = control_.Prepare(clock.sampleRateHz); status != kIOReturnSuccess) {
            return std::unexpected(Abort(status));
        }
        clock_ = clock;
        channels_ = channels;
        caps_ = *MakeRuntimeCaps(clock.sampleRateHz);
        rxArmed_ = false;
        return DuplexPrepareResult{.generation = io_.Generation(), .channels = channels_,
            .appliedClock = clock_, .runtimeCaps = *caps_};
    }

    [[nodiscard]] std::expected<AudioDuplexChannels, IOReturn> AssignChannels(
        const AudioDuplexChannels& channels) override {
        if (const auto status = Admission(); status != kIOReturnSuccess) {
            return std::unexpected(Abort(status));
        }
        if (control_.CurrentState() != Digi003DeviceControl::State::Prepared) {
            return std::unexpected(Error("assign requires prepared", kIOReturnNotReady));
        }
        if (channels.captureStreamCount != 1 || channels.playbackStreamCount != 1) {
            return std::unexpected(Abort(Error("single-stream duplex required", kIOReturnBadArgument)));
        }
        if (const auto status = control_.AssignChannels(
                channels.PlaybackChannel(0), channels.CaptureChannel(0)); status != kIOReturnSuccess) {
            return std::unexpected(Abort(status));
        }
        channels_ = channels;
        caps_ = *MakeRuntimeCaps(clock_.sampleRateHz, channels_);
        return channels_;
    }

    [[nodiscard]] std::expected<DuplexStageResult, IOReturn> ArmDeviceRx() override {
        if (const auto status = Admission(); status != kIOReturnSuccess) {
            return std::unexpected(Abort(status));
        }
        if (control_.CurrentState() != Digi003DeviceControl::State::Assigned || rxArmed_) {
            return std::unexpected(Error("RX requires assigned channels", kIOReturnNotReady));
        }
        // Assignment programmed both directions in one register. No extra RX write.
        rxArmed_ = true;
        return Stage(DuplexRestartPhase::kDeviceRxProgrammed);
    }

    [[nodiscard]] std::expected<DuplexStageResult, IOReturn> ArmDeviceTxAndEnable() override {
        if (const auto status = Admission(); status != kIOReturnSuccess) {
            return std::unexpected(Abort(status));
        }
        if (!rxArmed_) return std::unexpected(Error("TX requires RX stage", kIOReturnNotReady));
        if (const auto status = control_.Enable(); status != kIOReturnSuccess) {
            return std::unexpected(Abort(status));
        }
        return Stage(DuplexRestartPhase::kDeviceTxArmed);
    }

    [[nodiscard]] std::expected<DuplexHealthResult, IOReturn> ReadHealth(uint32_t timeoutMs) override {
        if (const auto status = Admission(); status != kIOReturnSuccess) {
            return std::unexpected(Error("health", status));
        }
        const auto clock = control_.InspectClock(timeoutMs == 0 ? 1500U : timeoutMs);
        if (!clock) return std::unexpected(clock.error());
        const bool internal = clock->source == ClockSource::Internal;
        const uint32_t effectiveRate = internal ? clock->localRateHz :
            clock->externalRateHz.value_or(0);
        const bool matching = clock_.sampleRateHz != 0 && internal && effectiveRate == clock_.sampleRateHz;
        const auto notification = LastNotification();
        return DuplexHealthResult{.generation = io_.Generation(),
            .appliedClock = {.sampleRateHz = clock->localRateHz},
            .runtimeCaps = RuntimeCaps().value_or(*MakeRuntimeCaps(clock->localRateHz)),
            .sourceLocked = matching, .clockReferenceHealthy = matching,
            .nominalRateHz = effectiveRate,
            .notification = notification ? notification->lastMessage : 0U};
    }

    [[nodiscard]] std::expected<DuplexConfirmResult, IOReturn> Confirm() override {
        if (control_.CurrentState() != Digi003DeviceControl::State::Enabled) {
            return std::unexpected(Error("confirm requires enable", kIOReturnNotReady));
        }
        const auto health = ReadHealth(1500);
        // Host contexts may already run. Return the failure to the session so
        // its stop policy can quiesce them before touching device registers.
        if (!health) return std::unexpected(health.error());
        if (!health->sourceLocked) return std::unexpected(Error("clock changed", kIOReturnNotReady));
        // Only control/clock confirmation. The host-session binding separately
        // gates packet readiness; no message is interpreted as "running".
        return DuplexConfirmResult{.generation = io_.Generation(), .channels = channels_,
            .appliedClock = clock_, .runtimeCaps = *caps_, .notification = health->notification};
    }

    [[nodiscard]] std::expected<DuplexClockApplyResult, IOReturn> ApplyClockIdle(
        const AudioClockConfig& clock) override {
        if (const auto status = Admission(); status != kIOReturnSuccess)
            return std::unexpected(Error("idle clock admission", status));
        if (mailbox_ || control_.CurrentState() != Digi003DeviceControl::State::Idle)
            return std::unexpected(Error("idle clock requires stopped session", kIOReturnNotReady));
        if (!PcmChannels(clock.sampleRateHz))
            return std::unexpected(Error("idle session rate unqualified", kIOReturnUnsupported));
        if (const auto status = control_.ApplyClockIdle(clock.sampleRateHz); status != kIOReturnSuccess) {
            if (control_.LastClockRollbackStatus() != kIOReturnSuccess) caps_.reset();
            return std::unexpected(status);
        }
        clock_ = clock;
        caps_ = *MakeRuntimeCaps(clock.sampleRateHz);
        return DuplexClockApplyResult{.generation = io_.Generation(),
            .appliedClock = clock_, .runtimeCaps = *caps_};
    }

    // This is not CMP: neither direction can be independently disconnected.
    [[nodiscard]] IOReturn DisconnectPlayback() override { return Stop(); }
    [[nodiscard]] IOReturn DisconnectCapture() override { return Stop(); }
    [[nodiscard]] IOReturn BreakConnections() override { return Stop(); }

    [[nodiscard]] IOReturn Stop() override {
        const auto status = control_.Stop();
        CloseNotifications(); // Local delivery must quiesce even if device cleanup failed.
        rxArmed_ = false;
        caps_.reset();
        clock_ = {};
        return status;
    }

    [[nodiscard]] std::optional<NotificationObservation> LastNotification() const noexcept {
        return mailbox_ ? mailbox_->Snapshot() : std::nullopt;
    }
    [[nodiscard]] IOReturn LastCleanupStatus() const noexcept { return control_.LastCleanupStatus(); }

private:
    [[nodiscard]] IOReturn Admission() const noexcept {
        if (cancel_ && cancel_->load(std::memory_order_acquire)) return kIOReturnAborted;
        return io_.IsRouteCurrent() && busInfo_.GetGeneration() == io_.Generation()
            ? kIOReturnSuccess : kIOReturnOffline;
    }

    [[nodiscard]] IOReturn Error(const char* operation, IOReturn status) const {
        ASFW_LOG(Audio, "[Digi003Family] guid=%016llx gen=%u op=%{public}s kr=0x%08x",
                 io_.Route().guid, io_.Generation().value, operation, status);
        return status;
    }

    void CloseNotifications() noexcept {
        if (mailbox_) mailbox_->Close();
        mailbox_.reset();
    }

    [[nodiscard]] IOReturn Abort(IOReturn primary) {
        const auto cleanup = Stop();
        if (cleanup != kIOReturnSuccess) (void)Error("cleanup incomplete", cleanup);
        return primary;
    }

    [[nodiscard]] DuplexStageResult Stage(DuplexRestartPhase phase) const {
        return {.generation = io_.Generation(), .channels = channels_,
            .phase = phase, .runtimeCaps = *caps_};
    }

    Protocols::Ports::ProtocolRegisterIO io_;
    Protocols::Ports::FireWireBusInfo& busInfo_;
    Digi003Notifications& notifications_;
    Digi003DeviceControl control_;
    const std::atomic<bool>* cancel_{nullptr};
    std::shared_ptr<Digi003NotificationMailbox> mailbox_;
    std::optional<AudioStreamRuntimeCaps> caps_;
    AudioDuplexChannels channels_{};
    AudioClockConfig clock_{};
    bool rxArmed_{false};
};

} // namespace ASFW::Audio::Digi003
