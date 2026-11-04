// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 ASFireWire Project

#include "Audio/Protocols/Digi003/Digi003DeviceControl.hpp"
#include "Audio/Protocols/Digi003/Digi003FamilyDriver.hpp"
#include "Async/Interfaces/IFireWireBus.hpp"
#include "Common/WireFormat.hpp"
#include "Digi003TestBus.hpp"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace Digi = ASFW::Audio::Digi003;
namespace Async = ASFW::Async;
namespace FW = ASFW::FW;
namespace Discovery = ASFW::Discovery;
using State = Digi::Digi003DeviceControl::State;
using Reg = Digi::Register;

using ASFW::Tests::Digi003::DigiBus;

class Digi003Control : public ::testing::Test {
protected:
    Discovery::DeviceRegistry registry;
    DigiBus bus;
    std::atomic<bool> cancel{false};
    std::optional<Digi::Digi003DeviceControl> control;
    Discovery::ConfigROM rom;

    void SetUp() override {
        rom.bib.guid = 0x00a07e0000aa0000ULL;
        rom.gen = Discovery::Generation{1};
        rom.nodeId = 2;
        (void)registry.UpsertFromROM(rom, Discovery::LinkPolicy{});
        const ASFW::Protocols::Ports::ProtocolRegisterIO io{
            bus, bus, registry, *registry.CurrentRoute(rom.bib.guid)};
        control.emplace(io, &cancel);
    }

    void InvalidateRoute() {
        rom.gen = Discovery::Generation{2};
        (void)registry.UpsertFromROM(rom, Discovery::LinkPolicy{});
    }

    void Assign() {
        ASSERT_EQ(control->Prepare(48000), kIOReturnSuccess);
        ASSERT_EQ(control->AssignChannels(5, 17), kIOReturnSuccess);
    }
};

class Digi003AvidControl : public Digi003Control {
protected:
    void SetUp() override {
        Digi003Control::SetUp();
        const ASFW::Protocols::Ports::ProtocolRegisterIO io{
            bus, bus, registry, *registry.CurrentRoute(rom.bib.guid)};
        control.emplace(io, &cancel, Digi::Digi003DeviceControl::Lifecycle::Avid);
        bus.hook = [&](const DigiBus::Op& op) {
            if (op.write && op.reg == Reg::StreamingCommand) {
                bus.values[Reg::StreamingState] = op.value == 2 ? 0 : op.value;
            }
        };
    }
};

TEST_F(Digi003AvidControl, RepeatedCyclesFollowOriginalCommandStatusPairsWithoutChannelClearing) {
    for (uint32_t run = 0; run < 2; ++run) {
        bus.ops.clear();
        ASSERT_EQ(control->Prepare(48000), kIOReturnSuccess);
        ASSERT_EQ(control->AssignChannels(0, 1), kIOReturnSuccess);
        ASSERT_EQ(control->Enable(), kIOReturnSuccess);
        ASSERT_EQ(control->QuiesceBeforeHostStop(), kIOReturnSuccess);
        ASSERT_EQ(control->Stop(), kIOReturnSuccess);
        const std::vector<std::pair<Reg, uint32_t>> expected{
            {Reg::StreamingCommand, 2}, {Reg::LocalRate, 1},
            {Reg::IsochChannels, 0x00010000}, {Reg::StreamingCommand, 1},
            {Reg::StreamingCommand, 0}, {Reg::StreamingCommand, 3}};
        EXPECT_EQ(bus.Writes(), expected) << run;
        EXPECT_EQ(control->CurrentState(), State::Idle);
        const auto count = bus.ops.size();
        EXPECT_EQ(control->QuiesceBeforeHostStop(), kIOReturnSuccess);
        EXPECT_EQ(control->Stop(), kIOReturnSuccess);
        EXPECT_EQ(bus.ops.size(), count);
    }
}

TEST_F(Digi003AvidControl, DelayedStatusIsPolledRatherThanAssumedAfterFixedSleep) {
    bus.values[Reg::StreamingState] = 3;
    uint32_t statusReads = 0;
    bus.hook = [&](const DigiBus::Op& op) {
        if (!op.write && op.reg == Reg::StreamingState && ++statusReads == 2) {
            bus.values[Reg::StreamingState] = 0;
        }
    };
    ASSERT_EQ(control->Prepare(48000), kIOReturnSuccess);
    EXPECT_EQ(statusReads, 3U);
    EXPECT_EQ(control->CurrentState(), State::Prepared);
}

TEST_F(Digi003AvidControl, PrepareStatusTimeoutNeverProgramsRateOrChannels) {
    bus.hook = {};
    bus.values[Reg::StreamingState] = 3;
    const auto begin = ASFW::Audio::Session::UptimeMilliseconds();
    EXPECT_EQ(control->Prepare(48000), kIOReturnTimeout);
    EXPECT_LT(ASFW::Audio::Session::UptimeMilliseconds() - begin, 1000U);
    const std::vector<std::pair<Reg, uint32_t>> expected{
        {Reg::StreamingCommand, 2}, {Reg::StreamingCommand, 3}};
    EXPECT_EQ(bus.Writes(), expected);
    EXPECT_EQ(control->CurrentState(), State::Idle);
}

TEST_F(Digi003AvidControl, StatusReadFailurePreservesErrorAndAttemptsBoundedCleanup) {
    bus.failAt = 3; // Clock reads, command 2, then status read.
    EXPECT_EQ(control->Prepare(48000), kIOReturnError);
    EXPECT_EQ(control->CurrentState(), State::Idle);
    EXPECT_EQ(bus.Writes().back(), std::make_pair(Reg::StreamingCommand, 3U));
}

TEST_F(Digi003AvidControl, CancellationAfterCommandPreventsStatusReadsAndCleanupWrites) {
    bus.hook = [&](const DigiBus::Op& op) {
        if (op.write && op.reg == Reg::StreamingCommand) cancel.store(true);
    };
    EXPECT_EQ(control->Prepare(48000), kIOReturnAborted);
    EXPECT_EQ(bus.ops.size(), 3U);
    EXPECT_EQ(control->CurrentState(), State::NeedsCleanup);
}

TEST_F(Digi003AvidControl, HeldCommandUsesHandshakeDeadlineAndFencesLateCompletion) {
    bus.holdAt = 2;
    const auto begin = ASFW::Audio::Session::UptimeMilliseconds();
    EXPECT_EQ(control->Prepare(48000), kIOReturnTimeout);
    EXPECT_LT(ASFW::Audio::Session::UptimeMilliseconds() - begin, 1000U);
    ASSERT_EQ(bus.cancelled.size(), 1U);
    EXPECT_EQ(control->CurrentState(), State::Idle);
    const auto count = bus.ops.size();
    bus.DeliverLate();
    EXPECT_EQ(bus.ops.size(), count);
    EXPECT_EQ(control->CurrentState(), State::Idle);
}

TEST_F(Digi003AvidControl, RouteChangeAfterCommandPreventsFurtherTransactions) {
    bus.hook = [&](const DigiBus::Op& op) {
        if (op.write && op.reg == Reg::StreamingCommand) InvalidateRoute();
    };
    EXPECT_NE(control->Prepare(48000), kIOReturnSuccess);
    EXPECT_EQ(bus.ops.size(), 3U);
    EXPECT_EQ(control->CurrentState(), State::NeedsCleanup);
}

TEST_F(Digi003AvidControl, EnableTimeoutReturnsPrimaryErrorEvenWhenCleanupSucceeds) {
    Assign();
    bus.hook = [&](const DigiBus::Op& op) {
        if (op.write && op.reg == Reg::StreamingCommand && op.value == 3) {
            bus.values[Reg::StreamingState] = 3;
        }
    };
    EXPECT_EQ(control->Enable(), kIOReturnTimeout);
    EXPECT_EQ(control->CurrentState(), State::Idle);
    EXPECT_EQ(bus.Writes().back(), std::make_pair(Reg::StreamingCommand, 3U));
}

TEST_F(Digi003AvidControl, QuiesceFailureStillAllowsFinalStopAndStopTimeoutCannotClaimIdle) {
    Assign();
    ASSERT_EQ(control->Enable(), kIOReturnSuccess);
    bus.failAt = bus.ops.size();
    EXPECT_EQ(control->QuiesceBeforeHostStop(), kIOReturnError);
    bus.failAt.reset();
    bus.hook = {};
    EXPECT_EQ(control->Stop(), kIOReturnTimeout);
    EXPECT_EQ(control->CurrentState(), State::NeedsCleanup);
    bus.values[Reg::StreamingState] = 3;
    EXPECT_EQ(control->Stop(), kIOReturnSuccess);
    EXPECT_EQ(control->CurrentState(), State::Idle);
}

