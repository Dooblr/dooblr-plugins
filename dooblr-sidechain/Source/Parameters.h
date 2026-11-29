#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace dooblrsidechain::params
{
    /** State-tree version written with every saved state. 1: 0.1.0. */
    inline constexpr int stateVersion = 1;

    /** Parameter IDs. Append-only: never rename, reorder or reuse (sessions store them).
        Every ID below was added in 0.1.0. */
    namespace id
    {
        // Main page
        inline constexpr const char* depth       = "depth";        // dB of gain reduction at full duck
        inline constexpr const char* release     = "release";      // ms (used when sync is off)
        inline constexpr const char* sync        = "sync";         // release follows the host tempo
        inline constexpr const char* releaseDiv  = "release_div";  // note value when synced
        inline constexpr const char* curve       = "curve";        // 0 linear, 0.5 exponential, 1 S-curve
        inline constexpr const char* band        = "band";         // 0 full band, 1 low band only

        // Advanced page
        inline constexpr const char* attack      = "attack";       // ms
        inline constexpr const char* hold        = "hold";         // ms
        inline constexpr const char* threshold   = "threshold";    // dBFS trigger threshold
        inline constexpr const char* triggerLp   = "trigger_lp";   // Hz, trigger detection low-pass
        inline constexpr const char* source      = "source";       // 0 sidechain, 1 host beat
        inline constexpr const char* beatRate    = "beat_rate";    // note value of the beat trigger
        inline constexpr const char* crossover   = "crossover";    // Hz, low-band split
        inline constexpr const char* mix         = "mix";          // %
        inline constexpr const char* output      = "output";       // dB
        inline constexpr const char* lookahead   = "lookahead";    // choice, adds latency
        inline constexpr const char* learnBars   = "learn_bars";   // choice
        inline constexpr const char* learnGoal   = "learn_goal";   // choice
    }

    juce::StringArray divisionNames();
    /** Length in quarter notes of a division index. */
    double divisionQuarters (int index) noexcept;
    juce::StringArray bandNames();
    juce::StringArray sourceNames();
    juce::StringArray beatRateNames();
    double beatRateQuarters (int index) noexcept;
    juce::StringArray lookaheadNames();
    double lookaheadMs (int index) noexcept;
    juce::StringArray learnBarsNames();
    int learnBars (int index) noexcept;
    juce::StringArray learnGoalNames();

    /** Display text for the curve value: Linear / Exponential / S-curve and blends. */
    juce::String curveText (float value);

    juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
}
