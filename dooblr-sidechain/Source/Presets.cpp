#include "Presets.h"

#include "Parameters.h"

namespace dooblrsidechain::presets
{
    namespace id = params::id;

    const std::vector<Factory>& factory()
    {
        // Division indices: 0 1/32, 1 1/16T, 2 1/16, 3 1/8T, 4 1/16D, 5 1/8, 6 1/4T, 7 1/8D, 8 1/4, 9 1/2.
        static const std::vector<Factory> all {
            { "Default", {} },
            { "Tight Kick & Bass", { { id::depth, 10.0f }, { id::release, 110.0f }, { id::curve, 0.5f }, { id::attack, 1.5f },
                                     { id::hold, 8.0f } } },
            { "Low-End Only", { { id::band, 1.0f }, { id::crossover, 140.0f }, { id::depth, 15.0f }, { id::release, 150.0f },
                                { id::curve, 0.6f }, { id::attack, 2.0f }, { id::hold, 12.0f } } },
            { "Sub Clear", { { id::band, 1.0f }, { id::crossover, 90.0f }, { id::depth, 20.0f }, { id::release, 130.0f },
                             { id::curve, 0.45f }, { id::attack, 2.5f }, { id::hold, 15.0f } } },
            { "Pump 1/4", { { id::depth, 18.0f }, { id::sync, 1.0f }, { id::releaseDiv, 8.0f }, { id::curve, 0.9f },
                            { id::attack, 3.0f }, { id::hold, 0.0f } } },
            { "Pump 1/8", { { id::depth, 14.0f }, { id::sync, 1.0f }, { id::releaseDiv, 5.0f }, { id::curve, 0.85f },
                            { id::attack, 2.0f }, { id::hold, 0.0f } } },
            { "Gentle Glue", { { id::depth, 4.0f }, { id::release, 260.0f }, { id::curve, 0.3f }, { id::attack, 6.0f },
                               { id::hold, 0.0f } } },
            { "Pad Swell", { { id::depth, 24.0f }, { id::sync, 1.0f }, { id::releaseDiv, 9.0f }, { id::curve, 1.0f },
                             { id::attack, 8.0f }, { id::hold, 0.0f } } },
            { "Voice Space", { { id::depth, 3.5f }, { id::release, 220.0f }, { id::curve, 0.5f }, { id::attack, 8.0f },
                               { id::hold, 40.0f }, { id::triggerLp, 20000.0f }, { id::threshold, -36.0f } } },
            { "Beat Pump (no sidechain)", { { id::source, 1.0f }, { id::beatRate, 1.0f }, { id::depth, 15.0f }, { id::sync, 1.0f },
                                            { id::releaseDiv, 7.0f }, { id::curve, 0.8f }, { id::attack, 3.0f }, { id::hold, 0.0f } } },
        };
        return all;
    }

    void apply (juce::AudioProcessorValueTreeState& state, const Factory& preset)
    {
        // Learn settings (length and goal) are working preferences, not part of a sound: keep them.
        for (auto* param : state.processor.getParameters())
        {
            auto* withId = dynamic_cast<juce::RangedAudioParameter*> (param);
            if (withId == nullptr)
                continue;
            const auto pid = withId->getParameterID();
            if (pid == id::learnBars || pid == id::learnGoal || pid == id::lookahead)
                continue;
            float target = withId->getDefaultValue();
            for (const auto& [key, value] : preset.values)
                if (pid == key)
                    target = withId->convertTo0to1 (value);
            withId->beginChangeGesture();
            withId->setValueNotifyingHost (target);
            withId->endChangeGesture();
        }
    }
}
