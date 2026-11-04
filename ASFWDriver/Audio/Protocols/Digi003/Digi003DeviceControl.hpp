// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 ASFireWire Project

#pragma once

#include "Digi003Registers.hpp"
#include "Digi003BuildPolicy.hpp"
#include "../Backends/SyncAsyncBridge.hpp"
#include "../../Session/SessionClock.hpp"
#include "../../../Logging/Logging.hpp"
#include "../../../Protocols/Ports/ProtocolRegisterIO.hpp"

#include <atomic>
#include <expected>
#include <memory>
#include <optional>
#include <utility>

namespace ASFW::Audio::Digi003 {

struct ClockObservation {
    ClockSource source{ClockSource::Internal};
    uint32_t localRateHz{0};
    std::optional<uint32_t> externalRateHz;
    bool externalDetected{false};
};

// Dormant control path, not a FamilyDriver or proof of packet readiness.
// One serialized caller, off the Default/completion queue. Bus, registry and
// cancellation token must outlive every call. The route is fixed for this object.
class Digi003DeviceControl final {
public:
    enum class State { Idle, Prepared, Assigned, Enabled, NeedsCleanup };
    enum class Lifecycle { Legacy, Avid };

    explicit Digi003DeviceControl(const Protocols::Ports::ProtocolRegisterIO& io,
                                  const std::atomic<bool>* cancel = nullptr,
                                  Lifecycle lifecycle = kAvidLifecycleEnabled ? Lifecycle::Avid : Lifecycle::Legacy)
        : io_(io), cancel_(cancel), lifecycle_(lifecycle) {}

    Digi003DeviceControl(const Digi003DeviceControl&) = delete;
    Digi003DeviceControl& operator=(const Digi003DeviceControl&) = delete;

    [[nodiscard]] State CurrentState() const noexcept { return state_; }
    [[nodiscard]] IOReturn LastCleanupStatus() const noexcept { return cleanupStatus_; }
    [[nodiscard]] IOReturn LastClockRollbackStatus() const noexcept { return clockRollbackStatus_; }

    void SetTeardownCancelToken(const std::atomic<bool>* cancel) noexcept { cancel_ = cancel; }

    [[nodiscard]] std::expected<ClockObservation, IOReturn> InspectClock(uint32_t timeoutMs = kRegisterTimeoutMs) {
        const uint64_t deadline = Session::UptimeMilliseconds() + timeoutMs;
        auto source = Read(Register::ClockSource, RemainingMs(deadline));
        if (!source) return std::unexpected(source.error());
        const auto decodedSource = DecodeClockSource(*source);
        if (!decodedSource) return std::unexpected(Report("invalid clock source", kIOReturnBadArgument));
        auto rate = Read(Register::LocalRate, RemainingMs(deadline));
        if (!rate) return std::unexpected(rate.error());
        const auto decodedRate = DecodeRate(*rate);
        if (!decodedRate) return std::unexpected(Report("invalid local rate", kIOReturnBadArgument));
        ClockObservation observation{.source = *decodedSource, .localRateHz = *decodedRate};
        if (observation.source != ClockSource::Internal) {
            auto detected = Read(Register::ExternalClockDetected, RemainingMs(deadline));
            if (!detected) return std::unexpected(detected.error());
            observation.externalDetected = *detected != 0;
            if (observation.externalDetected) {
                auto externalRate = Read(Register::ExternalRate, RemainingMs(deadline));
                if (!externalRate) return std::unexpected(externalRate.error());
                const auto decodedExternal = DecodeRate(*externalRate);
                if (!decodedExternal) {
                    return std::unexpected(Report("external rate unavailable", kIOReturnNotReady));
                }
                observation.externalRateHz = *decodedExternal;
            }
        }
        return observation;
    }

    [[nodiscard]] IOReturn RegisterNotifications(uint16_t localPhysicalNode, uint64_t offset) {
        const auto bytes = EncodeNotificationAddress(localPhysicalNode, offset);
        if (!bytes) return Report("invalid notification endpoint", kIOReturnBadArgument);
        const auto result = AwaitRegister([&](auto callback) {
            return Command::Create(nullptr, {.busyRetries = 0},
                [io = io_, payload = *bytes](Command::Callback completion) mutable {
                    return io.WriteBlock(WireAddress(Register::NotificationAddress), payload,
                        [completion = std::move(completion)](Async::AsyncStatus status) {
                            completion(status, 0);
                        });
                },
                [io = io_](Async::AsyncHandle handle) mutable { (void)io.CancelTransaction(handle); },
                [io = io_] { return io.IsRouteCurrent(); }, std::move(callback));
        });
        return result ? kIOReturnSuccess : Report("register notifications", result.error());
    }

