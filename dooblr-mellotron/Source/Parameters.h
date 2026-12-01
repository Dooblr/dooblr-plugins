#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace dooblrmellotron::params
{
    /** State-tree version written with every saved state. 1: 0.1.0. */
    inline constexpr int stateVersion = 1;

    /** Parameter IDs. Append-only: never rename, reorder or reuse (sessions store them).
        Every ID below was added in 0.1.0. */
    namespace id
    {
        // Main page
        inline constexpr const char* instrument = "instrument";  // choice, see SampleLibrary.h catalogue (append-only)
        inline constexpr const char* tone       = "tone";        // 0 dark .. 50 flat .. 100 bright
        inline constexpr const char* attack     = "attack";      // ms
        inline constexpr const char* release    = "release";     // ms
        inline constexpr const char* volume     = "volume";      // dB

        // Advanced page
        inline constexpr const char* velocity   = "velocity";    // % velocity sensitivity
        inline constexpr const char* bendRange  = "bend_range";  // semitones
        inline constexpr const char* octave     = "octave";      // choice -2 .. +2
        inline constexpr const char* fine       = "fine";        // cents
        inline constexpr const char* wow        = "wow";         // % wow and flutter depth
        inline constexpr const char* saturation = "saturation";  // % tape saturation
        inline constexpr const char* switchMode = "switch_mode"; // choice: held notes keep / crossfade on instrument change
    }

    juce::StringArray octaveNames();
    juce::StringArray switchModeNames();
    /** Octave choice index -> semitone offset (index 2 = 0). */
    int octaveSemitones (int index) noexcept;
    juce::String toneText (float v);

    juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
}
