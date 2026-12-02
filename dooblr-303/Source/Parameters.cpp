#include "Parameters.h"

namespace dooblr303::params
{
    juce::StringArray waveformNames()     { return { "Saw", "Square" }; }
    juce::StringArray seqModeNames()      { return { "MIDI", "Sequencer" }; }
    juce::StringArray patternNames()      { return { "1", "2", "3", "4", "5", "6", "7", "8" }; }
    juce::StringArray oversamplingNames() { return { "1x", "2x", "4x" }; }
    int oversamplingFactor (int index) noexcept { return index <= 0 ? 1 : (index == 1 ? 2 : 4); }

    namespace
    {
        using Range = juce::NormalisableRange<float>;
        using Attr = juce::AudioParameterFloatAttributes;

        std::unique_ptr<juce::AudioParameterFloat> floatParam (const char* pid, const char* name, Range range, float def,
                                                               std::function<juce::String (float, int)> toText)
        {
            return std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { pid, 1 }, name, range, def,
                                                                Attr().withStringFromValueFunction (std::move (toText)));
        }

        juce::String pct (float v, int) { return juce::String (juce::roundToInt (v)) + " %"; }
        juce::String hz (float v, int)
        {
            return v >= 1000.0f ? juce::String (v / 1000.0f, v >= 10000.0f ? 1 : 2) + " kHz" : juce::String (juce::roundToInt (v)) + " Hz";
        }
        juce::String ms (float v, int) { return v >= 1000.0f ? juce::String (v / 1000.0f, 2) + " s" : juce::String (juce::roundToInt (v)) + " ms"; }
        juce::String st (float v, int)
        {
            if (std::abs (v) < 0.005f) return "0.00 st";
            return (v > 0.0f ? "+" : "") + juce::String (v, 2) + " st";
        }
        juce::String db (float v, int) { return v <= -59.9f ? juce::String ("-inf dB") : juce::String (v, 1) + " dB"; }
        juce::String bpm (float v, int) { return juce::String (v, 1) + " BPM"; }
    }

    juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout layout;

        layout.add (floatParam (id::tuning, "Tuning", Range (-12.0f, 12.0f, 0.01f), 0.0f, st));
        auto cut = Range (100.0f, 10000.0f, 0.1f); cut.setSkewForCentre (1000.0f);
        layout.add (floatParam (id::cutoff, "Cut Off Freq", cut, 900.0f, hz));
        layout.add (floatParam (id::resonance, "Resonance", Range (0.0f, 100.0f, 0.1f), 55.0f, pct));
        layout.add (floatParam (id::envMod, "Env Mod", Range (0.0f, 100.0f, 0.1f), 55.0f, pct));
        auto dec = Range (200.0f, 2000.0f, 1.0f); dec.setSkewForCentre (600.0f);
        layout.add (floatParam (id::decay, "Decay", dec, 450.0f, ms));
        layout.add (floatParam (id::accent, "Accent", Range (0.0f, 100.0f, 0.1f), 65.0f, pct));
        layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id::waveform, 1 }, "Waveform", waveformNames(), 0));
        auto tem = Range (40.0f, 300.0f, 0.1f); tem.setSkewForCentre (130.0f);
        layout.add (floatParam (id::tempo, "Tempo", tem, 125.0f, bpm));
        layout.add (floatParam (id::volume, "Volume", Range (-60.0f, 6.0f, 0.1f), 0.0f, db));
        layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id::seqMode, 1 }, "Mode", seqModeNames(), 0));
        layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id::run, 1 }, "Run", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id::pattern, 1 }, "Pattern", patternNames(), 0));
        layout.add (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id::transpose, 1 }, "Transpose", -12, 12, 0,
                                                               juce::AudioParameterIntAttributes().withStringFromValueFunction (
                                                                   [] (int v, int) { return (v > 0 ? "+" : "") + juce::String (v) + " st"; })));

        layout.add (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { id::accentThreshold, 1 }, "Accent Threshold", 1, 127, 100));
        auto sl = Range (20.0f, 250.0f, 0.1f); sl.setSkewForCentre (70.0f);
        layout.add (floatParam (id::slideTime, "Slide Time", sl, 60.0f, ms));
        layout.add (floatParam (id::drive, "Filter Drive", Range (0.0f, 100.0f, 0.1f), 30.0f, pct));
        layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id::oversampling, 1 }, "Oversampling", oversamplingNames(), 1));
        layout.add (floatParam (id::swing, "Swing", Range (50.0f, 75.0f, 0.1f), 50.0f, pct));
        layout.add (floatParam (id::gateLength, "Gate Length", Range (10.0f, 90.0f, 0.1f), 50.0f, pct));
        layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id::slideCC, 1 }, "Slide CC 65", false));
        return layout;
    }
}
