// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (c) 2026 ASFireWire Project
// Default-off private experimental protocol. See NOTICE.
#pragma once

#include "Digi003HostSession.hpp"
#include "../IDeviceProtocol.hpp"

namespace ASFW::Audio::Digi003 {

// Initialize does not wait or issue writes. Discovery reads only the local-rate
// register asynchronously; device clock/lock admission remains a session stage.
// Fixed-route instance: rediscovery creates a replacement, never mutates a
// FamilyDriver's register-IO copy under a previous run.
class Digi003DeviceProtocol final : public IDeviceProtocol {
public:
    Digi003DeviceProtocol(const Protocols::Ports::ProtocolRegisterIO& io,
                          Protocols::Ports::FireWireBusInfo& bus,
                          Digi003Notifications& notifications)
        : io_(io), bus_(bus), session_(io, bus, notifications), probe_(std::make_shared<Probe>()),
          formations_(std::make_shared<const std::vector<Runtime::RateFormation>>(SessionFormations())) {}

    ~Digi003DeviceProtocol() override { CancelPendingPreparation(); }

    IOReturn Initialize() override {
        return !retired_.load(std::memory_order_acquire) && io_.IsRouteCurrent()
            ? kIOReturnSuccess : Error(kIOReturnOffline);
    }
    // Admission only: caller closes/stops/joins host contexts then StopDuplex
    // before releasing the protocol. Shutdown performs no hidden device I/O.
    IOReturn Shutdown() override {
        retired_.store(true, std::memory_order_release);
        session_.Retire();
        CancelPendingPreparation();
        return kIOReturnSuccess;
    }
    const char* GetName() const override { return "Digidesign 003 (experimental)"; }
    FamilyDriver* AsFamilyDriver() noexcept override { return &session_; }
    Digi003HostSession& HostSession() noexcept { return session_; }
    IOReturn StopDuplex() override { return session_.Stop(); }

    bool GetRuntimeAudioStreamCaps(AudioStreamRuntimeCaps& out) const override {
        if (retired_.load(std::memory_order_acquire) || !io_.IsRouteCurrent()) return false;
        auto rate = session_.SessionRate();
        if (rate == 0 && probe_->sessionEpoch.load(std::memory_order_acquire) == session_.Epoch()) {
            rate = probe_->rate.load(std::memory_order_acquire);
        }
        if (rate == 0) return false;
        out = *MakeRuntimeCaps(rate);
        return true;
    }
    std::shared_ptr<const std::vector<Runtime::RateFormation>> RateFormations() const override {
        return formations_;
    }

    // Called on the nub's serialized control queue, not a bus completion
    // queue. STATUS comes from registers, never the last requested rate.
    void ReadRateObservation(std::function<void(IOReturn, RateHardwareObservation)> callback) override {
        if (retired_.load(std::memory_order_acquire) || !io_.IsRouteCurrent()) {
            callback(Error(kIOReturnOffline), {});
            return;
        }
        Digi003DeviceControl reader(io_);
        const auto clock = reader.InspectClock();
        if (!clock) {
            callback(clock.error(), {});
            return;
        }
        if (retired_.load(std::memory_order_acquire) || !io_.IsRouteCurrent()) {
            callback(Error(kIOReturnAborted), {});
            return;
        }
        const bool confirmed = clock->source == ClockSource::Internal;
        if (confirmed) {
            probe_->rate.store(clock->localRateHz, std::memory_order_release);
            probe_->sessionEpoch.store(session_.Epoch(), std::memory_order_release);
        }
        callback(kIOReturnSuccess, {.caps = *MakeRuntimeCaps(clock->localRateHz),
                                    .clockConfirmed = confirmed});
    }

