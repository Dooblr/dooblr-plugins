#include "Parameters.h"
#include "SampleLibrary.h"

namespace dooblrmellotron::params
{
    juce::StringArray octaveNames() { return { "-2 oct", "-1 oct", "0", "+1 oct", "+2 oct" }; }
    juce::StringArray switchModeNames() { return { "Keep", "Crossfade" }; }
    int octaveSemitones (int index) noexcept { return 12 * (juce::jlimit (0, 4, index) - 2); }

    juce::String toneText (float v)
    {
        const auto d = juce::roundToInt (v - 50.0f);
        if (d == 0) return "Flat";
        return d < 0 ? "Dark " + juce::String (-d * 2) + "%" : "Bright " + juce::String (d * 2) + "%";
    }

    juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
    {
        using Choice = juce::AudioParameterChoice;
        using Float = juce::AudioParameterFloat;
        const auto pid = [] (const char* s) { return juce::ParameterID { s, 1 }; };
        const auto floatAttr = [] (const char* label, std::function<juce::String (float, int)> text)
        {
            return juce::AudioParameterFloatAttributes().withLabel (label).withStringFromValueFunction (std::move (text));
        };
        const auto ms = [] (float v, int)
        {
            if (v >= 1000.0f) return juce::String (v / 1000.0f, 2) + " s";
            return v < 10.0f ? juce::String (v, 1) + " ms" : juce::String (juce::roundToInt (v)) + " ms";
        };
        const auto percent = [] (float v, int) { return juce::String (juce::roundToInt (v)) + " %"; };
        const auto skewed = [] (float lo, float hi, float centre, float step = 0.0f)
        {
            juce::NormalisableRange<float> r (lo, hi, step);
            r.setSkewForCentre (centre);
            return r;
        };

        juce::AudioProcessorValueTreeState::ParameterLayout layout;
        layout.add (std::make_unique<Choice> (pid (id::instrument), "Instrument", catalogue::displayNames(), catalogue::defaultIndex));
        layout.add (std::make_unique<Float> (pid (id::tone), "Tone", juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 50.0f,
                                             floatAttr ("", [] (float v, int) { return toneText (v); })));
        layout.add (std::make_unique<Float> (pid (id::attack), "Attack", skewed (1.0f, 2000.0f, 60.0f, 0.1f), 4.0f, floatAttr ("ms", ms)));
        layout.add (std::make_unique<Float> (pid (id::release), "Release", skewed (10.0f, 5000.0f, 400.0f, 0.1f), 250.0f, floatAttr ("ms", ms)));
        layout.add (std::make_unique<Float> (pid (id::volume), "Volume", skewed (-60.0f, 6.0f, -12.0f, 0.1f), 0.0f,
                                             floatAttr ("dB", [] (float v, int) { return v <= -59.9f ? juce::String ("-inf dB") : (v > 0.0f ? "+" : "") + juce::String (v, 1) + " dB"; })));

        layout.add (std::make_unique<Float> (pid (id::velocity), "Velocity", juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 50.0f, floatAttr ("%", percent)));
        layout.add (std::make_unique<Float> (pid (id::bendRange), "Bend Range", juce::NormalisableRange<float> (0.0f, 12.0f, 1.0f), 2.0f,
                                             floatAttr ("st", [] (float v, int) { return juce::String (juce::roundToInt (v)) + " st"; })));
        layout.add (std::make_unique<Choice> (pid (id::octave), "Octave", octaveNames(), 2));
        layout.add (std::make_unique<Float> (pid (id::fine), "Fine Tune", juce::NormalisableRange<float> (-50.0f, 50.0f, 0.1f), 0.0f,
                                             floatAttr ("ct", [] (float v, int) { return (v > 0.0f ? "+" : "") + juce::String (v, 1) + " ct"; })));
        layout.add (std::make_unique<Float> (pid (id::wow), "Wow & Flutter", juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 15.0f, floatAttr ("%", percent)));
        layout.add (std::make_unique<Float> (pid (id::saturation), "Saturation", juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 10.0f, floatAttr ("%", percent)));
        layout.add (std::make_unique<Choice> (pid (id::switchMode), "Held Notes On Switch", switchModeNames(), 0));
        return layout;
    }
}
