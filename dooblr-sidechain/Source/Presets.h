#pragma once

#include <utility>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

namespace dooblrsidechain::presets
{
    /** A factory preset: every parameter not listed goes back to its default. */
    struct Factory
    {
        juce::String name;
        std::vector<std::pair<const char*, float>> values; // plain (unnormalised) values
    };

    const std::vector<Factory>& factory();
    void apply (juce::AudioProcessorValueTreeState& state, const Factory& preset);
}