TEST_F(Digi003AvidControl, IdleRateChangeWaitsForFinalStopWithoutClearingChannels) {
    ASSERT_EQ(control->ApplyClockIdle(96000), kIOReturnSuccess);
    const std::vector<std::pair<Reg, uint32_t>> expected{
        {Reg::StreamingCommand, 3}, {Reg::LocalRate, 3}};
    EXPECT_EQ(bus.Writes(), expected);
    EXPECT_EQ(control->CurrentState(), State::Idle);
    ASSERT_EQ(control->Prepare(96000), kIOReturnSuccess);
    EXPECT_EQ(control->CurrentState(), State::Prepared);
}

TEST_F(Digi003AvidControl, IdleStopTimeoutNeverWritesRequestedRate) {
    bus.hook = {};
    EXPECT_EQ(control->ApplyClockIdle(96000), kIOReturnTimeout);
    const std::vector<std::pair<Reg, uint32_t>> expected{{Reg::StreamingCommand, 3}};
    EXPECT_EQ(bus.Writes(), expected);
    EXPECT_EQ(control->CurrentState(), State::NeedsCleanup);
}

TEST_F(Digi003Control, InternalClockInspectionIsReadOnly) {
    const auto observation = control->InspectClock();
    ASSERT_TRUE(observation);
    EXPECT_EQ(observation->source, Digi::ClockSource::Internal);
    EXPECT_EQ(observation->localRateHz, 48000U);
    EXPECT_FALSE(observation->externalRateHz);
    EXPECT_FALSE(observation->externalDetected);
    EXPECT_EQ(bus.ops.size(), 2U);
    EXPECT_TRUE(bus.Writes().empty());
}

TEST_F(Digi003Control, IdleRateTransactionsVerifyBothDirectionsAcrossAllReferenceRates) {
    for (const uint32_t rate : {44100U, 48000U, 88200U, 96000U, 48000U, 44100U}) {
        ASSERT_EQ(control->ApplyClockIdle(rate), kIOReturnSuccess);
        EXPECT_EQ(bus.values[Reg::LocalRate], *Digi::EncodeRate(rate));
        EXPECT_EQ(control->CurrentState(), State::Idle);
        EXPECT_EQ(control->LastClockRollbackStatus(), kIOReturnSuccess);
    }
    const auto count = bus.Writes().size();
    ASSERT_EQ(control->ApplyClockIdle(44100), kIOReturnSuccess);
    EXPECT_EQ(bus.Writes().size(), count);
}

TEST_F(Digi003Control, IdleRateReadbackFailureRestoresPriorRateAndPreservesPrimaryError) {
    bus.ignoreRateWrite = true;
    EXPECT_EQ(control->ApplyClockIdle(96000), kIOReturnNotReady);
    EXPECT_EQ(control->CurrentState(), State::Idle);
    EXPECT_EQ(control->LastClockRollbackStatus(), kIOReturnSuccess);
    EXPECT_EQ(bus.values[Reg::LocalRate], 1U);
    EXPECT_EQ(bus.Writes().back(), std::make_pair(Reg::LocalRate, 1U));
}

TEST_F(Digi003Control, IdleRateWriteErrorStillRestoresPotentiallyChangedHardware) {
    bus.failAt = 4; // source/rate reads, stop, clear, then rate write
    EXPECT_NE(control->ApplyClockIdle(96000), kIOReturnSuccess);
    EXPECT_EQ(bus.values[Reg::LocalRate], 1U);
    EXPECT_EQ(control->CurrentState(), State::Idle);
    EXPECT_EQ(control->LastClockRollbackStatus(), kIOReturnSuccess);
}

TEST_F(Digi003Control, IdleRollbackFailureKeepsAdmissionClosedEvenAfterStop) {
    bus.ignoreRateWrite = true;
    bus.failAt = 7; // rollback write after failed requested-rate readback
    EXPECT_EQ(control->ApplyClockIdle(96000), kIOReturnNotReady);
    EXPECT_NE(control->LastClockRollbackStatus(), kIOReturnSuccess);
    EXPECT_EQ(control->CurrentState(), State::NeedsCleanup);
    const auto count = bus.ops.size();
    EXPECT_EQ(control->Stop(), kIOReturnNotReady);
    EXPECT_EQ(control->Prepare(48000), kIOReturnNotReady);
    EXPECT_EQ(control->ApplyClockIdle(48000), kIOReturnNotReady);
    EXPECT_EQ(bus.ops.size(), count);
}

TEST_F(Digi003Control, RouteChangeDuringIdleRateWritePreventsRollbackToStaleNode) {
    bus.hook = [&](const DigiBus::Op& op) {
        if (op.write && op.reg == Reg::LocalRate) InvalidateRoute();
    };
    EXPECT_NE(control->ApplyClockIdle(96000), kIOReturnSuccess);
    EXPECT_NE(control->LastClockRollbackStatus(), kIOReturnSuccess);
    EXPECT_EQ(bus.Writes().size(), 3U);
    EXPECT_EQ(control->CurrentState(), State::NeedsCleanup);
}

TEST_F(Digi003Control, CancellationDuringIdleRateWritePreventsRollbackSubmissions) {
    bus.hook = [&](const DigiBus::Op& op) {
        if (op.write && op.reg == Reg::LocalRate) cancel.store(true);
    };
    EXPECT_NE(control->ApplyClockIdle(96000), kIOReturnSuccess);
    EXPECT_EQ(control->LastClockRollbackStatus(), kIOReturnAborted);
    EXPECT_EQ(bus.Writes().size(), 3U);
    EXPECT_EQ(control->CurrentState(), State::NeedsCleanup);
}

TEST_F(Digi003Control, IdleStopFailureNeverAttemptsToProgramRate) {
    bus.failAt = 2;
    EXPECT_NE(control->ApplyClockIdle(96000), kIOReturnSuccess);
    EXPECT_EQ(control->CurrentState(), State::NeedsCleanup);
    EXPECT_EQ(bus.values[Reg::LocalRate], 1U);
    const auto writes = bus.Writes();
    EXPECT_TRUE(std::none_of(writes.begin(), writes.end(), [](const auto& write) {
        return write.first == Reg::LocalRate;
    }));
}

TEST_F(Digi003Control, IdleRateRefusesActiveExternalAndUnsupportedRequestsWithoutWrites) {
    EXPECT_EQ(control->ApplyClockIdle(192000), kIOReturnUnsupported);
    EXPECT_TRUE(bus.ops.empty());
    bus.values[Reg::ClockSource] = 3;
    EXPECT_EQ(control->ApplyClockIdle(96000), kIOReturnUnsupported);
    EXPECT_TRUE(bus.Writes().empty());
    bus.values[Reg::ClockSource] = 0;
    Assign();
    const auto count = bus.ops.size();
    EXPECT_EQ(control->ApplyClockIdle(44100), kIOReturnNotReady);
    EXPECT_EQ(bus.ops.size(), count);
}

TEST_F(Digi003Control, ExternalClockIsObservedButNeverSilentlyChanged) {
    bus.values[Reg::ClockSource] = 3;
    bus.values[Reg::ExternalRate] = 2;
    const auto observation = control->InspectClock();
    ASSERT_TRUE(observation);
    EXPECT_EQ(observation->source, Digi::ClockSource::WordClock);
    EXPECT_EQ(observation->externalRateHz, 88200U);
    EXPECT_TRUE(observation->externalDetected);
    EXPECT_EQ(control->Prepare(48000), kIOReturnUnsupported);
    EXPECT_EQ(control->CurrentState(), State::Idle);
    EXPECT_TRUE(bus.Writes().empty());
}

TEST_F(Digi003Control, MissingOrInvalidExternalRateCannotBecomeSuccessShapedClockData) {
    bus.values[Reg::ClockSource] = 1;
    bus.values[Reg::ExternalClockDetected] = 0;
    auto observation = control->InspectClock();
    ASSERT_TRUE(observation);
    EXPECT_FALSE(observation->externalRateHz);
    EXPECT_EQ(bus.ops.size(), 3U);
    bus.values[Reg::ExternalClockDetected] = 1;
    bus.values[Reg::ExternalRate] = 0xf;
    observation = control->InspectClock();
    ASSERT_FALSE(observation);
    EXPECT_EQ(observation.error(), kIOReturnNotReady);
    EXPECT_TRUE(bus.Writes().empty());
}

TEST_F(Digi003Control, InvalidRatesAndClockCodesNeverWriteHardware) {
    EXPECT_EQ(control->Prepare(192000), kIOReturnUnsupported);
    EXPECT_TRUE(bus.ops.empty());
    bus.values[Reg::ClockSource] = 0xf;
    EXPECT_EQ(control->Prepare(48000), kIOReturnBadArgument);
    bus.values[Reg::ClockSource] = 0;
    bus.values[Reg::LocalRate] = 0xf;
    EXPECT_EQ(control->Prepare(48000), kIOReturnBadArgument);
    EXPECT_TRUE(bus.Writes().empty());
}

