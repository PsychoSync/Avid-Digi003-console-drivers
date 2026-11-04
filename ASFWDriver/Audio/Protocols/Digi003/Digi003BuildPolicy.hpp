// SPDX-License-Identifier: Apache-2.0
#pragma once

// Opt-in local hardware experiments only; never changes hardwareValidated.
#ifndef ASFW_ENABLE_DIGI003_EXPERIMENTAL
#define ASFW_ENABLE_DIGI003_EXPERIMENTAL 0
#endif

#ifndef ASFW_DIGI003_AVID_LIFECYCLE
#define ASFW_DIGI003_AVID_LIFECYCLE 0
#endif

// Build-51 Tahoe stability hypotheses. Each only acts when the experimental
// wiring is enabled; set to 0 to restore the build-50 behaviour.
#ifndef ASFW_DIGI003_TX_GAP_RECOVERY
#define ASFW_DIGI003_TX_GAP_RECOVERY 1
#endif

#ifndef ASFW_DIGI003_RX_DBC_REBASE
#define ASFW_DIGI003_RX_DBC_REBASE 1
#endif

#ifndef ASFW_DIGI003_TX_RX_CADENCE
#define ASFW_DIGI003_TX_RX_CADENCE 1
#endif

namespace ASFW::Audio::Digi003 {
inline constexpr bool kProductionWiringEnabled = ASFW_ENABLE_DIGI003_EXPERIMENTAL != 0;
inline constexpr bool kAvidLifecycleEnabled = ASFW_DIGI003_AVID_LIFECYCLE != 0;
inline constexpr bool kTxGapRecoveryEnabled =
    kProductionWiringEnabled && ASFW_DIGI003_TX_GAP_RECOVERY != 0;
inline constexpr bool kRxDbcRebaseEnabled =
    kProductionWiringEnabled && ASFW_DIGI003_RX_DBC_REBASE != 0;
inline constexpr bool kTxRxCadenceEnabled =
    kProductionWiringEnabled && ASFW_DIGI003_TX_RX_CADENCE != 0;
}
