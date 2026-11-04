// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 ASFireWire Project

#pragma once

#include "CatalogHelpers.hpp"
#include "../../../Audio/Protocols/Digi003/Digi003BuildPolicy.hpp"

#include <array>

namespace ASFW::DeviceProfiles::Audio::Definitions {

// Avid Mbox Pro, 3rd generation (2011). DICE II / TCAT.
//
// The unit directory advertises specifier_id == the vendor OUI with version
// 0x000001, so the generic TA 61883 classifier cannot place it: the catalog
// entry is what makes it a DICE device. Stream geometry is not stated here --
// the device advertises its layout through EAP and the family provider reads it.
inline constexpr std::array kAvidDefinitions{
    Definition(DeviceDefinitionId::AvidMboxPro, kAvidVendorId, kMboxProModelId,
               AudioFamilyProviderId::DICE, ProbePolicyId::DiceTcat,
               ProfileBuilderId::AvidMboxPro,
               ProtocolImplementationId::DiceTcat,
               SupportDisposition::Supported, kAvidVendorName,
               kMboxProModelName, std::nullopt, BootloaderCuePolicy::None,
               kDiceTraits),
    // Captured 003 ROM: no root Model_ID; the model and protocol are unit-local.
    // Standard builds stay inert; explicit experimental builds opt in locally.
    AudioDeviceDefinition{
        .id = DeviceDefinitionId::Digi003Console,
        .variantId = static_cast<uint32_t>(DeviceDefinitionId::Digi003Console),
        .clauses = {IdentityMatchClause{
                        .rootVendorId = MaskedValue32{kAvidVendorId},
                        .unitModelId = MaskedValue32{kDigi003ConsoleModelId},
                        .unitSpecifierId = MaskedValue32{kDigi003UnitSpecifierId},
                        .unitVersion = MaskedValue32{kDigi003UnitVersion},
                        .unitModelName = " 003",
                    },
                    IdentityMatchClause{}},
        .clauseCount = 1,
        .family = ASFW::Audio::Digi003::kProductionWiringEnabled
            ? AudioFamilyProviderId::Digi003 : AudioFamilyProviderId::None,
        .probePolicy = ASFW::Audio::Digi003::kProductionWiringEnabled
            ? ProbePolicyId::Digi003Register : ProbePolicyId::NoAutomaticTraffic,
        .profileBuilder = ASFW::Audio::Digi003::kProductionWiringEnabled
            ? ProfileBuilderId::Digi003 : ProfileBuilderId::None,
        .protocolImplementation = ASFW::Audio::Digi003::kProductionWiringEnabled
            ? ProtocolImplementationId::Digi003 : ProtocolImplementationId::None,
        .support = ASFW::Audio::Digi003::kProductionWiringEnabled
            ? SupportDisposition::Supported : SupportDisposition::RecognizedUnsupported,
        .guidReliability = GuidReliability::ReliableWhenUnique,
        .vendorName = kDigi003VendorName,
        .modelName = kDigi003ConsoleModelName,
    },
};

} // namespace ASFW::DeviceProfiles::Audio::Definitions