TEST_F(Digi003Control, PrepareStopsClearsSettlesAndVerifiesRateBeforeAssignment) {
    const auto began = ASFW::Audio::Session::UptimeMilliseconds();
    ASSERT_EQ(control->Prepare(96000), kIOReturnSuccess);
    EXPECT_GE(ASFW::Audio::Session::UptimeMilliseconds() - began, 50U);
    EXPECT_EQ(control->CurrentState(), State::Prepared);
    const std::vector<std::pair<Reg, uint32_t>> expected{
        {Reg::StreamingCommand, 3}, {Reg::IsochChannels, 0}, {Reg::LocalRate, 3}};
    EXPECT_EQ(bus.Writes(), expected);
    ASSERT_EQ(control->AssignChannels(5, 17), kIOReturnSuccess);
    EXPECT_EQ(control->CurrentState(), State::Assigned);
    EXPECT_EQ(bus.Writes().back(), std::make_pair(Reg::IsochChannels, 0x00110005U));
}

TEST_F(Digi003Control, ReadbackMismatchRollsBackAndPreservesFailure) {
    bus.ignoreRateWrite = true;
    EXPECT_EQ(control->Prepare(96000), kIOReturnNotReady);
    EXPECT_EQ(control->CurrentState(), State::Idle);
    EXPECT_EQ(control->LastCleanupStatus(), kIOReturnSuccess);
    const auto writes = bus.Writes();
    ASSERT_GE(writes.size(), 2U);
    EXPECT_EQ(writes[writes.size() - 2], std::make_pair(Reg::StreamingCommand, 3U));
    EXPECT_EQ(writes.back(), std::make_pair(Reg::IsochChannels, 0U));
}

TEST_F(Digi003Control, AllFourReferenceRateCodesRoundTripThroughRealRegisterIO) {
    for (uint32_t code = 0; code < Digi::kSampleRates.size(); ++code) {
        ASSERT_EQ(control->Prepare(Digi::kSampleRates[code]), kIOReturnSuccess);
        EXPECT_EQ(bus.values[Reg::LocalRate], code);
        ASSERT_EQ(control->Stop(), kIOReturnSuccess);
    }
}

TEST_F(Digi003Control, StagePreconditionsCannotEnableOrReconfigureAnActiveDevice) {
    EXPECT_EQ(control->Enable(), kIOReturnNotReady);
    EXPECT_EQ(control->AssignChannels(5, 17), kIOReturnNotReady);
    EXPECT_TRUE(bus.ops.empty());
    Assign();
    const auto count = bus.ops.size();
    EXPECT_EQ(control->Prepare(48000), kIOReturnNotReady);
    EXPECT_EQ(control->AssignChannels(7, 19), kIOReturnNotReady);
    EXPECT_EQ(bus.ops.size(), count);
}

TEST_F(Digi003Control, InvalidOrSharedChannelsRollBackBeforeAnyAssignmentWrite) {
    for (const auto [playback, capture] : {std::pair{64U, 17U}, {5U, 64U}, {5U, 5U}}) {
        ASSERT_EQ(control->Prepare(48000), kIOReturnSuccess);
        const auto before = bus.Writes().size();
        EXPECT_EQ(control->AssignChannels(playback, capture), kIOReturnBadArgument);
        EXPECT_EQ(bus.Writes().size(), before + 2U);
        EXPECT_EQ(control->CurrentState(), State::Idle);
    }
}

TEST_F(Digi003Control, EnableUsesBoundedStateCountdownAndNeverClaimsPacketReadiness) {
    for (uint32_t state = 0; state <= 3; ++state) {
        Assign();
        bus.values[Reg::StreamingState] = state;
        const auto before = bus.Writes().size();
        const auto began = ASFW::Audio::Session::UptimeMilliseconds();
        ASSERT_EQ(control->Enable(), kIOReturnSuccess);
        EXPECT_EQ(control->CurrentState(), State::Enabled);
        const uint32_t commands = state == 0 ? 1 : state - 1;
        const auto writes = bus.Writes();
        ASSERT_EQ(writes.size(), before + commands);
        for (uint32_t index = 0; index < commands; ++index) {
            EXPECT_EQ(writes[before + index],
                      std::make_pair(Reg::StreamingCommand, commands - index));
        }
        EXPECT_GE(ASFW::Audio::Session::UptimeMilliseconds() - began, 20U * commands);
        ASSERT_EQ(control->Stop(), kIOReturnSuccess);
    }
}

TEST_F(Digi003Control, UnknownStreamingStateIsRefusedAndCleanedUp) {
    Assign();
    bus.values[Reg::StreamingState] = 0xffffffffU;
    const auto before = bus.Writes().size();
    EXPECT_EQ(control->Enable(), kIOReturnUnsupported);
    EXPECT_EQ(control->CurrentState(), State::Idle);
    EXPECT_EQ(bus.Writes().size(), before + 2U);
}

TEST_F(Digi003Control, StopAndRestartRepeatStreamRegisterRecipeWithoutSurfaceWrites) {
    for (uint32_t run = 0; run < 2; ++run) {
        bus.ops.clear();
        ASSERT_EQ(control->Prepare(48000), kIOReturnSuccess);
        ASSERT_EQ(control->AssignChannels(0, 1), kIOReturnSuccess);
        bus.values[Reg::StreamingState] = 3;
        ASSERT_EQ(control->Enable(), kIOReturnSuccess);
        ASSERT_EQ(control->Stop(), kIOReturnSuccess);
        const std::vector<std::pair<Reg, uint32_t>> expected{
            {Reg::StreamingCommand, 3}, {Reg::IsochChannels, 0},
            {Reg::LocalRate, 1}, {Reg::IsochChannels, 0x00010000},
            {Reg::StreamingCommand, 2}, {Reg::StreamingCommand, 1},
            {Reg::StreamingCommand, 3}, {Reg::IsochChannels, 0}};
        EXPECT_EQ(bus.Writes(), expected) << run;
        EXPECT_EQ(control->CurrentState(), State::Idle);
        const auto count = bus.ops.size();
        EXPECT_EQ(control->Stop(), kIOReturnSuccess);
        EXPECT_EQ(bus.ops.size(), count);
    }
}

TEST_F(Digi003Control, ChangedClockBeforeEnableIsNotOverwritten) {
    Assign();
    bus.values[Reg::ClockSource] = 2;
    EXPECT_EQ(control->Enable(), kIOReturnNotReady);
    EXPECT_EQ(bus.values[Reg::ClockSource], 2U);
    EXPECT_EQ(control->CurrentState(), State::Idle);
}

TEST_F(Digi003Control, EveryPrepareTransactionFailureIsExplicitAndWritesAreRolledBack) {
    // Initial clock reads, stop, clear, rate write, and both rate readback reads.
    for (std::size_t index = 0; index < 7; ++index) {
        bus.ops.clear();
        bus.failAt = index;
        EXPECT_EQ(control->Prepare(48000), kIOReturnError) << index;
        EXPECT_EQ(control->CurrentState(), State::Idle) << index;
        if (index < 2) EXPECT_TRUE(bus.Writes().empty());
        else EXPECT_EQ(bus.Writes().back(), std::make_pair(Reg::IsochChannels, 0U));
    }
}

TEST_F(Digi003Control, FailedAssignmentAndEnableBothRollBack) {
    ASSERT_EQ(control->Prepare(48000), kIOReturnSuccess);
    bus.failAt = bus.ops.size();
    EXPECT_EQ(control->AssignChannels(5, 17), kIOReturnError);
    EXPECT_EQ(control->CurrentState(), State::Idle);
    bus.failAt.reset();
    Assign();
    bus.failAt = bus.ops.size() + 3U; // clock reads, streaming state, enable write
    EXPECT_EQ(control->Enable(), kIOReturnError);
    EXPECT_EQ(control->CurrentState(), State::Idle);
    EXPECT_EQ(bus.Writes().back(), std::make_pair(Reg::IsochChannels, 0U));
}

TEST_F(Digi003Control, EveryEnableReadFailureRollsBack) {
    for (std::size_t index = 0; index < 3; ++index) {
        bus.failAt.reset();
        Assign();
        bus.failAt = bus.ops.size() + index;
        EXPECT_EQ(control->Enable(), kIOReturnError) << index;
        EXPECT_EQ(control->CurrentState(), State::Idle) << index;
        EXPECT_EQ(bus.Writes().back(), std::make_pair(Reg::IsochChannels, 0U));
    }
}