    [[nodiscard]] IOReturn Prepare(uint32_t sampleRateHz) {
        if (state_ != State::Idle) return Report("prepare requires idle", kIOReturnNotReady);
        const auto code = EncodeRate(sampleRateHz);
        if (!code) return Report("unsupported rate", kIOReturnUnsupported);
        const auto clock = InspectClock();
        if (!clock) return clock.error();
        // Never silently switch a user's external clock to internal.
        if (clock->source != ClockSource::Internal) {
            return Report("external-clock streaming not qualified", kIOReturnUnsupported);
        }
        state_ = State::NeedsCleanup;
        const auto prepare = lifecycle_ == Lifecycle::Avid ? CommandWaitStatus(2, 0) : StopRegisters();
        if (prepare != kIOReturnSuccess) return Fail(prepare);
        state_ = State::NeedsCleanup;
        if (const auto status = Write(Register::LocalRate, *code); status != kIOReturnSuccess) {
            return Fail(status);
        }
        sampleRateHz_ = sampleRateHz;
        if (const auto status = CheckClock(); status != kIOReturnSuccess) return Fail(status);
        state_ = State::Prepared;
        return kIOReturnSuccess;
    }

    [[nodiscard]] IOReturn ApplyClockIdle(uint32_t sampleRateHz) {
        if (state_ != State::Idle) return Report("clock change requires idle", kIOReturnNotReady);
        const auto code = EncodeRate(sampleRateHz);
        if (!code) return Report("unsupported idle rate", kIOReturnUnsupported);
        const auto prior = InspectClock();
        if (!prior) return prior.error();
        if (prior->source != ClockSource::Internal) {
            return Report("external-clock change refused", kIOReturnUnsupported);
        }
        if (prior->localRateHz == sampleRateHz) return kIOReturnSuccess;
        clockRollbackStatus_ = kIOReturnSuccess;
        if (const auto stop = StopRegisters(); stop != kIOReturnSuccess) return stop;
        state_ = State::NeedsCleanup;
        sampleRateHz_ = sampleRateHz;
        auto primary = Write(Register::LocalRate, *code);
        if (primary == kIOReturnSuccess) primary = CheckClock();
        if (primary == kIOReturnSuccess) {
            state_ = State::Idle;
            return kIOReturnSuccess;
        }
        // A failed write can still have reached hardware. Restore and verify
        // the old rate, but never issue rollback on a stale/cancelled route.
        clockRollbackStatus_ = CheckAdmission();
        if (clockRollbackStatus_ == kIOReturnSuccess) {
            sampleRateHz_ = prior->localRateHz;
            clockRollbackStatus_ = Write(Register::LocalRate, *EncodeRate(prior->localRateHz));
            if (clockRollbackStatus_ == kIOReturnSuccess) clockRollbackStatus_ = CheckClock();
        }
        if (clockRollbackStatus_ == kIOReturnSuccess) {
            state_ = State::Idle;
        } else {
            clockUncertain_ = true;
            (void)Report("clock rollback incomplete", clockRollbackStatus_);
        }
        return Report("idle clock change failed", primary);
    }

    // Host resources must already be reserved by the caller; this reserves none.
    [[nodiscard]] IOReturn AssignChannels(uint32_t playback, uint32_t capture) {
        if (state_ != State::Prepared) return Report("assign requires prepared", kIOReturnNotReady);
        const auto word = EncodeIsochChannels(playback, capture);
        if (!word || playback == capture) return Fail(Report("invalid duplex channels", kIOReturnBadArgument));
        state_ = State::NeedsCleanup;
        if (const auto status = Write(Register::IsochChannels, *word); status != kIOReturnSuccess) {
            return Fail(status);
        }
        state_ = State::Assigned;
        return kIOReturnSuccess;
    }

    [[nodiscard]] IOReturn Enable() {
        if (state_ != State::Assigned) return Report("enable requires channels", kIOReturnNotReady);
        if (const auto status = CheckClock(); status != kIOReturnSuccess) return Fail(status);
        if (lifecycle_ == Lifecycle::Avid) {
            state_ = State::NeedsCleanup;
            if (const auto status = CommandWaitStatus(1, 1); status != kIOReturnSuccess) return Fail(status);
            state_ = State::Enabled;
            return kIOReturnSuccess;
        }
        auto deviceState = Read(Register::StreamingState);
        if (!deviceState) return Fail(deviceState.error());
        // The reference counts down from state-1 (zero starts at command 1).
        // Refuse unknown states instead of trusting an unbounded device loop.
        if (*deviceState > 3U) return Fail(Report("unknown streaming state", kIOReturnUnsupported));
        const uint32_t firstCommand = *deviceState == 0 ? 1U : *deviceState - 1U;
        state_ = State::NeedsCleanup;
        for (uint32_t command = firstCommand; command > 0; --command) {
            if (const auto status = Write(Register::StreamingCommand, command); status != kIOReturnSuccess) {
                return Fail(status);
            }
            if (const auto status = Settle(20); status != kIOReturnSuccess) return Fail(status);
        }
        if (const auto status = CheckAdmission(); status != kIOReturnSuccess) return Fail(status);
        state_ = State::Enabled;
        return kIOReturnSuccess;
    }

