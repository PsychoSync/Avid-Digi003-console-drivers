// SPDX-License-Identifier: Apache-2.0
#include "../support/Digi003AvidSchedulerModel.hpp"

#include <gtest/gtest.h>
#include <array>
#include <limits>

namespace {
using Model = ASFW::Testing::Digi003::AvidSchedulerModel;
constexpr std::array<uint32_t, 4> kRates{44100, 48000, 88200, 96000};
using Ring = std::array<uint16_t, Model::kRxEntries>;

TEST(Digi003AvidScheduler, RateParametersAndUnsupportedInputAreExplicit) {
    const std::array<uint32_t, 4> slots{374, 344, 188, 173};
    const std::array<uint16_t, 4> bases{5, 5, 10, 11};
    const std::array<uint16_t, 4> fractions{0x626, 0xbea, 0xbfe, 0xbea};
    for (size_t index = 0; index < kRates.size(); ++index) {
        const auto p = Model::ParametersFor(kRates[index]);
        ASSERT_TRUE(p);
        EXPECT_EQ(p->slots, slots[index]);
        EXPECT_EQ(p->slots, 0x3e80000U / (kRates[index] * 4) + 3);
        EXPECT_EQ(p->base, bases[index]);
        EXPECT_EQ(p->fraction, fractions[index]);
        EXPECT_EQ(p->fullFrames, index < 2 ? 8 : 16);
        EXPECT_EQ(p->fdf, index + 1);
    }
    EXPECT_EQ(Model::ParametersFor(32000).error(), Model::Error::UnsupportedRate);
}

TEST(Digi003AvidScheduler, WholeBatchGateAndStartupDoNotConsumePartialRx) {
    for (const auto rate : kRates) {
        const auto p = *Model::ParametersFor(rate);
        Ring ring{};
        ring.fill(p.fullFrames);
        Model startup(p), partial(p), fallback(p), eligible(p);
        uint32_t startRead = 0, partialRead = 0, fallbackRead = 0, eligibleRead = 0;
        const auto start = startup.Prepare(0, true, false, ring, p.slots, startRead);
        const auto part = partial.Prepare(0, false, true, ring, p.slots - 1, partialRead);
        const auto base = fallback.Prepare(0, false, true, ring, 0, fallbackRead);
        const auto full = eligible.Prepare(0, false, true, ring, p.slots, eligibleRead);
        ASSERT_TRUE(start && part && base && full);
        EXPECT_FALSE(start->usedRx);
        EXPECT_FALSE(part->usedRx);
        EXPECT_TRUE(full->usedRx);
        EXPECT_EQ(startRead, 0U);
        EXPECT_EQ(partialRead, 0U);
        EXPECT_EQ(startup.Phase(), fallback.Phase());
        EXPECT_EQ(partial.Accumulator(), fallback.Accumulator());
        EXPECT_EQ(start->prepared, base->prepared);
        EXPECT_EQ(full->audioFrames, Model::kFrameBudget);
        EXPECT_EQ(full->rxConsumed, Model::kFrameBudget / p.fullFrames);
        EXPECT_EQ(eligibleRead, full->rxConsumed);
        // Gate qualifies a full batch, but the frame budget can consume less.
        EXPECT_LT(eligibleRead, p.slots);
    }
}

TEST(Digi003AvidScheduler, ZeroRxCountsProduceHeaderOnlyWithoutAdvancingDbcOrFallback) {
    for (auto rate : kRates) {
        const auto p = *Model::ParametersFor(rate);
        Model model(p);
        Ring ring{};
        uint32_t read = 0;
        const auto batch = model.Prepare(0, false, true, ring, p.slots, read);
        ASSERT_TRUE(batch);
        EXPECT_EQ(batch->prepared, p.slots);
        EXPECT_EQ(batch->audioFrames, 0U);
        EXPECT_EQ(batch->skippedPrefix, 0U);
        EXPECT_EQ(read, p.slots);
        EXPECT_EQ(model.Accumulator(), 0U);
        for (uint32_t i = 0; i < batch->prepared; ++i) {
            EXPECT_EQ(batch->packets[i].frames, 0U);
            EXPECT_EQ(batch->packets[i].syt, 0xffffU);
            EXPECT_EQ(batch->packets[i].dbc, 0U);
        }
    }
}

TEST(Digi003AvidScheduler, BacklogCorrectionIsStrictlyGreaterThanThreeBatches) {
    for (auto rate : kRates) {
        const auto p = *Model::ParametersFor(rate);
        Ring ring{};
        ring.fill(p.fullFrames);
        for (const uint32_t extra : {0U, 1U}) {
            Model model(p);
            uint32_t read = 0;
            const uint32_t write = 3 * p.slots + extra;
            const auto batch = model.Prepare(1, false, true, ring, write, read);
            ASSERT_TRUE(batch);
            EXPECT_EQ(batch->rxSkipped, extra ? write - p.slots - 4 : 0U);
            EXPECT_EQ(read, batch->rxSkipped + batch->rxConsumed);
            EXPECT_EQ(batch->audioFrames, Model::kFrameBudget);
        }
    }
}

TEST(Digi003AvidScheduler, RingAndCursorWrapReadTheSameFrameSequence) {
    for (auto rate : kRates) {
        const auto p = *Model::ParametersFor(rate);
        Ring ring{};
        const uint32_t origin = std::numeric_limits<uint32_t>::max() - 30;
        for (uint32_t i = 0; i < p.slots; ++i) ring[(origin + i) & 0x7ff] = p.fullFrames;
        Model model(p);
        uint32_t read = origin;
        const auto batch = model.Prepare(3, false, true, ring, origin + p.slots, read);
        ASSERT_TRUE(batch);
        EXPECT_EQ(batch->rxSkipped, 0U);
        EXPECT_EQ(read, origin + Model::kFrameBudget / p.fullFrames);
        EXPECT_EQ(batch->audioFrames, Model::kFrameBudget);
    }
}

TEST(Digi003AvidScheduler, PhaseContinuesAcrossCallbacksAndDbcAdvancesOnlyOnData) {
    const auto p = *Model::ParametersFor(48000);
    Model model(p);
    Ring ring{};
    ring.fill(6);
    uint32_t read = 0, write = p.slots;
    uint8_t dbc = 0;
    int64_t phase = 0;
    for (uint32_t callback = 0; callback < 20; ++callback) {
        const auto batch = model.Prepare(callback % 4, false, true, ring, write, read);
        ASSERT_TRUE(batch);
        ASSERT_TRUE(batch->usedRx);
        for (uint32_t i = 0; i < batch->prepared; ++i) {
            phase += 6;
            const bool data = phase > 0;
            if (data) phase -= 8;
            EXPECT_EQ(batch->packets[i].frames, data ? 8 : 0);
            EXPECT_EQ(batch->packets[i].dbc, dbc);
            EXPECT_EQ(batch->packets[i].syt, data ? 0 : 0xffff);
            if (data) dbc = static_cast<uint8_t>(dbc + 8);
        }
        EXPECT_EQ(model.Phase(), phase);
        EXPECT_EQ(model.Dbc(), dbc);
        write = read + p.slots;
    }
}

TEST(Digi003AvidScheduler, SustainedFallbackObeysAccumulatorConservationNotAssumedWireRate) {
    for (const auto rate : kRates) {
        const auto p = *Model::ParametersFor(rate);
        Model model(p);
        Ring ring{};
        uint32_t read = 0;
        uint64_t decisions = 0, audioFrames = 0;
        for (uint32_t callback = 0; callback < 1000; ++callback) {
            const auto batch = model.Prepare(callback % 4, false, true, ring, 0, read);
            ASSERT_TRUE(batch);
            decisions += batch->prepared;
            audioFrames += batch->audioFrames;
            EXPECT_LE(batch->prepared, p.slots);
            EXPECT_LE(batch->audioFrames, Model::kFrameBudget);
            EXPECT_EQ(batch->skippedPrefix + batch->prepared, p.slots);
        }
        const auto fractionalTotal = decisions * p.fraction;
        EXPECT_EQ(model.Accumulator(), fractionalTotal % 0xc00);
        const auto inputFrames = decisions * p.base + fractionalTotal / 0xc00;
        EXPECT_EQ(static_cast<int64_t>(inputFrames) - static_cast<int64_t>(audioFrames), model.Phase());
        EXPECT_LE(model.Phase(), 0);
        EXPECT_GT(model.Phase(), -static_cast<int64_t>(p.fullFrames));
        EXPECT_EQ(model.Dbc(), static_cast<uint8_t>(audioFrames));
        EXPECT_EQ(read, 0U);
    }
}

TEST(Digi003AvidScheduler, FallbackAccumulatorPausesDuringEligibleRxAndResumesAfterward) {
    const auto p = *Model::ParametersFor(44100);
    Model model(p);
    Ring ring{};
    uint32_t read = 0;
    ASSERT_TRUE(model.Prepare(0, true, false, ring, 0, read));
    const auto before = model.Accumulator();
    const auto rx = model.Prepare(1, false, true, ring, p.slots, read);
    ASSERT_TRUE(rx && rx->usedRx);
    EXPECT_EQ(model.Accumulator(), before);
    const auto fallback = model.Prepare(2, false, true, ring, read, read);
    ASSERT_TRUE(fallback && !fallback->usedRx);
    EXPECT_EQ(model.Accumulator(), (before + fallback->prepared * p.fraction) % 0xc00);
}

TEST(Digi003AvidScheduler, JumpTraversalSkipsUnpreparedPrefixAndSelectsDataOrHeaderLabels) {
    for (const auto rate : kRates) {
        const auto p = *Model::ParametersFor(rate);
        Model model(p);
        Ring ring{};
        ring.fill(p.fullFrames);
        uint32_t read = 0;
        for (uint32_t group = 0; group < 4; ++group) {
            const auto batch = model.Prepare(group, false, true, ring, read + p.slots, read);
            ASSERT_TRUE(batch);
            ASSERT_GT(batch->skippedPrefix, 0U);
            for (bool previousData : {true, false}) {
                uint32_t label = model.NextLabel(model.Label((group + 3) % 4, p.slots - 1, previousData));
                for (uint32_t i = 0; i < batch->prepared; ++i) {
                    EXPECT_EQ(label, batch->packets[i].label);
                    EXPECT_EQ(batch->packets[i].slot, batch->skippedPrefix + i);
                    EXPECT_EQ(label / (2 * p.slots), group);
                    label = model.NextLabel(label);
                }
                EXPECT_EQ(label / (2 * p.slots), (group + 1) % 4);
            }
        }
        // All four incoming links remain correct after the wraparound update.
        for (uint32_t group = 0; group < 4; ++group) {
            EXPECT_EQ(model.NextLabel(model.Label((group + 3) % 4, p.slots - 1, true)),
                      model.Label(group, p.slots - Model::kFrameBudget / p.fullFrames, true));
        }
    }
}

TEST(Digi003AvidScheduler, HeaderOnlyJumpAlternativeIsSelectedAndLastSlotHasCallbackEdge) {
    const auto p = *Model::ParametersFor(48000);
    Model model(p);
    Ring ring{};
    uint32_t read = 0;
    const auto batch = model.Prepare(0, false, true, ring, p.slots, read);
    ASSERT_TRUE(batch);
    uint32_t label = model.NextLabel(model.Label(3, p.slots - 1, true));
    for (uint32_t i = 0; i < p.slots; ++i) {
        EXPECT_EQ(label, model.Label(0, i, false));
        label = model.NextLabel(label);
    }
    EXPECT_EQ(label, model.Label(1, 0, true));
}

TEST(Digi003AvidScheduler, StartPreparesFourFallbackGroupsAndResetRestoresTheirDecisions) {
    for (const auto rate : kRates) {
        const auto p = *Model::ParametersFor(rate);
        Model model(p);
        Ring ring{};
        ring.fill(p.fullFrames);
        std::array<Model::Batch, 4> first{};
        uint32_t read = 0;
        for (uint32_t group = 0; group < 4; ++group) {
            const auto batch = model.Prepare(group, true, false, ring, p.slots, read);
            ASSERT_TRUE(batch);
            first[group] = *batch;
            EXPECT_FALSE(batch->usedRx);
        }
        EXPECT_EQ(read, 0U);
        model.Reset();
        EXPECT_EQ(model.Phase(), 0);
        EXPECT_EQ(model.Accumulator(), 0U);
        EXPECT_EQ(model.Dbc(), 0U);
        for (uint32_t group = 0; group < 4; ++group) {
            const auto batch = model.Prepare(group, true, false, ring, p.slots, read);
            ASSERT_TRUE(batch);
            ASSERT_EQ(batch->prepared, first[group].prepared);
            for (uint32_t i = 0; i < batch->prepared; ++i) {
                EXPECT_EQ(batch->packets[i].dbc, first[group].packets[i].dbc);
                EXPECT_EQ(batch->packets[i].frames, first[group].packets[i].frames);
                EXPECT_EQ(batch->packets[i].label, first[group].packets[i].label);
            }
        }
    }
}

TEST(Digi003AvidScheduler, InvalidSnapshotAndInactiveCallbackLeaveStateUntouched) {
    const auto p = *Model::ParametersFor(48000);
    Model model(p);
    Ring ring{};
    uint32_t read = 10;
    const auto inactive = model.Prepare(0, false, false, ring, 10, read);
    ASSERT_TRUE(inactive);
    EXPECT_EQ(inactive->prepared, 0U);
    EXPECT_EQ(model.Prepare(4, true, false, ring, 10, read).error(), Model::Error::InvalidGroup);
    EXPECT_EQ(model.Prepare(0, false, true, ring, 10 + Model::kRxEntries + 1, read).error(),
              Model::Error::InvalidRxSnapshot);
    EXPECT_EQ(read, 10U);
    EXPECT_EQ(model.Phase(), 0);
    EXPECT_EQ(model.Accumulator(), 0U);
    EXPECT_EQ(model.Dbc(), 0U);
}

TEST(Digi003AvidScheduler, RxStallFallsBackWithoutDrainingCountsThenRecoversAtWholeBatch) {
    for (const auto rate : kRates) {
        const auto p = *Model::ParametersFor(rate);
        Model model(p);
        Ring ring{};
        ring.fill(p.fullFrames);
        uint32_t read = 0;
        const uint32_t write = p.slots;
        ASSERT_TRUE(model.Prepare(0, false, true, ring, write, read));
        const auto afterRx = read;
        const auto stalled = model.Prepare(1, false, true, ring, write, read);
        ASSERT_TRUE(stalled);
        EXPECT_FALSE(stalled->usedRx);
        EXPECT_EQ(read, afterRx);
        const auto accumulator = model.Accumulator();
        const auto recovered = model.Prepare(2, false, true, ring, read + p.slots, read);
        ASSERT_TRUE(recovered && recovered->usedRx);
        EXPECT_EQ(model.Accumulator(), accumulator);
        EXPECT_EQ(read, afterRx + recovered->rxConsumed);
    }
}

TEST(Digi003AvidScheduler, MixedRxCountsConservePhaseAcrossSustainedBatchesAndJumpChoices) {
    for (const auto rate : kRates) {
        const auto p = *Model::ParametersFor(rate);
        Model model(p);
        Ring ring{};
        uint32_t read = 0;
        uint64_t supplied = 0, emitted = 0;
        uint32_t random = 0x0030a07e;
        for (uint32_t callback = 0; callback < 100; ++callback) {
            for (uint32_t i = 0; i < p.slots; ++i) {
                random = random * 1664525U + 1013904223U;
                ring[(read + i) & 0x7ff] = (random >> 24) % (p.fullFrames + 1);
            }
            const auto origin = read;
            const auto batch = model.Prepare(callback % 4, false, true, ring, read + p.slots, read);
            ASSERT_TRUE(batch && batch->usedRx);
            EXPECT_EQ(batch->rxSkipped, 0U);
            EXPECT_EQ(batch->rxConsumed, batch->prepared);
            uint32_t label = model.NextLabel(model.Label((callback + 3) % 4, p.slots - 1, false));
            for (uint32_t i = 0; i < batch->prepared; ++i) {
                supplied += ring[(origin + i) & 0x7ff];
                emitted += batch->packets[i].frames;
                EXPECT_EQ(label, batch->packets[i].label);
                EXPECT_EQ(label & 1, batch->packets[i].frames == 0 ? 1U : 0U);
                label = model.NextLabel(label);
            }
            EXPECT_EQ(model.Phase(), static_cast<int64_t>(supplied) - static_cast<int64_t>(emitted));
            EXPECT_LE(model.Phase(), 0);
            EXPECT_GT(model.Phase(), -static_cast<int64_t>(p.fullFrames));
            EXPECT_EQ(model.Accumulator(), 0U);
            EXPECT_EQ(model.Dbc(), static_cast<uint8_t>(emitted));
        }
    }
}
} // namespace