TEST_F(Digi003Control, FailedChannelClearCannotClaimAnIdleDevice) {
    Assign();
    bus.failAt = bus.ops.size() + 1U;
    EXPECT_EQ(control->Stop(), kIOReturnError);
    EXPECT_EQ(control->CurrentState(), State::NeedsCleanup);
    EXPECT_EQ(control->LastCleanupStatus(), kIOReturnError);
    bus.failAt.reset();
    EXPECT_EQ(control->Stop(), kIOReturnSuccess);
}

TEST_F(Digi003Control, StopClearsChannelsEvenIfStopCommandFailsAndCanBeRetried) {
    Assign();
    bus.failAt = bus.ops.size();
    EXPECT_EQ(control->Stop(), kIOReturnError);
    EXPECT_EQ(control->CurrentState(), State::NeedsCleanup);
    EXPECT_EQ(control->LastCleanupStatus(), kIOReturnError);
    EXPECT_EQ(bus.Writes().back(), std::make_pair(Reg::IsochChannels, 0U));
    bus.failAt.reset();
    EXPECT_EQ(control->Stop(), kIOReturnSuccess);
    EXPECT_EQ(control->CurrentState(), State::Idle);
    const auto count = bus.ops.size();
    EXPECT_EQ(control->Stop(), kIOReturnSuccess);
    EXPECT_EQ(bus.ops.size(), count);
}

TEST_F(Digi003Control, CleanupFailureDoesNotReplacePrimaryErrorOrPermitRestart) {
    Assign();
    bus.values[Reg::StreamingState] = 4;
    bus.failAt = bus.ops.size() + 3; // primary: unknown state; cleanup: failed stop
    EXPECT_EQ(control->Enable(), kIOReturnUnsupported);
    EXPECT_EQ(control->LastCleanupStatus(), kIOReturnError);
    EXPECT_EQ(control->CurrentState(), State::NeedsCleanup);
    const auto count = bus.ops.size();
    EXPECT_EQ(control->Prepare(48000), kIOReturnNotReady);
    EXPECT_EQ(bus.ops.size(), count);
}

TEST_F(Digi003Control, CancellationBeforeSubmissionIssuesNoTraffic) {
    cancel.store(true);
    EXPECT_EQ(control->Prepare(48000), kIOReturnAborted);
    EXPECT_TRUE(bus.ops.empty());
}

TEST_F(Digi003Control, CancellationOfHeldWriteCancelsHandleAndDefersCleanup) {
    ASSERT_EQ(control->Prepare(48000), kIOReturnSuccess);
    bus.holdAt = bus.ops.size();
    bus.hook = [&](const auto&) { cancel.store(true); };
    EXPECT_EQ(control->AssignChannels(5, 17), kIOReturnAborted);
    EXPECT_EQ(control->CurrentState(), State::NeedsCleanup);
    EXPECT_EQ(control->LastCleanupStatus(), kIOReturnAborted);
    ASSERT_EQ(bus.cancelled.size(), 1U);
    const auto count = bus.ops.size();
    bus.DeliverLate();
    EXPECT_EQ(bus.ops.size(), count);
    bus.hook = {};
    cancel.store(false);
    EXPECT_EQ(control->Stop(), kIOReturnSuccess);
}

TEST_F(Digi003Control, CancellationAfterFirstEnableWritePreventsSecondCountdownWrite) {
    Assign();
    bus.values[Reg::StreamingState] = 3;
    bus.hook = [&](const auto& op) {
        if (op.write && op.reg == Reg::StreamingCommand && op.value == 2) cancel.store(true);
    };
    const auto before = bus.Writes().size();
    EXPECT_EQ(control->Enable(), kIOReturnAborted);
    EXPECT_EQ(bus.Writes().size(), before + 1U);
    EXPECT_EQ(control->CurrentState(), State::NeedsCleanup);
}

TEST_F(Digi003Control, CancellationDuringSettlingIsObservedWithoutAnotherCommand) {
    Assign();
    bus.values[Reg::StreamingState] = 3;
    std::jthread canceller;
    bus.hook = [&](const auto& op) {
        if (op.write && op.reg == Reg::StreamingCommand && op.value == 2) {
            canceller = std::jthread([&] {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                cancel.store(true, std::memory_order_release);
            });
        }
    };
    const auto before = bus.Writes().size();
    EXPECT_EQ(control->Enable(), kIOReturnAborted);
    canceller.join();
    EXPECT_EQ(bus.Writes().size(), before + 1U);
    EXPECT_EQ(control->CurrentState(), State::NeedsCleanup);
}

TEST_F(Digi003Control, ResetDuringCompletionNeverWritesThroughOldOrNewRoute) {
    ASSERT_EQ(control->Prepare(48000), kIOReturnSuccess);
    bus.hook = [&](const auto&) { InvalidateRoute(); };
    const auto before = bus.ops.size();
    EXPECT_EQ(control->AssignChannels(5, 17), kIOReturnOffline);
    EXPECT_EQ(control->CurrentState(), State::NeedsCleanup);
    EXPECT_EQ(control->LastCleanupStatus(), kIOReturnOffline);
    EXPECT_EQ(bus.ops.size(), before + 1U);
    bus.hook = {};
    EXPECT_EQ(control->Stop(), kIOReturnOffline);
    EXPECT_EQ(bus.ops.size(), before + 1U);
}

TEST_F(Digi003Control, StaleRouteIsRejectedBeforeAnySubmission) {
    InvalidateRoute();
    EXPECT_EQ(control->Prepare(48000), kIOReturnOffline);
    EXPECT_TRUE(bus.ops.empty());
}

TEST_F(Digi003Control, DisconnectAndSameGenerationRebindCannotReuseOldRoute) {
    Assign();
    registry.MarkLost(rom.gen, rom.nodeId);
    (void)registry.UpsertFromROM(rom, Discovery::LinkPolicy{});
    const auto count = bus.ops.size();
    EXPECT_EQ(control->Enable(), kIOReturnOffline);
    EXPECT_EQ(control->Stop(), kIOReturnOffline);
    EXPECT_EQ(bus.ops.size(), count);
}

TEST_F(Digi003Control, ResetInvalidationWithoutRediscoveryBlocksTraffic) {
    Assign();
    registry.InvalidateLiveMappingsForBusReset();
    const auto count = bus.ops.size();
    EXPECT_EQ(control->Enable(), kIOReturnOffline);
    EXPECT_EQ(control->Stop(), kIOReturnOffline);
    EXPECT_EQ(bus.ops.size(), count);
}

TEST_F(Digi003Control, ShortReadFailsWithoutFabricatingAValue) {
    bus.shortRead = Reg::LocalRate;
    const auto result = control->InspectClock();
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error(), kIOReturnUnderrun);
    EXPECT_TRUE(bus.Writes().empty());
}

TEST_F(Digi003Control, LostCompletionTimesOutCancelsAndCannotResumeAfterDestruction) {
    bus.holdAt = 0;
    const auto result = control->InspectClock();
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error(), kIOReturnTimeout);
    ASSERT_EQ(bus.cancelled.size(), 1U);
    control.reset();
    bus.DeliverLate();
    EXPECT_EQ(bus.ops.size(), 1U);
}

TEST_F(Digi003Control, TimedOutEnableWriteIsUncertainAndMustBeStoppedAndCleared) {
    Assign();
    bus.holdAt = bus.ops.size() + 3U;
    EXPECT_EQ(control->Enable(), kIOReturnTimeout);
    EXPECT_EQ(control->CurrentState(), State::Idle);
    EXPECT_EQ(control->LastCleanupStatus(), kIOReturnSuccess);
    ASSERT_EQ(bus.cancelled.size(), 1U);
    EXPECT_EQ(bus.Writes().back(), std::make_pair(Reg::IsochChannels, 0U));
    const auto count = bus.ops.size();
    bus.DeliverLate();
    EXPECT_EQ(bus.ops.size(), count);
    EXPECT_EQ(control->CurrentState(), State::Idle);
}

TEST_F(Digi003Control, NotificationAddressIsOneEightByteBigEndianBlockWrite) {
    ASSERT_EQ(control->RegisterNotifications(1, Digi::kNotificationWindowStart + 4), kIOReturnSuccess);
    ASSERT_EQ(bus.notificationWrites.size(), 1U);
    const std::vector<uint8_t> expected{0xff, 0xc1, 0xff, 0xff, 0xe0, 0, 0, 4};
    EXPECT_EQ(bus.notificationWrites[0], expected);
    EXPECT_EQ(bus.ops.size(), 1U);
}