    [[nodiscard]] IOReturn Stop() {
        if (clockUncertain_) {
            return Report("clock state unresolved; retire session", kIOReturnNotReady);
        }
        if (state_ == State::Idle) return kIOReturnSuccess;
        return StopRegisters();
    }

    // Called while host DMA is still running; the final Stop follows its join.
    [[nodiscard]] IOReturn QuiesceBeforeHostStop() {
        if (state_ == State::Idle || lifecycle_ != Lifecycle::Avid) return kIOReturnSuccess;
        return CommandWaitStatus(0, 0);
    }

private:
    using Command = Protocols::Ports::ProtocolRegisterIO::RegisterCommand;
    static constexpr uint32_t kRegisterTimeoutMs = 1500;

    [[nodiscard]] static uint32_t RemainingMs(uint64_t deadline) noexcept {
        const auto now = Session::UptimeMilliseconds();
        return now < deadline ? static_cast<uint32_t>(deadline - now) : 0U;
    }

    [[nodiscard]] IOReturn CheckAdmission() const noexcept {
        if (cancel_ && cancel_->load(std::memory_order_acquire)) return kIOReturnAborted;
        return io_.IsRouteCurrent() ? kIOReturnSuccess : kIOReturnOffline;
    }

    [[nodiscard]] IOReturn Report(const char* operation, IOReturn status) const {
        ASFW_LOG(Audio, "[Digi003] guid=%016llx gen=%u op=%{public}s kr=0x%08x (%{public}s)",
                 io_.Route().guid, io_.Generation().value, operation, status, Logging::IOReturnName(status));
        return status;
    }

    [[nodiscard]] static Async::FWAddress WireAddress(Register reg) {
        const uint64_t address = Address(reg);
        return Async::FWAddress{Async::FWAddress::AddressParts{
            .addressHi = static_cast<uint16_t>(address >> 32U),
            .addressLo = static_cast<uint32_t>(address)}};
    }

    template <typename Create>
    [[nodiscard]] std::expected<uint32_t, IOReturn> AwaitRegister(
        Create create, uint32_t timeoutMs = kRegisterTimeoutMs) {
        const auto admitted = CheckAdmission();
        if (admitted != kIOReturnSuccess) return std::unexpected(admitted);
        if (timeoutMs == 0) return std::unexpected(kIOReturnTimeout);
        const uint64_t deadline = Session::UptimeMilliseconds() + timeoutMs;
        std::shared_ptr<Command> command;
        const auto result = WaitForAsyncResult<uint32_t>(
            [&](auto completion) {
                command = create([completion = std::move(completion)](
                                     Async::AsyncStatus status, uint32_t value) {
                    completion(Protocols::Ports::MapAsyncStatusToIOReturn(status), value);
                });
                command->Begin();
            }, timeoutMs, kIOReturnTimeout,
            [this, deadline] {
                return CheckAdmission() != kIOReturnSuccess || RemainingMs(deadline) == 0;
            }, 1);
        // Cancelling the owned command fences its callbacks and cancels its
        // transport handle. Late completions cannot resume device choreography.
        if (!command->Done()) command->Cancel();
        if (const auto status = CheckAdmission(); status != kIOReturnSuccess) {
            return std::unexpected(status);
        }
        if (RemainingMs(deadline) == 0) return std::unexpected(kIOReturnTimeout);
        if (result.status != kIOReturnSuccess) return std::unexpected(result.status);
        return result.value;
    }

    [[nodiscard]] std::expected<uint32_t, IOReturn> Read(
        Register reg, uint32_t timeoutMs = kRegisterTimeoutMs) {
        const auto result = AwaitRegister([&](auto callback) {
            return io_.CreateQuadBERead(nullptr, {.busyRetries = 0}, WireAddress(reg),
                                        std::move(callback));
        }, timeoutMs);
        if (!result) (void)Report("read register", result.error());
        return result;
    }