    void EnsureRuntimeStreamGeometry(VoidCallback callback) override {
        if (retired_.load(std::memory_order_acquire) || !io_.IsRouteCurrent()) {
            callback(Error(kIOReturnOffline));
            return;
        }
        const auto state = probe_;
        if (!state->lock) { callback(Error(kIOReturnNoMemory)); return; }
        IOLockLock(state->lock);
        if (state->command) {
            IOLockUnlock(state->lock);
            callback(Error(kIOReturnBusy));
            return;
        }
        state->rate.store(0, std::memory_order_release);
        const auto revision = ++state->revision;
        const auto sessionEpoch = session_.Epoch();
        const std::weak_ptr<Probe> weak = state;
        auto command = io_.CreateQuadBERead(nullptr, {.busyRetries = 0},
            Async::FWAddress::FromU64({.target = Address(Register::LocalRate)}),
            [weak, revision, sessionEpoch, callback = std::move(callback)](Async::AsyncStatus status, uint32_t value) {
                const auto locked = weak.lock();
                if (!locked) return;
                auto result = Protocols::Ports::MapAsyncStatusToIOReturn(status);
                const auto rate = DecodeRate(value);
                if (result == kIOReturnSuccess && !rate) result = kIOReturnBadArgument;
                IOLockLock(locked->lock);
                if (revision != locked->revision) result = kIOReturnAborted;
                locked->rate.store(result == kIOReturnSuccess ? *rate : 0U, std::memory_order_release);
                locked->sessionEpoch.store(sessionEpoch, std::memory_order_release);
                locked->command.reset();
                IOLockUnlock(locked->lock);
                callback(result == kIOReturnSuccess ? result : Error(result));
            });
        state->command = command; // Publish ownership before possibly-inline completion.
        IOLockUnlock(state->lock);
        command->Begin();
    }

    void CancelPendingPreparation() override {
        const auto state = probe_;
        if (!state->lock) return;
        IOLockLock(state->lock);
        auto command = state->command;
        ++state->revision;
        state->rate.store(0, std::memory_order_release);
        IOLockUnlock(state->lock);
        if (command) command->Cancel();
    }
    bool CanUpdateRuntimeRoute(const Discovery::DeviceRouteToken& route) const noexcept override {
        return route == io_.Route() && !retired_.load(std::memory_order_acquire);
    }
    IOReturn ReadHostSourceNode(uint32_t& node) const noexcept override {
        if (!io_.IsRouteCurrent() || retired_.load(std::memory_order_acquire)) return Error(kIOReturnOffline);
        const auto local = bus_.GetLocalNodeID().value;
        if ((local & 0x3fU) >= 63U) return Error(kIOReturnNotReady);
        if (!io_.IsRouteCurrent()) return Error(kIOReturnOffline);
        node = local & 0x3fU;
        return kIOReturnSuccess;
    }
    void UpdateRuntimeContext(const Discovery::DeviceRouteToken& route,
                              std::shared_ptr<ASFW::AVC::IAvcUnit>) override {
        if (route != io_.Route()) {
            retired_.store(true, std::memory_order_release);
            session_.Retire();
            CancelPendingPreparation();
            (void)Error(kIOReturnOffline);
        }
    }
    void RebindNotifications(VoidCallback callback) override {
        // Configure registers a fresh mailbox before preparing the device.
        // No idle-device notification address is guessed on rediscovery.
        callback(!retired_.load(std::memory_order_acquire) && io_.IsRouteCurrent()
            ? kIOReturnSuccess : Error(kIOReturnOffline));
    }

private:
    struct Probe {
        ~Probe() { if (lock) IOLockFree(lock); }
        IOLock* lock{IOLockAlloc()};
        std::shared_ptr<Protocols::Ports::ProtocolRegisterIO::RegisterCommand> command;
        std::atomic<uint32_t> rate{0};
        std::atomic<uint64_t> sessionEpoch{0};
        uint64_t revision{0};
    };
    static IOReturn Error(IOReturn status) {
        ASFW_LOG(Audio, "[Digi003Protocol] kr=0x%08x", status);
        return status;
    }
    Protocols::Ports::ProtocolRegisterIO io_;
    Protocols::Ports::FireWireBusInfo& bus_;
    Digi003HostSession session_;
    std::shared_ptr<Probe> probe_;
    std::shared_ptr<const std::vector<Runtime::RateFormation>> formations_;
    std::atomic<bool> retired_{false};
};

} // namespace ASFW::Audio::Digi003