TEST_F(Digi003Control, InvalidNotificationAddressOrLocalNodeNeverReachesBus) {
    for (const auto offset : {Digi::kNotificationWindowStart - 4, Digi::kNotificationWindowStart + 1,
                             Digi::kNotificationWindowEnd - 3, uint64_t{0x1000000000000ULL}}) {
        EXPECT_EQ(control->RegisterNotifications(1, offset), kIOReturnBadArgument);
    }
    EXPECT_EQ(control->RegisterNotifications(63, Digi::kNotificationWindowStart), kIOReturnBadArgument);
    EXPECT_EQ(control->RegisterNotifications(0xffff, Digi::kNotificationWindowStart), kIOReturnBadArgument);
    EXPECT_TRUE(bus.ops.empty());
}

TEST_F(Digi003Control, CancelledBlockWriteIsSafeAfterItsOwnedIOCopyIsDestroyed) {
    bus.holdAt = 0;
    bus.hook = [&](const auto&) { cancel.store(true); };
    EXPECT_EQ(control->RegisterNotifications(1, Digi::kNotificationWindowStart), kIOReturnAborted);
    ASSERT_EQ(bus.cancelled.size(), 1U);
    control.reset();
    bus.DeliverLate(); // Exercises ProtocolRegisterIO::WriteBlock's late callback under ASan.
    EXPECT_EQ(bus.ops.size(), 1U);
}

TEST_F(Digi003Control, ClockReadHonorsCallerBudgetAndZeroBudgetMakesNoRequest) {
    auto clock = control->InspectClock(0);
    ASSERT_FALSE(clock);
    EXPECT_EQ(clock.error(), kIOReturnTimeout);
    EXPECT_TRUE(bus.ops.empty());
    bus.holdAt = 0;
    const auto began = ASFW::Audio::Session::UptimeMilliseconds();
    clock = control->InspectClock(10);
    const auto elapsed = ASFW::Audio::Session::UptimeMilliseconds() - began;
    ASSERT_FALSE(clock);
    EXPECT_EQ(clock.error(), kIOReturnTimeout);
    EXPECT_GE(elapsed, 10U);
    EXPECT_LT(elapsed, 500U); // Must not silently use the default 1500 ms budget.
    EXPECT_EQ(bus.cancelled.size(), 1U);
}

class Digi003Family : public Digi003Control {
protected:
    std::unique_ptr<Digi::Digi003Notifications> notifications;
    std::optional<Digi::Digi003FamilyDriver> family;

    void SetUp() override {
        Digi003Control::SetUp();
        notifications = std::make_unique<Digi::Digi003Notifications>(registry);
        const ASFW::Protocols::Ports::ProtocolRegisterIO io{
            bus, bus, registry, *registry.CurrentRoute(rom.bib.guid)};
        family.emplace(io, bus, *notifications);
        family->SetTeardownCancelToken(&cancel);
    }

    ASFW::Audio::AudioDuplexChannels Channels() const {
        return {.deviceToHostIsoChannel = 17, .hostToDeviceIsoChannel = 5};
    }

    void ConfigureAndAssign() {
        ASSERT_TRUE(family->Configure(Channels(), {.sampleRateHz = 48000}));
        ASSERT_TRUE(family->AssignChannels(Channels()));
    }

    void EnableFamily() {
        ConfigureAndAssign();
        ASSERT_TRUE(family->ArmDeviceRx());
        ASSERT_TRUE(family->ArmDeviceTxAndEnable());
    }

    uint64_t Endpoint() const {
        EXPECT_FALSE(bus.notificationWrites.empty());
        return FW::ReadBE64(bus.notificationWrites.back().data()) & 0x0000ffffffffffffULL;
    }

    Async::LocalRequestResult Deliver(uint64_t offset, uint32_t value = 0xdeadbeef,
                                      uint16_t source = 0xffc2, uint32_t generation = 1,
                                      uint8_t tCode = 0, std::size_t bytes = 4) {
        std::array<uint8_t, 8> payload{};
        FW::WriteBE32(payload.data(), value);
        return notifications->HandleLocalRequest({
            .destOffset = offset, .tCode = tCode, .sourceID = source, .generation = generation,
            .quadletData = 0x01020304, // Payload, not this alternate representation, is authoritative.
            .writePayload = {payload.data(), bytes}, .dataLength = static_cast<uint32_t>(bytes)});
    }
};

TEST_F(Digi003Family, GeometryIsReadOnlyAndAllStreamFieldsAgree) {
    ASSERT_EQ(family->LoadGeometry(), kIOReturnSuccess);
    ASSERT_TRUE(family->RuntimeCaps());
    const auto caps = *family->RuntimeCaps();
    EXPECT_EQ(caps.sampleRateHz, 48000U);
    EXPECT_EQ(caps.hostInputPcmChannels, 18U);
    EXPECT_EQ(caps.hostOutputPcmChannels, 18U);
    EXPECT_EQ(caps.deviceToHostAm824Slots, 19U);
    EXPECT_EQ(caps.hostToDeviceAm824Slots, 19U);
    EXPECT_EQ(caps.deviceToHostStreamCount, 1U);
    EXPECT_EQ(caps.hostToDeviceStreamCount, 1U);
    EXPECT_EQ(caps.deviceToHostIsoChannel, 0xff);
    EXPECT_EQ(caps.hostToDeviceIsoChannel, 0xff);
    EXPECT_EQ(caps.deviceToHostStreams[0].isoChannel, 0xff);
    EXPECT_EQ(caps.hostToDeviceStreams[0].am824Slots, 19U);
    EXPECT_TRUE(bus.Writes().empty());
}

TEST_F(Digi003Family, NormalLifecycleMapsToFamilyStagesAndStopsBothDirections) {
    ConfigureAndAssign();
    ASSERT_TRUE(family->RuntimeCaps());
    const auto caps = *family->RuntimeCaps();
    EXPECT_EQ(caps.deviceToHostIsoChannel, 17);
    EXPECT_EQ(caps.deviceToHostStreams[0].isoChannel, 17);
    EXPECT_EQ(caps.hostToDeviceIsoChannel, 5);
    EXPECT_EQ(caps.hostToDeviceStreams[0].isoChannel, 5);
    const auto before = bus.ops.size();
    auto rx = family->ArmDeviceRx();
    ASSERT_TRUE(rx);
    EXPECT_EQ(bus.ops.size(), before);
    EXPECT_EQ(rx->phase, ASFW::Audio::DuplexRestartPhase::kDeviceRxProgrammed);
    auto tx = family->ArmDeviceTxAndEnable();
    ASSERT_TRUE(tx);
    EXPECT_EQ(tx->phase, ASFW::Audio::DuplexRestartPhase::kDeviceTxArmed);
    const auto confirm = family->Confirm();
    ASSERT_TRUE(confirm);
    EXPECT_EQ(confirm->generation.value, 1U);
    EXPECT_EQ(confirm->channels.CaptureChannel(0), 17);
    EXPECT_EQ(confirm->appliedClock.sampleRateHz, 48000U);
    EXPECT_TRUE(family->GetResourcePolicy().capture.reserveHostResources);
    EXPECT_TRUE(family->GetResourcePolicy().playback.reserveHostResources);
    EXPECT_TRUE(family->GetStopPolicy().stopHostContextsBeforeDevice);
    EXPECT_EQ(family->PostEnableDelayMs(), 0U);
    EXPECT_EQ(family->Stop(), kIOReturnSuccess);
    EXPECT_FALSE(family->RuntimeCaps());
    EXPECT_FALSE(family->LastNotification());
}

TEST_F(Digi003Family, UnsupportedRateAndMultistreamFailBeforeNotificationOrRegisterTraffic) {
    for (const auto rate : {32000U, 176400U, 192000U}) {
        const auto result = family->Configure(Channels(), {.sampleRateHz = rate});
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error(), kIOReturnUnsupported);
    }
    auto channels = Channels();
    channels.playbackStreamCount = 2;
    const auto result = family->Configure(channels, {.sampleRateHz = 48000});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error(), kIOReturnBadArgument);
    EXPECT_TRUE(bus.ops.empty());
}

TEST_F(Digi003Family, AllFourRatesConfigureWithoutChangingCatalogQualification) {
    for (const auto rate : {44100U, 48000U, 88200U, 96000U}) {
        const auto result = family->Configure(Channels(), {.sampleRateHz = rate});
        ASSERT_TRUE(result);
        EXPECT_EQ(result->appliedClock.sampleRateHz, rate);
        EXPECT_EQ(result->runtimeCaps.sampleRateHz, rate);
        EXPECT_EQ(family->Stop(), kIOReturnSuccess);
    }
}

TEST_F(Digi003Family, StageOrderCannotEnableBeforeRXOrConfirmBeforeEnable) {
    EXPECT_FALSE(family->ArmDeviceRx());
    EXPECT_FALSE(family->ArmDeviceTxAndEnable());
    EXPECT_FALSE(family->Confirm());
    EXPECT_TRUE(bus.ops.empty());
    ConfigureAndAssign();
    const auto before = bus.ops.size();
    EXPECT_FALSE(family->ArmDeviceTxAndEnable());
    EXPECT_FALSE(family->Confirm());
    EXPECT_EQ(family->LoadGeometry(), kIOReturnNotReady);
    EXPECT_EQ(bus.ops.size(), before);
    ASSERT_TRUE(family->ArmDeviceRx());
    EXPECT_FALSE(family->ArmDeviceRx());
    ASSERT_TRUE(family->ArmDeviceTxAndEnable());
}

