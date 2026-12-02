#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace dooblr303
{
    struct Preset
    {
        const char* name;
        float cutoff, resonance, envMod, decay, accent;
        int waveform;        // 0 saw, 1 square
        float drive, tempo;
        const char* pattern; // factory pattern notation (Sequencer.h), or nullptr for a sound-only preset
    };

    namespace presets
    {
        int count() noexcept;
        const Preset& get (int index) noexcept;
        /** The program the default parameter values correspond to ("Sound: Init Saw"). */
        int initIndex() noexcept;
        /** Notation of factory pattern slot p (0..7) used for a fresh instance. */
        const char* factoryPattern (int slot) noexcept;
    }
}
