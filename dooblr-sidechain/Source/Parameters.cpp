#include "Parameters.h"

namespace dooblrsidechain::params
{
    juce::StringArray divisionNames() { return { "1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8", "1/4T", "1/8D", "1/4", "1/2" }; }

    double divisionQuarters (int index) noexcept
    {
        static constexpr double q[] { 0.125, 1.0 / 6.0, 0.25, 1.0 / 3.0, 0.375, 0.5, 2.0 / 3.0, 0.75, 1.0, 2.0 };
        return q[(size_t) juce::jlimit (0, (int) std::size (q) - 1, index)];
    }

    juce::StringArray bandNames() { return { "Full", "Low" }; }
    juce::StringArray sourceNames() { return { "Sidechain", "Host beat" }; }
    juce::StringArray beatRateNames() { return { "1/8", "1/4", "1/2", "1 bar" }; }

    double beatRateQuarters (int index) noexcept
    {
        static constexpr double q[] { 0.5, 1.0, 2.0, 4.0 };
        return q[(size_t) juce::jlimit (0, 3, index)];
    }

    juce::StringArray lookaheadNames() { return { "Off", "1 ms", "2 ms", "5 ms" }; }

    double lookaheadMs (int index) noexcept
    {
        static constexpr double ms[] { 0.0, 1.0, 2.0, 5.0 };
        return ms[(size_t) juce::jlimit (0, 3, index)];
    }

    juce::StringArray learnBarsNames() { return { "2 bars", "4 bars", "8 bars" }; }
    int learnBars (int index) noexcept { return index <= 0 ? 2 : (index == 1 ? 4 : 8); }
    juce::StringArray learnGoalNames() { return { "Clean", "Balanced", "Loud" }; }

    juce::String curveText (float v)
    {
        if (v < 0.04f) return "Linear";
        if (std::abs (v - 0.5f) < 0.04f) return "Exponential";
        if (v > 0.96f) return "S-curve";
        if (v < 0.5f) return "Lin/Exp " + juce::String (juce::roundToInt (v * 200.0f)) + "%";
        return "Exp/S " + juce::String (juce::roundToInt ((v - 0.5f) * 200.0f)) + "%";
    }

    juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
    {
        using Choice = juce::AudioParameterChoice;
        using Float = juce::AudioParameterFloat;
        using Bool = juce::AudioParameterBool;
        const auto pid = [] (const char* s) { return juce::ParameterID { s, 1 }; };
        const auto floatAttr = [] (const char* label, std::function<juce::String (float, int)> text)
        {
            return juce::AudioParameterFloatAttributes().withLabel (label).withStringFromValueFunction (std::move (text));
        };
        const auto ms = [] (float v, int) { return v < 10.0f ? juce::String (v, 1) + " ms" : juce::String (juce::roundToInt (v)) + " ms"; };
        const auto hz = [] (float v, int) { return v >= 1000.0f ? juce::String (v / 1000.0f, 1) + " kHz" : juce::String (juce::roundToInt (v)) + " Hz"; };
        const auto skewed = [] (float lo, float hi, float centre, float step = 0.0f)
        {
            juce::NormalisableRange<float> r (lo, hi, step);
            r.setSkewForCentre (centre);
            return r;
        };

        juce::AudioProcessorValueTreeState::ParameterLayout layout;
        layout.add (std::make_unique<Float> (pid (id::depth), "Depth", juce::NormalisableRange<float> (0.0f, 36.0f, 0.1f), 12.0f,
                                             floatAttr ("dB", [] (float v, int) { return v <= 0.0f ? juce::String ("0 dB") : "-" + juce::String (v, 1) + " dB"; })));
        layout.add (std::make_unique<Float> (pid (id::release), "Release", skewed (10.0f, 1000.0f, 160.0f, 0.1f), 180.0f, floatAttr ("ms", ms)));
        layout.add (std::make_unique<Bool> (pid (id::sync), "Sync", false));
        layout.add (std::make_unique<Choice> (pid (id::releaseDiv), "Release Note", divisionNames(), 5));
        layout.add (std::make_unique<Float> (pid (id::curve), "Curve", juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.5f,
                                             floatAttr ("", [] (float v, int) { return curveText (v); })));
        layout.add (std::make_unique<Choice> (pid (id::band), "Band", bandNames(), 0));

        layout.add (std::make_unique<Float> (pid (id::attack), "Attack", skewed (0.1f, 50.0f, 5.0f, 0.01f), 2.0f, floatAttr ("ms", ms)));
        layout.add (std::make_unique<Float> (pid (id::hold), "Hold", skewed (0.0f, 200.0f, 30.0f, 0.1f), 10.0f, floatAttr ("ms", ms)));
        layout.add (std::make_unique<Float> (pid (id::threshold), "Threshold", juce::NormalisableRange<float> (-60.0f, 0.0f, 0.1f), -30.0f,
                                             floatAttr ("dB", [] (float v, int) { return juce::String (v, 1) + " dB"; })));
        layout.add (std::make_unique<Float> (pid (id::triggerLp), "Trigger Filter", skewed (60.0f, 20000.0f, 600.0f, 1.0f), 200.0f,
                                             floatAttr ("Hz", [hz] (float v, int n) { return v >= 19999.0f ? juce::String ("Off") : hz (v, n); })));
        layout.add (std::make_unique<Choice> (pid (id::source), "Trigger", sourceNames(), 0));
        layout.add (std::make_unique<Choice> (pid (id::beatRate), "Beat Rate", beatRateNames(), 1));
        layout.add (std::make_unique<Float> (pid (id::crossover), "Crossover", skewed (40.0f, 500.0f, 150.0f, 1.0f), 150.0f, floatAttr ("Hz", hz)));
        layout.add (std::make_unique<Float> (pid (id::mix), "Mix", juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 100.0f,
                                             floatAttr ("%", [] (float v, int) { return juce::String (juce::roundToInt (v)) + " %"; })));
        layout.add (std::make_unique<Float> (pid (id::output), "Output", juce::NormalisableRange<float> (-12.0f, 12.0f, 0.1f), 0.0f,
                                             floatAttr ("dB", [] (float v, int) { return (v > 0.0f ? "+" : "") + juce::String (v, 1) + " dB"; })));
        layout.add (std::make_unique<Choice> (pid (id::lookahead), "Lookahead", lookaheadNames(), 0,
                                              juce::AudioParameterChoiceAttributes().withAutomatable (false)));
        layout.add (std::make_unique<Choice> (pid (id::learnBars), "Learn Length", learnBarsNames(), 1,
                                              juce::AudioParameterChoiceAttributes().withAutomatable (false)));
        layout.add (std::make_unique<Choice> (pid (id::learnGoal), "Learn Goal", learnGoalNames(), 1,
                                              juce::AudioParameterChoiceAttributes().withAutomatable (false)));
        return layout;
    }
}