TEST_F(Digi003Family, OpaqueNotificationsReplaceRatherThanOrAndZeroIsAnObservation) {
    ASSERT_TRUE(family->Configure(Channels(), {.sampleRateHz = 48000}));
    EXPECT_FALSE(family->LastNotification());
    EXPECT_EQ(Deliver(Endpoint(), 1).rcode, Async::ResponseCode::Complete);
    EXPECT_EQ(Deliver(Endpoint(), 2, 0xffc2, 1, 1).rcode, Async::ResponseCode::Complete);
    auto snapshot = family->LastNotification();
    ASSERT_TRUE(snapshot);
    EXPECT_EQ(snapshot->lastMessage, 2U);
    EXPECT_EQ(snapshot->receivedCount, 2U);
    EXPECT_EQ(Deliver(Endpoint(), 0).rcode, Async::ResponseCode::Complete);
    snapshot = family->LastNotification();
    ASSERT_TRUE(snapshot);
    EXPECT_EQ(snapshot->lastMessage, 0U);
    EXPECT_EQ(snapshot->receivedCount, 3U);
}

TEST_F(Digi003Family, NotificationsMustMatchSourceGenerationAndExactAddress) {
    ASSERT_TRUE(family->Configure(Channels(), {.sampleRateHz = 48000}));
    EXPECT_EQ(Deliver(Endpoint(), 1, 0xffc3).rcode, Async::ResponseCode::Complete);
    EXPECT_EQ(Deliver(Endpoint(), 1, 0xffc2, 2).rcode, Async::ResponseCode::Complete);
    EXPECT_EQ(Deliver(Endpoint() + 4, 1).rcode, Async::ResponseCode::Complete);
    EXPECT_FALSE(family->LastNotification());
    EXPECT_EQ(Deliver(Endpoint(), 8).rcode, Async::ResponseCode::Complete);
    ASSERT_TRUE(family->LastNotification());
    EXPECT_EQ(family->LastNotification()->receivedCount, 1U);
}

TEST_F(Digi003Family, MalformedNotificationsAreExplicitlyRejectedAndNeverPublished) {
    ASSERT_TRUE(family->Configure(Channels(), {.sampleRateHz = 48000}));
    for (const auto size : {0U, 3U, 5U, 8U}) {
        EXPECT_EQ(Deliver(Endpoint(), 1, 0xffc2, 1, 0, size).rcode, Async::ResponseCode::TypeError);
    }
    for (const uint8_t tCode : {4, 5, 9}) {
        EXPECT_EQ(Deliver(Endpoint(), 1, 0xffc2, 1, tCode).rcode, Async::ResponseCode::TypeError);
    }
    EXPECT_EQ(Deliver(Endpoint() + 1).rcode, Async::ResponseCode::AddressError);
    auto request = Async::LocalRequestContext{.destOffset = Endpoint(), .tCode = 1,
        .sourceID = 0xffc2, .generation = 1, .dataLength = 8};
    const std::array<uint8_t, 4> bytes{0, 0, 0, 1};
    request.writePayload = bytes;
    EXPECT_EQ(notifications->HandleLocalRequest(request).rcode, Async::ResponseCode::TypeError);
    EXPECT_FALSE(family->LastNotification());
    EXPECT_FALSE(Deliver(Digi::kNotificationWindowStart - 4).claimed);
    EXPECT_FALSE(Deliver(Digi::kNotificationWindowEnd).claimed);
}

TEST_F(Digi003Family, StopClosesEndpointAndRestartNeverReusesIt) {
    EnableFamily();
    const auto old = Endpoint();
    EXPECT_EQ(family->Stop(), kIOReturnSuccess);
    EXPECT_EQ(Deliver(old).rcode, Async::ResponseCode::Complete);
    ConfigureAndAssign();
    const auto next = Endpoint();
    EXPECT_NE(next, old);
    EXPECT_EQ(Deliver(old).rcode, Async::ResponseCode::Complete);
    EXPECT_FALSE(family->LastNotification());
    EXPECT_EQ(Deliver(next).rcode, Async::ResponseCode::Complete);
    EXPECT_TRUE(family->LastNotification());
}

TEST_F(Digi003Family, DestructionHasNoHiddenBusIOAndDelayedNotificationsHaveNoOwnerPointer) {
    EnableFamily();
    const auto endpoint = Endpoint();
    const auto count = bus.ops.size();
    family.reset();
    EXPECT_EQ(bus.ops.size(), count);
    EXPECT_EQ(Deliver(endpoint).rcode, Async::ResponseCode::Complete);
    const auto newMailbox = notifications->Register(*registry.CurrentRoute(rom.bib.guid));
    ASSERT_TRUE(newMailbox);
    EXPECT_NE((*newMailbox)->Offset(), endpoint);
    EXPECT_FALSE((*newMailbox)->Snapshot());
}

TEST_F(Digi003Family, NotificationRegistrationFailureCannotLeaveAnActiveMailbox) {
    bus.failAt = 0;
    const auto result = family->Configure(Channels(), {.sampleRateHz = 48000});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error(), kIOReturnError);
    const auto failedEndpoint = Endpoint();
    EXPECT_EQ(Deliver(failedEndpoint).rcode, Async::ResponseCode::Complete);
    EXPECT_FALSE(family->LastNotification());
    EXPECT_FALSE(family->RuntimeCaps());
    bus.failAt.reset();
    ASSERT_TRUE(family->Configure(Channels(), {.sampleRateHz = 48000}));
    EXPECT_NE(Endpoint(), failedEndpoint);
}

TEST_F(Digi003Family, ConfigureFailureAfterRegistrationClosesAndCleansDevice) {
    bus.failAt = 5; // endpoint, clock reads, stop, clear, then rate write
    const auto result = family->Configure(Channels(), {.sampleRateHz = 48000});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error(), kIOReturnError);
    EXPECT_EQ(family->LastCleanupStatus(), kIOReturnSuccess);
    EXPECT_FALSE(family->RuntimeCaps());
    EXPECT_FALSE(family->LastNotification());
    EXPECT_EQ(Deliver(Endpoint()).rcode, Async::ResponseCode::Complete);
}

TEST_F(Digi003Family, CancellationDuringRegistrationClosesMailboxAndCancelsOwnedBlock) {
    bus.holdAt = 0;
    bus.hook = [&](const auto&) { cancel.store(true); };
    const auto result = family->Configure(Channels(), {.sampleRateHz = 48000});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error(), kIOReturnAborted);
    ASSERT_EQ(bus.cancelled.size(), 1U);
    EXPECT_FALSE(family->LastNotification());
    const auto count = bus.ops.size();
    family.reset();
    bus.DeliverLate();
    EXPECT_EQ(bus.ops.size(), count);
}

TEST_F(Digi003Family, FailedStopRetainsCleanupObligationButNotNotificationDelivery) {
    EnableFamily();
    const auto endpoint = Endpoint();
    bus.failAt = bus.ops.size();
    EXPECT_EQ(family->Stop(), kIOReturnError);
    EXPECT_EQ(family->LastCleanupStatus(), kIOReturnError);
    EXPECT_EQ(Deliver(endpoint).rcode, Async::ResponseCode::Complete);
    EXPECT_FALSE(family->LastNotification());
    const auto count = bus.ops.size();
    EXPECT_FALSE(family->Configure(Channels(), {.sampleRateHz = 48000}));
    EXPECT_EQ(bus.ops.size(), count);
    bus.failAt.reset();
    EXPECT_EQ(family->Stop(), kIOReturnSuccess);
    ASSERT_TRUE(family->Configure(Channels(), {.sampleRateHz = 48000}));
}

