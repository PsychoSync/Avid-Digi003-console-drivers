// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 ASFireWire Project
#pragma once

#include "Digi003Registers.hpp"
#include "../../../Async/Rx/LocalRequestDispatch.hpp"
#include "../../../Common/WireFormat.hpp"
#include "../../../Discovery/DeviceRegistry.hpp"
#include "../../../Logging/Logging.hpp"

#include <DriverKit/IOLib.h>
#include <algorithm>
#include <expected>
#include <memory>
#include <optional>
#include <unordered_map>

namespace ASFW::Audio::Digi003 {

// These are opaque messages, not DICE-style OR-able notification bits.
struct NotificationObservation {
    uint32_t lastMessage{0};
    uint64_t receivedCount{0};
};

class Digi003NotificationMailbox final {
public:
    Digi003NotificationMailbox(Discovery::DeviceRegistry& registry,
                               Discovery::DeviceRouteToken route, uint64_t offset)
        : registry_(registry), route_(route), offset_(offset) {}
    ~Digi003NotificationMailbox() { if (lock_) IOLockFree(lock_); }
    Digi003NotificationMailbox(const Digi003NotificationMailbox&) = delete;
    Digi003NotificationMailbox& operator=(const Digi003NotificationMailbox&) = delete;

    [[nodiscard]] bool Valid() const noexcept { return lock_ != nullptr; }
    [[nodiscard]] uint64_t Offset() const noexcept { return offset_; }
    [[nodiscard]] Discovery::DeviceRouteToken Route() const noexcept { return route_; }

    // Close fences delivery without invoking or retaining any family pointer.
    void Close() noexcept {
        if (!lock_) return;
        IOLockLock(lock_);
        active_ = false;
        IOLockUnlock(lock_);
    }

    [[nodiscard]] std::optional<NotificationObservation> Snapshot() const noexcept {
        if (!lock_) return std::nullopt;
        IOLockLock(lock_);
        const auto result = active_ && registry_.IsCurrent(route_) && observation_.receivedCount != 0
            ? std::optional{observation_} : std::nullopt;
        IOLockUnlock(lock_);
        return result;
    }

    [[nodiscard]] bool Deliver(uint32_t generation, uint16_t source, uint32_t message) {
        if (!lock_) return false;
        IOLockLock(lock_);
        const bool accepted = active_ && generation == route_.generation.value &&
            (source & 0x3fU) == route_.nodeId && registry_.IsCurrent(route_);
        if (accepted) {
            observation_.lastMessage = message;
            ++observation_.receivedCount;
        }
        IOLockUnlock(lock_);
        return accepted;
    }

private:
    Discovery::DeviceRegistry& registry_;
    const Discovery::DeviceRouteToken route_;
    const uint64_t offset_;
    IOLock* lock_{IOLockAlloc()};
    bool active_{true};
    NotificationObservation observation_{};
};

// Experimental service wiring installs this handler before a family programs
// an endpoint. The default build does not install it.
// Handler/registry lifetimes cover dispatch; the dispatch owns the handler.
class Digi003Notifications final : public Async::ILocalAddressHandler {
public:
    explicit Digi003Notifications(Discovery::DeviceRegistry& registry) : registry_(registry) {}
    ~Digi003Notifications() override { if (lock_) IOLockFree(lock_); }
    Digi003Notifications(const Digi003Notifications&) = delete;
    Digi003Notifications& operator=(const Digi003Notifications&) = delete;

    [[nodiscard]] const char* Name() const noexcept override { return "Digi003"; }

    [[nodiscard]] std::expected<std::shared_ptr<Digi003NotificationMailbox>, IOReturn>
    Register(Discovery::DeviceRouteToken route) {
        if (!lock_) return std::unexpected(Error("notification lock", kIOReturnNoResources));
        if (!registry_.IsCurrent(route)) {
            return std::unexpected(Error("notification route", kIOReturnOffline));
        }
        IOLockLock(lock_);
        std::erase_if(slots_, [](const auto& slot) { return slot.second.expired(); });
        for (const auto& [offset, slot] : slots_) {
            (void)offset;
            if (const auto existing = slot.lock(); existing && existing->Route() == route) {
                IOLockUnlock(lock_);
                return std::unexpected(Error("notification route already owned", kIOReturnExclusiveAccess));
            }
        }
        if (nextOffset_ > kNotificationWindowEnd - 4U) {
            IOLockUnlock(lock_);
            return std::unexpected(Error("notification window exhausted", kIOReturnNoSpace));
        }
        const auto mailbox = std::make_shared<Digi003NotificationMailbox>(registry_, route, nextOffset_);
        if (!mailbox->Valid()) {
            IOLockUnlock(lock_);
            return std::unexpected(Error("notification mailbox", kIOReturnNoResources));
        }
        slots_.emplace(nextOffset_, mailbox);
        nextOffset_ += 4U; // Never reuse an old endpoint during this handler's lifetime.
        IOLockUnlock(lock_);
        return mailbox;
    }

    [[nodiscard]] Async::LocalRequestResult HandleLocalRequest(
        const Async::LocalRequestContext& ctx) override {
        if (ctx.destOffset < kNotificationWindowStart || ctx.destOffset >= kNotificationWindowEnd) {
            return Async::LocalRequestResult::NotMine();
        }
        if ((ctx.destOffset & 3U) != 0 || !lock_) {
            return Async::LocalRequestResult::Write(Async::ResponseCode::AddressError);
        }
        if ((ctx.tCode != 0 && ctx.tCode != 1) || ctx.writePayload.size() != 4U ||
            (ctx.tCode == 1 && ctx.dataLength != 4U)) {
            return Async::LocalRequestResult::Write(Async::ResponseCode::TypeError);
        }
        std::shared_ptr<Digi003NotificationMailbox> mailbox;
        IOLockLock(lock_);
        const auto slot = slots_.find(ctx.destOffset);
        if (slot != slots_.end()) mailbox = slot->second.lock();
        IOLockUnlock(lock_);
        const uint32_t message = FW::ReadBE32(ctx.writePayload.data());
        if (mailbox && mailbox->Deliver(ctx.generation, ctx.sourceID, message)) {
            ASFW_LOG(Audio, "[Digi003Notify] guid=%016llx gen=%u raw=0x%08x",
                     mailbox->Route().guid, ctx.generation, message);
        }
        // Acknowledge even an unowned/stale message, like the reference, but
        // never publish it to a new session or infer an unknown message meaning.
        return Async::LocalRequestResult::Write(Async::ResponseCode::Complete);
    }

private:
    [[nodiscard]] static IOReturn Error(const char* operation, IOReturn status) {
        ASFW_LOG(Audio, "[Digi003Notify] op=%{public}s kr=0x%08x", operation, status);
        return status;
    }

    Discovery::DeviceRegistry& registry_;
    IOLock* lock_{IOLockAlloc()};
    uint64_t nextOffset_{kNotificationWindowStart};
    std::unordered_map<uint64_t, std::weak_ptr<Digi003NotificationMailbox>> slots_;
};

} // namespace ASFW::Audio::Digi003
