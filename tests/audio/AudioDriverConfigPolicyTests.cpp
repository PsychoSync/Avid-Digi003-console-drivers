#include <gtest/gtest.h>

#include "Audio/DriverKit/Config/AudioDriverConfig.hpp"
#include "Audio/Protocols/Digi003/Digi003StreamGeometry.hpp"

#include <cstring>
#include <limits>

namespace {

using ASFW::Isoch::Audio::ParsedAudioDriverConfig;
using ASFW::Isoch::Audio::StreamMode;

TEST(AudioDriverConfigPolicyTests, Digi003AdvertisesFourRatesWithMatchingObservedGeometry) {
    for (const double rate : {44100.0, 48000.0, 88200.0, 96000.0}) {
        ParsedAudioDriverConfig config{};
        ASFW::Isoch::Audio::InitializeAudioDriverConfigDefaults(config);
        config.currentSampleRate = rate;
        config.inputChannelCount = config.outputChannelCount = rate <= 48000 ? 18 : 10;
        config.usesRateFormations = true;
        config.rateFormationCandidates = ASFW::Audio::Digi003::SessionFormations();
        config.sampleRates[0] = 44100;
        config.sampleRates[1] = 48000;
        config.sampleRates[2] = 96000;
        config.sampleRateCount = 3;
        ASSERT_TRUE(ASFW::Isoch::Audio::ApplyDigi003RatePolicy(config));
        EXPECT_EQ(config.sampleRateCount, 4U);
        EXPECT_EQ(config.sampleRates[0], 44100);
        EXPECT_EQ(config.sampleRates[1], 48000);
        EXPECT_EQ(config.sampleRates[2], 88200);
        EXPECT_EQ(config.sampleRates[3], 96000);
        EXPECT_EQ(config.currentSampleRate, rate);
        for (uint32_t i = 4; i < ASFW::Isoch::Audio::kMaxSampleRates; ++i)
            EXPECT_EQ(config.sampleRates[i], 0.0);
    }
}

TEST(AudioDriverConfigPolicyTests, Digi003RejectsUnqualifiedObservationWithoutDefaultingTo48k) {
    for (const double rate : {0.0, 32000.0, 192000.0, 44100.5,
                              std::numeric_limits<double>::quiet_NaN()}) {
        ParsedAudioDriverConfig config{};
        ASFW::Isoch::Audio::InitializeAudioDriverConfigDefaults(config);
        config.currentSampleRate = rate;
        config.usesRateFormations = true;
        config.rateFormationCandidates = ASFW::Audio::Digi003::SessionFormations();
        config.sampleRates[0] = 12345;
        EXPECT_FALSE(ASFW::Isoch::Audio::ApplyDigi003RatePolicy(config));
        EXPECT_EQ(config.sampleRates[0], 12345);
    }
}

TEST(AudioDriverConfigPolicyTests, Digi003RejectsMissingCatalogAndWrongHighRateChannels) {
    ParsedAudioDriverConfig config{};
    ASFW::Isoch::Audio::InitializeAudioDriverConfigDefaults(config);
    EXPECT_FALSE(ASFW::Isoch::Audio::ApplyDigi003RatePolicy(config));
    config.usesRateFormations = true;
    config.rateFormationCandidates = ASFW::Audio::Digi003::SessionFormations();
    config.currentSampleRate = 96000;
    config.inputChannelCount = config.outputChannelCount = 18;
    EXPECT_FALSE(ASFW::Isoch::Audio::ApplyDigi003RatePolicy(config));
    config.inputChannelCount = config.outputChannelCount = 10;
    config.rateFormationCandidates.back().capture.front().pcmSlots = {};
    EXPECT_FALSE(ASFW::Isoch::Audio::ApplyDigi003RatePolicy(config));
}

TEST(AudioDriverConfigPolicyTests, InitializesExpectedDefaults) {
    ParsedAudioDriverConfig config{};
    ASFW::Isoch::Audio::InitializeAudioDriverConfigDefaults(config);

    EXPECT_STREQ(config.deviceName, "FireWire Audio");
    EXPECT_EQ(config.channelCount, ASFW::Isoch::Audio::kDefaultChannelCount);
    EXPECT_EQ(config.inputChannelCount, ASFW::Isoch::Audio::kDefaultChannelCount);
    EXPECT_EQ(config.outputChannelCount, ASFW::Isoch::Audio::kDefaultChannelCount);
    EXPECT_DOUBLE_EQ(config.sampleRates[0], ASFW::Isoch::Audio::kDefaultSampleRate);
    EXPECT_EQ(config.sampleRateCount, 1u);
    EXPECT_DOUBLE_EQ(config.currentSampleRate, ASFW::Isoch::Audio::kDefaultSampleRate);
    EXPECT_EQ(config.streamMode, StreamMode::kNonBlocking);
    EXPECT_STREQ(config.inputPlugName, "Input");
    EXPECT_STREQ(config.outputPlugName, "Output");
    EXPECT_STREQ(config.inputChannelNames[0], "In 1");
    EXPECT_STREQ(config.outputChannelNames[1], "Out 2");
}

TEST(AudioDriverConfigPolicyTests, ClampChannelsFallsBackToDefaults) {
    ParsedAudioDriverConfig config{};
    ASFW::Isoch::Audio::InitializeAudioDriverConfigDefaults(config);
    config.channelCount = 0;
    config.inputChannelCount = 0;
    config.outputChannelCount = 0;

    ASFW::Isoch::Audio::ClampAudioDriverChannels(config, 16);

    EXPECT_EQ(config.channelCount, ASFW::Isoch::Audio::kDefaultChannelCount);
    EXPECT_EQ(config.inputChannelCount, ASFW::Isoch::Audio::kDefaultChannelCount);
    EXPECT_EQ(config.outputChannelCount, ASFW::Isoch::Audio::kDefaultChannelCount);
}

TEST(AudioDriverConfigPolicyTests, ClampChannelsInheritsAggregateWhenDirectionalCountsMissing) {
    ParsedAudioDriverConfig config{};
    ASFW::Isoch::Audio::InitializeAudioDriverConfigDefaults(config);
    config.channelCount = 48;
    config.inputChannelCount = 0;
    config.outputChannelCount = 0;

    ASFW::Isoch::Audio::ClampAudioDriverChannels(config, 16);

    EXPECT_EQ(config.channelCount, 48u);
    EXPECT_EQ(config.inputChannelCount, 48u);
    EXPECT_EQ(config.outputChannelCount, 48u);
}

TEST(AudioDriverConfigPolicyTests, ClampChannelsRespectsMaxSupportedForExplicitDirectionalCounts) {
    ParsedAudioDriverConfig config{};
    ASFW::Isoch::Audio::InitializeAudioDriverConfigDefaults(config);
    config.channelCount = 48;
    config.inputChannelCount = 32;
    config.outputChannelCount = 24;

    ASFW::Isoch::Audio::ClampAudioDriverChannels(config, 16);

    EXPECT_EQ(config.inputChannelCount, 16u);
    EXPECT_EQ(config.outputChannelCount, 16u);
    EXPECT_EQ(config.channelCount, 16u);
}

TEST(AudioDriverConfigPolicyTests, ClampChannelsPreservesExplicitPlaybackOnlyTopology) {
    ParsedAudioDriverConfig config{};
    ASFW::Isoch::Audio::InitializeAudioDriverConfigDefaults(config);
    config.channelCount = 2;
    config.inputChannelCount = 0;
    config.outputChannelCount = 2;
    config.hasExplicitInputChannelCount = true;
    config.hasExplicitOutputChannelCount = true;

    ASFW::Isoch::Audio::ClampAudioDriverChannels(config, 16);

    EXPECT_EQ(config.inputChannelCount, 0U);
    EXPECT_EQ(config.outputChannelCount, 2U);
    EXPECT_EQ(config.channelCount, 2U);
}

TEST(AudioDriverConfigPolicyTests, RuntimeDirectionalCountsWinOverProfileFallback) {
    ParsedAudioDriverConfig config{};
    ASFW::Isoch::Audio::InitializeAudioDriverConfigDefaults(config);
    config.inputChannelCount = 16;
    config.outputChannelCount = 2;
    config.hasExplicitInputChannelCount = true;
    config.hasExplicitOutputChannelCount = true;

    ASFW::Isoch::Audio::ApplyProfileChannelCountFallback(config, 2, 2);

    EXPECT_EQ(config.inputChannelCount, 16U);
    EXPECT_EQ(config.outputChannelCount, 2U);
    EXPECT_EQ(config.channelCount, 16U);
}

TEST(AudioDriverConfigPolicyTests, ProfileCountsRemainFallbackForLegacyNubs) {
    ParsedAudioDriverConfig config{};
    ASFW::Isoch::Audio::InitializeAudioDriverConfigDefaults(config);

    ASFW::Isoch::Audio::ApplyProfileChannelCountFallback(config, 8, 6);

    EXPECT_EQ(config.inputChannelCount, 8U);
    EXPECT_EQ(config.outputChannelCount, 6U);
    EXPECT_EQ(config.channelCount, 8U);
}

TEST(AudioDriverConfigPolicyTests, BringupPolicyForcesSingle48kFormat) {
    ParsedAudioDriverConfig config{};
    ASFW::Isoch::Audio::InitializeAudioDriverConfigDefaults(config);
    config.sampleRateCount = 3;
    config.sampleRates[0] = 44100;
    config.sampleRates[1] = 48000;
    config.sampleRates[2] = 96000;
    config.currentSampleRate = 96000;

    ASFW::Isoch::Audio::ApplyBringupSingleFormatPolicy(config);

    EXPECT_EQ(config.sampleRateCount, 1u);
    EXPECT_DOUBLE_EQ(config.sampleRates[0], ASFW::Isoch::Audio::kDefaultSampleRate);
    EXPECT_DOUBLE_EQ(config.currentSampleRate, ASFW::Isoch::Audio::kDefaultSampleRate);
}

TEST(AudioDriverConfigPolicyTests, ScopeLabelMapsKnownScopes) {
    EXPECT_STREQ(ASFW::Isoch::Audio::ScopeLabel(static_cast<uint32_t>('inpt')), "Input");
    EXPECT_STREQ(ASFW::Isoch::Audio::ScopeLabel(static_cast<uint32_t>('outp')), "Output");
    EXPECT_STREQ(ASFW::Isoch::Audio::ScopeLabel(static_cast<uint32_t>('glob')), "Global");
    EXPECT_STREQ(ASFW::Isoch::Audio::ScopeLabel(static_cast<uint32_t>('none')), "Scope");
}

} // namespace
