#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace dooblr303::params
{
    /** State-tree version written with every saved state. 1: 0.1.0. */
    inline constexpr int stateVersion = 1;

    /** Parameter IDs. Append-only: never rename, reorder or reuse (sessions store them).
        Every ID below was added in 0.1.0. */
    namespace id
    {
        // Main page: the panel
        inline constexpr const char* tuning     = "tuning";      // semitones -12..+12
        inline constexpr const char* cutoff     = "cutoff";      // Hz, VCF resonant frequency
        inline constexpr const char* resonance  = "resonance";   // %
        inline constexpr const char* envMod     = "env_mod";     // %
        inline constexpr const char* decay      = "decay";       // ms, MEG decay (to 10 %)
        inline constexpr const char* accent     = "accent";      // %
        inline constexpr const char* waveform   = "waveform";    // choice Saw / Square
        inline constexpr const char* tempo      = "tempo";       // BPM, free-running clock (host stopped)
        inline constexpr const char* volume     = "volume";      // dB
        inline constexpr const char* seqMode    = "seq_mode";    // choice MIDI / Sequencer
        inline constexpr const char* run        = "run";         // bool, free-run the sequencer while the host is stopped
        inline constexpr const char* pattern    = "pattern";     // choice 1..8
        inline constexpr const char* transpose  = "transpose";   // semitones -12..+12 (sequencer)

        // Advanced page
        inline constexpr const char* accentThreshold = "accent_threshold"; // MIDI velocity at / above which a note is accented
        inline constexpr const char* slideTime  = "slide_time";  // ms to 95 %
        inline constexpr const char* drive      = "drive";       // % VCF input drive
        inline constexpr const char* oversampling = "oversampling"; // choice 1x / 2x / 4x
        inline constexpr const char* swing      = "swing";       // % 50..75
        inline constexpr const char* gateLength = "gate_length"; // % of a step
        inline constexpr const char* slideCC    = "slide_cc";    // bool: CC 65 (portamento) >= 64 slides every MIDI note
    }

    juce::StringArray waveformNames();
    juce::StringArray seqModeNames();
    juce::StringArray patternNames();
    juce::StringArray oversamplingNames();
    int oversamplingFactor (int index) noexcept;

    juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
}
