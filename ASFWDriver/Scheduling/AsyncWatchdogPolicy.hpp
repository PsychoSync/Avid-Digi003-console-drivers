// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>

namespace ASFW::Driver {

inline constexpr uint64_t kActiveAsyncWatchdogPeriodUsec = 1'000;
inline constexpr uint64_t kIdleAsyncWatchdogPeriodUsec = 10'000;
inline constexpr uint64_t kAsyncReceiveFallbackPeriodUsec = 10'000;
inline constexpr uint64_t kAsyncIrqProbePeriodUsec = 100'000;

[[nodiscard]] constexpr uint64_t AsyncWatchdogPeriodUsec(
    uint64_t inFlightTransactions, bool receiveRunning, bool transmitRunning) noexcept {
    return inFlightTransactions != 0 || receiveRunning || transmitRunning
        ? kActiveAsyncWatchdogPeriodUsec
        : kIdleAsyncWatchdogPeriodUsec;
}

[[nodiscard]] constexpr bool AsyncReceiveFallbackDue(
    uint64_t nowUsec, uint64_t lastFallbackUsec) noexcept {
    return lastFallbackUsec == 0 ||
        (nowUsec >= lastFallbackUsec &&
         nowUsec - lastFallbackUsec >= kAsyncReceiveFallbackPeriodUsec);
}

[[nodiscard]] constexpr bool AsyncIrqProbeDue(
    uint64_t nowUsec, uint64_t lastProbeUsec) noexcept {
    return lastProbeUsec == 0 ||
        (nowUsec >= lastProbeUsec &&
         nowUsec - lastProbeUsec >= kAsyncIrqProbePeriodUsec);
}

} // namespace ASFW::Driver
