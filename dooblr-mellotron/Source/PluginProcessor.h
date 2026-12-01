#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "DSP/Biquad.h"
#include "Parameters.h"
#include "SampleLibrary.h"

namespace dooblrmellotron
{
    /** Tape-replay sample keyboard. Samples come from the local library folder (see
        librarypaths::searchOrder), decoded into memory by LibraryCache's background thread. The audio
        thread never allocates, locks or touches the disk: it only reads published, immutable
        instruments. Each voice keeps the instrument it started with, so switching instruments never
        cuts or changes a held note (or, with Held Notes On Switch = Crossfade, the held notes
        crossfade into the new instrument at the same tape position). */
    class DooblrMellotronProcessor final : public juce::AudioProcessor
    {
    public:
        static constexpr int maxPolyphony = 35;   // like the original instrument's 35 keys
        static constexpr int voicePoolSize = 48;  // 35 sounding + room for voices fading out
        static constexpr float voiceGain = 0.2f;  // per-voice level before velocity (a full-scale sample peaks at -14 dBFS)
        static constexpr double stealFadeMs = 6.0, retriggerFadeMs = 8.0, switchFadeMs = 40.0, tapeEndFadeMs = 30.0;

        /** `libraryRootOverride` (tests): use only that folder instead of the search order. */
        explicit DooblrMellotronProcessor (juce::File libraryRootOverride = {});
        ~DooblrMellotronProcessor() override;

        void prepareToPlay (double sampleRate, int samplesPerBlock) override;
        void releaseResources() override;
        bool isBusesLayoutSupported (const BusesLayout&) const override;
        void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
        using juce::AudioProcessor::processBlock;

        juce::AudioProcessorEditor* createEditor() override;
        bool hasEditor() const override { return true; }

        const juce::String getName() const override { return JucePlugin_Name; }
        bool acceptsMidi() const override { return true; }
        bool producesMidi() const override { return false; }
        bool isMidiEffect() const override { return false; }
        double getTailLengthSeconds() const override { return 5.0; }

        int getNumPrograms() override { return 1; }
        int getCurrentProgram() override { return 0; }
        void setCurrentProgram (int) override {}
        const juce::String getProgramName (int) override { return "Default"; }
        void changeProgramName (int, const juce::String&) override {}

        void getStateInformation (juce::MemoryBlock&) override;
        void setStateInformation (const void*, int) override;

        juce::AudioProcessorValueTreeState& getState() noexcept { return state; }
        LibraryCache& getLibrary() noexcept { return *library; }

        /** The instrument the parameter selects. */
        int getSelectedInstrument() const noexcept;
        /** The instrument new notes use: the selected one once loaded, else the last loaded selection (-1 none). */
        int getPlayingInstrument() const noexcept { return playingIndex.load(); }
        /** Message thread: select an instrument (parameter change with a gesture, so hosts record it). */
        void selectInstrument (int index);

        /** Voices currently sounding, not counting ones fading out after a steal / retrigger / switch. */
        int getActiveVoiceCount() const noexcept { return activeVoices.load(); }
        /** Every voice slot in use, including fading ones. */
        int getUsedVoiceCount() const noexcept { return usedVoices.load(); }
        /** Note-ons ignored since load because no instrument was loaded or the key was out of range. */
        int getDroppedNoteCount() const noexcept { return droppedNotes.load(); }
        float getOutputPeak() const noexcept { return outputPeak.load(); }

        struct VoiceView { int key = -1, instrument = -1; float progress = 0.0f, level = 0.0f; bool held = false; };
        /** UI: one entry per used voice slot (lock-free snapshot written at the end of each block). */
        int readVoices (VoiceView* out, int max) const noexcept;
        /** Effective key range playable with the playing instrument and current Octave (UI keyboard). */
        juce::Range<int> playableKeys() const noexcept;

    private:
        struct Voice
        {
            enum class Stage { off, attack, sustain, release };
            Stage stage = Stage::off;
            const Instrument* inst = nullptr;
            const Zone* zone = nullptr;
            int instIndex = -1, note = -1, key = -1;
            bool held = false, pedal = false, fading = false;
            double pos = 0.0, baseRatio = 1.0;
            float velGain = 1.0f, env = 0.0f, attackStep = 1.0f, releaseCoef = 0.0f;
            float gate = 1.0f, gateStep = 0.0f;
            double endFadeLength = 1.0;
            juce::uint64 age = 0;
        };

        void handleMidi (const juce::MidiMessage&);
        void noteOn (int note, float velocity);
        void noteOff (int note);
        void releaseVoice (Voice&);
        void fadeVoice (Voice&, double ms);
        void startVoice (Voice&, const Instrument&, int instIndex, int zoneIndex, int note, int key, float velocity);
        Voice* findFreeVoice() noexcept;
        void updateInstrument();
        void crossfadeHeldVoices (const Instrument& next, int nextIndex);
        void render (float* out, int numSamples);
        void updateToneFilters();
        void publishViews();

        std::shared_ptr<LibraryCache> library;
        juce::AudioProcessorValueTreeState state;

        std::atomic<float>* pInstrument = nullptr; std::atomic<float>* pTone = nullptr; std::atomic<float>* pAttack = nullptr;
        std::atomic<float>* pRelease = nullptr; std::atomic<float>* pVolume = nullptr; std::atomic<float>* pVelocity = nullptr;
        std::atomic<float>* pBendRange = nullptr; std::atomic<float>* pOctave = nullptr; std::atomic<float>* pFine = nullptr;
        std::atomic<float>* pWow = nullptr; std::atomic<float>* pSaturation = nullptr; std::atomic<float>* pSwitchMode = nullptr;

        std::array<Voice, voicePoolSize> voices;
        juce::uint64 ageCounter = 0;
        const Instrument* playing = nullptr;
        int lastSelected = -1;
        std::atomic<int> playingIndex { -1 }, activeVoices { 0 }, usedVoices { 0 }, droppedNotes { 0 };
        std::atomic<float> outputPeak { 0.0f };

        double sampleRate = 48000.0;
        bool sustainPedal = false;
        float bendWheel = 0.0f, bendSemis = 0.0f, bendCoef = 0.0f;
        double wowPhase = 0.0, flutterPhase = 0.0;
        float drift = 0.0f, driftCoef = 0.0f;
        juce::uint32 rng = 0x2545F491u;
        float toneSmoothed = 50.0f, satSmoothed = 0.0f;
        juce::SmoothedValue<float> volumeGain;
        dsp::Biquad lowPass, highShelf;
        std::vector<float> mono, pitch; // sized in prepareToPlay

        struct ViewSlot
        {
            std::atomic<int> key { -1 }, instrument { -1 };
            std::atomic<float> progress { 0.0f }, level { 0.0f };
            std::atomic<bool> held { false };
        };
        std::array<ViewSlot, voicePoolSize> views;
        std::atomic<int> viewOctave { 0 };

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DooblrMellotronProcessor)
    };
}