    [[nodiscard]] IOReturn Write(Register reg, uint32_t value,
                                 uint32_t timeoutMs = kRegisterTimeoutMs) {
        const auto result = AwaitRegister([&](auto callback) {
            return io_.CreateQuadBEWrite(nullptr, {.busyRetries = 0}, WireAddress(reg), value,
                [callback = std::move(callback)](Async::AsyncStatus status) { callback(status, 0); });
        }, timeoutMs);
        const auto status = result ? kIOReturnSuccess : Report("write register", result.error());
        if (lifecycle_ == Lifecycle::Avid) {
            ASFW_LOG(Audio, "[Digi003Register] guid=%016llx gen=%u write=%012llx value=%08x kr=0x%08x",
                     io_.Route().guid, io_.Generation().value, Address(reg), value, status);
        }
        return status;
    }

    [[nodiscard]] IOReturn CommandWaitStatus(uint32_t command, uint32_t expected) {
        const uint64_t deadline = Session::UptimeMilliseconds() + 250;
        auto status = Write(Register::StreamingCommand, command, RemainingMs(deadline));
        if (status != kIOReturnSuccess) return status;
        uint32_t observed = UINT32_MAX;
        for (;;) {
            const auto value = Read(Register::StreamingState, RemainingMs(deadline));
            if (!value) return Report("command status read", value.error());
            observed = *value;
            if (observed == expected) {
                ASFW_LOG(Audio, "[Digi003Handshake] guid=%016llx command=%u expected=%u observed=%u",
                         io_.Route().guid, command, expected, observed);
                return kIOReturnSuccess;
            }
            if (RemainingMs(deadline) <= 5) {
                ASFW_LOG(Audio, "[Digi003Handshake] guid=%016llx command=%u expected=%u observed=%u timeout",
                         io_.Route().guid, command, expected, observed);
                return Report("command status timeout", kIOReturnTimeout);
            }
            status = Settle(5);
            if (status != kIOReturnSuccess) return Report("command status cancelled", status);
        }
    }

    [[nodiscard]] IOReturn Settle(uint32_t milliseconds) {
        const uint64_t deadline = Session::UptimeMilliseconds() + milliseconds;
        while (Session::UptimeMilliseconds() < deadline) {
            if (const auto status = CheckAdmission(); status != kIOReturnSuccess) return status;
            IOSleep(1);
        }
        return CheckAdmission();
    }

    [[nodiscard]] IOReturn CheckClock() {
        const auto clock = InspectClock();
        if (!clock) return clock.error();
        if (clock->source != ClockSource::Internal || clock->localRateHz != sampleRateHz_) {
            return Report("clock readback mismatch", kIOReturnNotReady);
        }
        return kIOReturnSuccess;
    }

    [[nodiscard]] IOReturn StopRegisters() {
        state_ = State::NeedsCleanup;
        sampleRateHz_ = 0;
        if (lifecycle_ == Lifecycle::Avid) {
            cleanupStatus_ = CommandWaitStatus(3, 3);
            if (cleanupStatus_ == kIOReturnSuccess) state_ = State::Idle;
            else (void)Report("cleanup incomplete", cleanupStatus_);
            return cleanupStatus_;
        }
        const auto stop = Write(Register::StreamingCommand, 3);
        // A failed stop must not skip channel clearing, but cancellation/reset
        // must prevent all new submissions, including rollback writes.
        const auto clear = Write(Register::IsochChannels, 0);
        const auto settle = Settle(50);
        cleanupStatus_ = stop != kIOReturnSuccess ? stop :
                         clear != kIOReturnSuccess ? clear : settle;
        if (cleanupStatus_ == kIOReturnSuccess) state_ = State::Idle;
        else (void)Report("cleanup incomplete", cleanupStatus_);
        return cleanupStatus_;
    }

    [[nodiscard]] IOReturn Fail(IOReturn primary) {
        state_ = State::NeedsCleanup;
        // Preserve the primary error; cleanup status is separately observable.
        if (CheckAdmission() == kIOReturnSuccess) (void)StopRegisters();
        else cleanupStatus_ = Report("cleanup deferred", CheckAdmission());
        return primary;
    }

    Protocols::Ports::ProtocolRegisterIO io_;
    const std::atomic<bool>* cancel_;
    Lifecycle lifecycle_;
    State state_{State::Idle};
    uint32_t sampleRateHz_{0};
    IOReturn cleanupStatus_{kIOReturnSuccess};
    IOReturn clockRollbackStatus_{kIOReturnSuccess};
    bool clockUncertain_{false};
};

} // namespace ASFW::Audio::Digi003