TEST_F(Digi003Family, HealthReportsClockChangesWithoutInterpretingUnknownMessages) {
    EnableFamily();
    EXPECT_EQ(Deliver(Endpoint(), 0xffffffffU).rcode, Async::ResponseCode::Complete);
    auto health = family->ReadHealth(50);
    ASSERT_TRUE(health);
    EXPECT_TRUE(health->sourceLocked);
    EXPECT_TRUE(health->clockReferenceHealthy);
    EXPECT_EQ(health->notification, 0xffffffffU);
    EXPECT_EQ(health->nominalRateHz, 48000U);
    bus.values[Reg::ClockSource] = 1;
    bus.values[Reg::ExternalClockDetected] = 0;
    health = family->ReadHealth(50);
    ASSERT_TRUE(health);
    EXPECT_FALSE(health->sourceLocked);
    EXPECT_FALSE(health->clockReferenceHealthy);
    EXPECT_EQ(health->nominalRateHz, 0U);
    const auto writes = bus.Writes().size();
    const auto confirmed = family->Confirm();
    ASSERT_FALSE(confirmed);
    EXPECT_EQ(confirmed.error(), kIOReturnNotReady);
    EXPECT_EQ(bus.Writes().size(), writes);
    EXPECT_TRUE(family->LastNotification());
    EXPECT_TRUE(family->RuntimeCaps());
    ASSERT_EQ(family->Stop(), kIOReturnSuccess); // Session calls after host contexts are quiescent.
    EXPECT_FALSE(family->LastNotification());
    EXPECT_FALSE(family->RuntimeCaps());
}

TEST_F(Digi003Family, HealthTimeoutUsesCallerBudgetAndCancelsTransport) {
    ConfigureAndAssign();
    bus.holdAt = bus.ops.size();
    const auto health = family->ReadHealth(10);
    ASSERT_FALSE(health);
    EXPECT_EQ(health.error(), kIOReturnTimeout);
    EXPECT_EQ(bus.cancelled.size(), 1U);
}

TEST_F(Digi003Family, ResetDropsObservationsAndCannotSendCleanupToReplacementNode) {
    EnableFamily();
    const auto endpoint = Endpoint();
    EXPECT_EQ(Deliver(endpoint).rcode, Async::ResponseCode::Complete);
    ASSERT_TRUE(family->LastNotification());
    InvalidateRoute();
    const auto count = bus.ops.size();
    EXPECT_FALSE(family->RuntimeCaps());
    EXPECT_FALSE(family->LastNotification());
    EXPECT_EQ(Deliver(endpoint).rcode, Async::ResponseCode::Complete);
    auto health = family->ReadHealth(50);
    ASSERT_FALSE(health);
    EXPECT_EQ(health.error(), kIOReturnOffline);
    const auto confirm = family->Confirm();
    ASSERT_FALSE(confirm);
    EXPECT_EQ(confirm.error(), kIOReturnOffline);
    EXPECT_EQ(family->Stop(), kIOReturnOffline);
    EXPECT_EQ(bus.ops.size(), count);
}

TEST_F(Digi003Family, StaleBusInfoOrInvalidLocalNodeCannotProgramAnEndpoint) {
    bus.generation = FW::Generation{2};
    auto result = family->Configure(Channels(), {.sampleRateHz = 48000});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error(), kIOReturnOffline);
    bus.generation = FW::Generation{1};
    bus.localNode = 63;
    result = family->Configure(Channels(), {.sampleRateHz = 48000});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error(), kIOReturnOffline);
    EXPECT_TRUE(bus.ops.empty());
}

TEST_F(Digi003Family, SameGenerationRebindCannotDeliverOldMessagesToNewFamily) {
    EnableFamily();
    const auto old = Endpoint();
    registry.MarkLost(rom.gen, rom.nodeId);
    (void)registry.UpsertFromROM(rom, Discovery::LinkPolicy{});
    const auto count = bus.ops.size();
    EXPECT_FALSE(family->LastNotification());
    EXPECT_EQ(family->Stop(), kIOReturnOffline);
    EXPECT_EQ(bus.ops.size(), count);
    family.reset();
    const ASFW::Protocols::Ports::ProtocolRegisterIO newIO{
        bus, bus, registry, *registry.CurrentRoute(rom.bib.guid)};
    family.emplace(newIO, bus, *notifications);
    ASSERT_TRUE(family->Configure(Channels(), {.sampleRateHz = 48000}));
    EXPECT_NE(old, Endpoint());
    EXPECT_EQ(Deliver(old).rcode, Async::ResponseCode::Complete);
    EXPECT_FALSE(family->LastNotification());
}

TEST_F(Digi003Family, DuplicateCompletionsCannotRepeatDeviceChoreography) {
    bus.duplicateCompletions = true;
    EnableFamily();
    ASSERT_TRUE(family->Confirm());
    const auto writes = bus.Writes();
    EXPECT_EQ(std::count_if(writes.begin(), writes.end(), [](auto write) {
        return write.first == Reg::StreamingCommand && write.second == 1;
    }), 1);
    EXPECT_EQ(bus.notificationWrites.size(), 1U);
    EXPECT_EQ(family->Stop(), kIOReturnSuccess);
}

TEST_F(Digi003Family, UnsupportedRateAndAllDisconnectSurfacesAreExplicit) {
    const auto clock = family->ApplyClockIdle({.sampleRateHz = 192000});
    ASSERT_FALSE(clock);
    EXPECT_EQ(clock.error(), kIOReturnUnsupported);
    EXPECT_TRUE(bus.ops.empty());
    for (const auto disconnect : {&ASFW::Audio::FamilyDriver::DisconnectPlayback,
                                  &ASFW::Audio::FamilyDriver::DisconnectCapture,
                                  &ASFW::Audio::FamilyDriver::BreakConnections}) {
        EnableFamily();
        EXPECT_EQ(((*family).*disconnect)(), kIOReturnSuccess);
        EXPECT_EQ(bus.Writes().back(), std::make_pair(Reg::IsochChannels, 0U));
    }

}

TEST_F(Digi003Family, IdleClockAppliesObservedCapsWithoutStartingStreaming) {
    const auto clock = family->ApplyClockIdle({.sampleRateHz = 44100});
    ASSERT_TRUE(clock);
    EXPECT_EQ(clock->appliedClock.sampleRateHz, 44100U);
    EXPECT_EQ(clock->runtimeCaps.sampleRateHz, 44100U);
    EXPECT_EQ(clock->runtimeCaps.hostInputPcmChannels, 18U);
    EXPECT_EQ(bus.values[Reg::LocalRate], 0U);
    EXPECT_TRUE(bus.notificationWrites.empty());
    EnableFamily();
    const auto count = bus.ops.size();
    EXPECT_FALSE(family->ApplyClockIdle({.sampleRateHz = 48000}));
    EXPECT_EQ(bus.ops.size(), count);
}

TEST_F(Digi003Family, ConcurrentMailboxDeliveryIsFencedByClose) {
    const auto registered = notifications->Register(*registry.CurrentRoute(rom.bib.guid));
    ASSERT_TRUE(registered);
    const auto mailbox = *registered;
    std::atomic<bool> began{false};
    std::jthread publisher([&] {
        began.store(true, std::memory_order_release);
        for (uint32_t i = 0; i < 10000; ++i) (void)mailbox->Deliver(1, 2, i);
    });
    while (!began.load(std::memory_order_acquire)) std::this_thread::yield();
    mailbox->Close();
    publisher.join();
    EXPECT_FALSE(mailbox->Deliver(1, 2, 99));
    EXPECT_FALSE(mailbox->Snapshot());
}

TEST_F(Digi003Family, DuplicateRouteRegistrationIsExplicitlyRejected) {
    const auto route = *registry.CurrentRoute(rom.bib.guid);
    const auto first = notifications->Register(route);
    ASSERT_TRUE(first);
    const auto duplicate = notifications->Register(route);
    ASSERT_FALSE(duplicate);
    EXPECT_EQ(duplicate.error(), kIOReturnExclusiveAccess);
}

TEST_F(Digi003Family, ImmediateNotificationBeforeRegistrationAckIsOwned) {
    bus.hook = [&](const auto& op) {
        if (op.reg == Reg::NotificationAddress) {
            EXPECT_EQ(Deliver(Endpoint(), 0x12345678).rcode, Async::ResponseCode::Complete);
        }
    };
    ASSERT_TRUE(family->Configure(Channels(), {.sampleRateHz = 48000}));
    const auto snapshot = family->LastNotification();
    ASSERT_TRUE(snapshot);
    EXPECT_EQ(snapshot->lastMessage, 0x12345678U);
    EXPECT_EQ(snapshot->receivedCount, 1U);
}

TEST_F(Digi003Family, EveryConfigureTransactionFailureClosesItsEndpoint) {
    // One endpoint block, then seven control transactions.
    for (std::size_t index = 0; index < 8; ++index) {
        bus.ops.clear();
        bus.failAt = index;
        const auto result = family->Configure(Channels(), {.sampleRateHz = 48000});
        ASSERT_FALSE(result) << index;
        EXPECT_EQ(result.error(), kIOReturnError) << index;
        EXPECT_FALSE(family->LastNotification());
        EXPECT_FALSE(family->RuntimeCaps());
        EXPECT_EQ(Deliver(Endpoint()).rcode, Async::ResponseCode::Complete);
    }
}

