// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 ASFireWire Project
#pragma once

#include "Audio/Protocols/Digi003/Digi003Registers.hpp"
#include "Async/Interfaces/IFireWireBus.hpp"
#include "Common/WireFormat.hpp"
#include <gtest/gtest.h>
#include <array>
#include <functional>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace ASFW::Tests::Digi003 {

using Reg = Audio::Digi003::Register;

class DigiBus final : public Async::IFireWireBus {
public:
    struct Op {
        bool write;
        Reg reg;
        uint32_t value;
    };
    std::vector<Op> ops;
    std::vector<uint32_t> cancelled;
    std::map<Reg, uint32_t> values{
        {Reg::ClockSource, 0}, {Reg::LocalRate, 1}, {Reg::StreamingState, 0},
        {Reg::ExternalClockDetected, 1}, {Reg::ExternalRate, 1},
    };
    std::vector<std::vector<uint8_t>> notificationWrites;
    FW::Generation generation{1};
    uint8_t localNode{1};
    uint8_t remoteNode{2};
    std::optional<std::size_t> failAt;
    std::optional<std::size_t> holdAt;
    std::optional<Reg> shortRead;
    std::function<void(const Op&)> hook;
    bool ignoreRateWrite{false};
    bool duplicateCompletions{false};

    Async::AsyncHandle ReadBlock(FW::Generation generation, FW::NodeId node,
                                 Async::FWAddress address, uint32_t length, FW::FwSpeed speed,
                                 Async::InterfaceCompletionCallback callback) override {
        EXPECT_EQ(length, 4U);
        const auto reg = Validate(generation, node, address, speed);
        const uint32_t value = values.at(reg);
        std::array<uint8_t, 4> bytes{};
        FW::WriteBE32(bytes.data(), value);
        const std::size_t size = shortRead == reg ? 3U : 4U;
        return Complete({false, reg, value}, std::move(callback), {bytes.begin(), bytes.begin() + size});
    }

    Async::AsyncHandle WriteBlock(FW::Generation generation, FW::NodeId node,
                                  Async::FWAddress address, std::span<const uint8_t> bytes,
                                  FW::FwSpeed speed, Async::InterfaceCompletionCallback callback) override {
        const auto reg = Validate(generation, node, address, speed);
        if (reg == Reg::NotificationAddress) {
            EXPECT_EQ(bytes.size(), 8U);
            notificationWrites.emplace_back(bytes.begin(), bytes.end());
        } else {
            EXPECT_EQ(bytes.size(), 4U);
        }
        const uint32_t value = FW::ReadBE32(bytes.data());
        if (reg != Reg::LocalRate || !ignoreRateWrite) values[reg] = value;
        return Complete({true, reg, value}, std::move(callback), {});
    }

    Async::AsyncHandle Lock(FW::Generation, FW::NodeId, Async::FWAddress, FW::LockOp,
                            std::span<const uint8_t>, uint32_t, FW::FwSpeed,
                            Async::InterfaceCompletionCallback callback) override {
        ADD_FAILURE() << "Digi register control must not issue locks";
        callback(Async::AsyncStatus::kHardwareError, {});
        return {};
    }

    bool Cancel(Async::AsyncHandle handle) override {
        cancelled.push_back(handle.value);
        if (!pending_ || handle.value != pendingHandle_) return false;
        auto callback = std::exchange(pending_, {});
        late_ = callback;
        callback(Async::AsyncStatus::kAborted, {});
        return true;
    }

    void DeliverLate() {
        if (late_) {
            auto callback = std::exchange(late_, {});
            callback(Async::AsyncStatus::kSuccess, pendingBytes_);
        }
    }
    void CompletePending() {
        if (pending_) {
            auto callback = std::exchange(pending_, {});
            callback(Async::AsyncStatus::kSuccess, pendingBytes_);
        }
    }
    FW::FwSpeed GetSpeed(FW::NodeId) const override { return FW::FwSpeed::S400; }
    uint32_t HopCount(FW::NodeId, FW::NodeId) const override { return 1; }
    FW::Generation GetGeneration() const override { return generation; }
    FW::NodeId GetLocalNodeID() const override { return FW::NodeId{localNode}; }

    [[nodiscard]] std::vector<std::pair<Reg, uint32_t>> Writes() const {
        std::vector<std::pair<Reg, uint32_t>> writes;
        for (const auto& op : ops) if (op.write) writes.emplace_back(op.reg, op.value);
        return writes;
    }

private:
    Reg Validate(FW::Generation generation, FW::NodeId node,
                 Async::FWAddress address, FW::FwSpeed speed) {
        EXPECT_EQ(generation.value, this->generation.value);
        EXPECT_EQ(node.value, remoteNode);
        EXPECT_EQ(speed, FW::FwSpeed::S400);
        EXPECT_EQ(address.addressHi, 0xffffU);
        EXPECT_EQ(address.addressLo & 0xffff0000U, 0xe0000000U);
        return static_cast<Reg>(address.addressLo - 0xe0000000U);
    }

    Async::AsyncHandle Complete(Op op, Async::InterfaceCompletionCallback callback,
                                std::vector<uint8_t> bytes) {
        const auto index = ops.size();
        ops.push_back(op);
        const Async::AsyncHandle handle{static_cast<uint32_t>(index + 1U)};
        if (hook) hook(op);
        if (holdAt == index) {
            pending_ = std::move(callback);
            pendingHandle_ = handle.value;
            pendingBytes_ = std::move(bytes);
        } else {
            callback(failAt == index ? Async::AsyncStatus::kHardwareError :
                                      Async::AsyncStatus::kSuccess, bytes);
            if (duplicateCompletions) callback(Async::AsyncStatus::kSuccess, bytes);
        }
        return handle;
    }

    Async::InterfaceCompletionCallback pending_, late_;
    uint32_t pendingHandle_{0};
    std::vector<uint8_t> pendingBytes_;
};

} // namespace ASFW::Tests::Digi003