TEST_F(Digi003Family, AssignmentAndEnableFailuresCloseNotificationsAndAllowCleanRetry) {
    ASSERT_TRUE(family->Configure(Channels(), {.sampleRateHz = 48000}));
    bus.failAt = bus.ops.size();
    const auto assigned = family->AssignChannels(Channels());
    ASSERT_FALSE(assigned);
    EXPECT_EQ(assigned.error(), kIOReturnError);
    EXPECT_FALSE(family->LastNotification());
    EXPECT_FALSE(family->RuntimeCaps());
    bus.failAt.reset();
    ConfigureAndAssign();
    ASSERT_TRUE(family->ArmDeviceRx());
    bus.failAt = bus.ops.size() + 3;
    const auto armed = family->ArmDeviceTxAndEnable();
    ASSERT_FALSE(armed);
    EXPECT_EQ(armed.error(), kIOReturnError);
    EXPECT_FALSE(family->LastNotification());
    EXPECT_FALSE(family->RuntimeCaps());
    bus.failAt.reset();
    EnableFamily();
    ASSERT_TRUE(family->Confirm());
}

TEST_F(Digi003Family, TeardownStopsNewWorkClosesDeliveryAndRequiresExplicitCleanupRetry) {
    EnableFamily();
    const auto endpoint = Endpoint();
    cancel.store(true);
    const auto count = bus.ops.size();
    EXPECT_EQ(family->Stop(), kIOReturnAborted);
    EXPECT_EQ(family->LastCleanupStatus(), kIOReturnAborted);
    EXPECT_EQ(bus.ops.size(), count);
    EXPECT_EQ(Deliver(endpoint).rcode, Async::ResponseCode::Complete);
    EXPECT_FALSE(family->LastNotification());
    EXPECT_FALSE(family->Configure(Channels(), {.sampleRateHz = 48000}));
    family->SetTeardownCancelToken(nullptr); // Caller has drained work and permits cleanup again.
    EXPECT_EQ(family->Stop(), kIOReturnSuccess);
    ASSERT_TRUE(family->Configure(Channels(), {.sampleRateHz = 48000}));
    EXPECT_NE(Endpoint(), endpoint);
}

TEST_F(Digi003Family, ExternalClockIsNeverSwitchedAndRegistrationIsClosedOnRefusal) {
    bus.values[Reg::ClockSource] = 2;
    const auto result = family->Configure(Channels(), {.sampleRateHz = 48000});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error(), kIOReturnUnsupported);
    EXPECT_EQ(bus.values[Reg::ClockSource], 2U);
    const auto writes = bus.Writes();
    ASSERT_EQ(writes.size(), 1U);
    EXPECT_EQ(writes[0].first, Reg::NotificationAddress);
    EXPECT_FALSE(family->LastNotification());
}

TEST_F(Digi003Family, NotificationDuringResetRegistrationCannotPublishToOldFamily) {
    bus.hook = [&](const auto& op) {
        if (op.reg == Reg::NotificationAddress) {
            InvalidateRoute();
            EXPECT_EQ(Deliver(Endpoint()).rcode, Async::ResponseCode::Complete);
        }
    };
    const auto result = family->Configure(Channels(), {.sampleRateHz = 48000});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error(), kIOReturnOffline);
    EXPECT_EQ(bus.ops.size(), 1U);
    EXPECT_FALSE(family->LastNotification());
}

TEST_F(Digi003Family, FreshGenerationReprogramsFullLocalNodeAndDoesNotResurrectOldMailbox) {
    EnableFamily();
    const auto old = Endpoint();
    InvalidateRoute();
    EXPECT_EQ(family->Stop(), kIOReturnOffline);
    family.reset();
    bus.generation = FW::Generation{2};
    bus.localNode = 4;
    const ASFW::Protocols::Ports::ProtocolRegisterIO newIO{
        bus, bus, registry, *registry.CurrentRoute(rom.bib.guid)};
    family.emplace(newIO, bus, *notifications);
    const auto result = family->Configure(Channels(), {.sampleRateHz = 48000});
    ASSERT_TRUE(result);
    EXPECT_EQ(result->generation.value, 2U);
    EXPECT_EQ(bus.notificationWrites.back()[0], 0xff);
    EXPECT_EQ(bus.notificationWrites.back()[1], 0xc4);
    EXPECT_NE(Endpoint(), old);
    EXPECT_EQ(Deliver(old, 3, 0xffc2, 2).rcode, Async::ResponseCode::Complete);
    EXPECT_EQ(Deliver(Endpoint(), 3, 0xffc2, 1).rcode, Async::ResponseCode::Complete);
    EXPECT_FALSE(family->LastNotification());
    EXPECT_EQ(Deliver(Endpoint(), 8, 0xffc2, 2).rcode, Async::ResponseCode::Complete);
    ASSERT_TRUE(family->LastNotification());
    EXPECT_EQ(family->LastNotification()->lastMessage, 8U);
}

TEST_F(Digi003Family, NotificationsFromTwoDevicesAreKeptInSeparateMailboxes) {
    auto otherROM = rom;
    otherROM.bib.guid += 1;
    otherROM.nodeId = 3;
    (void)registry.UpsertFromROM(otherROM, Discovery::LinkPolicy{});
    const auto one = notifications->Register(*registry.CurrentRoute(rom.bib.guid));
    const auto two = notifications->Register(*registry.CurrentRoute(otherROM.bib.guid));
    ASSERT_TRUE(one);
    ASSERT_TRUE(two);
    EXPECT_NE((*one)->Offset(), (*two)->Offset());
    EXPECT_EQ(Deliver((*one)->Offset(), 1, 0xffc3).rcode, Async::ResponseCode::Complete);
    EXPECT_EQ(Deliver((*two)->Offset(), 2, 0xffc2).rcode, Async::ResponseCode::Complete);
    EXPECT_FALSE((*one)->Snapshot());
    EXPECT_FALSE((*two)->Snapshot());
    EXPECT_EQ(Deliver((*one)->Offset(), 3, 0xffc2).rcode, Async::ResponseCode::Complete);
    EXPECT_EQ(Deliver((*two)->Offset(), 4, 0xffc3).rcode, Async::ResponseCode::Complete);
    ASSERT_TRUE((*one)->Snapshot());
    ASSERT_TRUE((*two)->Snapshot());
    EXPECT_EQ((*one)->Snapshot()->lastMessage, 3U);
    EXPECT_EQ((*two)->Snapshot()->lastMessage, 4U);
}

TEST_F(Digi003Family, ExhaustedNotificationWindowFailsExplicitlyRatherThanReusingAddresses) {
    const auto route = *registry.CurrentRoute(rom.bib.guid);
    const auto count = (Digi::kNotificationWindowEnd - Digi::kNotificationWindowStart) / 4U;
    for (uint64_t i = 0; i < count; ++i) {
        const auto slot = notifications->Register(route);
        ASSERT_TRUE(slot);
        ASSERT_EQ((*slot)->Offset(), Digi::kNotificationWindowStart + 4U * i);
        ASSERT_TRUE(Digi::EncodeNotificationAddress(1, (*slot)->Offset()));
    }
    const auto exhausted = notifications->Register(route);
    ASSERT_FALSE(exhausted);
    EXPECT_EQ(exhausted.error(), kIOReturnNoSpace);
}

TEST_F(Digi003Family, RealLocalDispatchOwnsHandlerAndRoutesOnlyItsNotificationWindow) {
    Async::LocalRequestDispatch dispatch;
    auto handler = std::make_unique<Digi::Digi003Notifications>(registry);
    auto& handlerRef = *handler;
    dispatch.AddHandler(std::move(handler));
    const ASFW::Protocols::Ports::ProtocolRegisterIO io{
        bus, bus, registry, *registry.CurrentRoute(rom.bib.guid)};
    Digi::Digi003FamilyDriver localFamily(io, bus, handlerRef);
    ASFW::Audio::FamilyDriver& interface = localFamily;
    ASSERT_TRUE(interface.Configure(Channels(), {.sampleRateHz = 48000}));
    const std::array<uint8_t, 4> payload{0xde, 0xad, 0xbe, 0xef};
    Async::LocalRequestContext request{.destOffset = Endpoint(), .tCode = 0,
        .sourceID = 0xffc2, .generation = 1, .writePayload = payload};
    const auto delivered = dispatch.Route(request);
    EXPECT_TRUE(delivered.claimed);
    EXPECT_EQ(delivered.rcode, Async::ResponseCode::Complete);
    ASSERT_TRUE(localFamily.LastNotification());
    EXPECT_EQ(localFamily.LastNotification()->lastMessage, 0xdeadbeefU);
    request.destOffset = 0xfffff0000b00ULL; // FCP is not this handler's address space.
    EXPECT_FALSE(dispatch.Route(request).claimed);
    EXPECT_EQ(interface.Stop(), kIOReturnSuccess);
}

} // namespace
