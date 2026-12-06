#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include "DSP/Engine.h"
#include "DSP/Sequencer.h"
#include "Parameters.h"

#include <array>
#include <atomic>

namespace dooblr303
{
    /** dooblr-303: monophonic acid bass synth with the panel's 16-step sequencer.
        MIDI in, stereo out (the mono voice on both channels), no audio input, zero latency. */
    class Dooblr303Processor final : public juce::AudioProcessor
    {
    public:
        Dooblr303Processor();
        ~Dooblr303Processor() override = default;

        void prepareToPlay (double sampleRate, int samplesPerBlock) override;
        void releaseResources() override {}
        bool isBusesLayoutSupported (const BusesLayout&) const override;
        void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
        using juce::AudioProcessor::processBlock;

        juce::AudioProcessorEditor* createEditor() override;
        bool hasEditor() const override { return true; }

        const juce::String getName() const override { return "dooblr-303"; }
        bool acceptsMidi() const override { return true; }
        bool producesMidi() const override { return false; }
        bool isMidiEffect() const override { return false; }
        double getTailLengthSeconds() const override { return 0.0; }

        int getNumPrograms() override;
        int getCurrentProgram() override { return currentProgram; }
        void setCurrentProgram (int index) override;
        const juce::String getProgramName (int index) override;
        void changeProgramName (int, const juce::String&) override {}

        void getStateInformation (juce::MemoryBlock&) override;
        void setStateInformation (const void*, int) override;

        juce::AudioProcessorValueTreeState apvts;
        seq::PatternBank patterns;

        /** Panel keys: lock-free note on / off from the editor, played on the next block. */
        void auditionNote (int midiNote, bool on) noexcept;

        int getPlayingStep() const noexcept { return sequencer.getCurrentStep(); }
        bool isSequencerRunning() const noexcept { return seqRunning.load (std::memory_order_relaxed); }
        bool isHostDriving() const noexcept { return hostDriving.load (std::memory_order_relaxed); }
        int getCurrentPatternIndex() const noexcept;

        // Tests
        dsp::Engine& getEngine() noexcept { return engine; }
        int getActiveOversampling() const noexcept { return osFactor; }
        void loadPreset (int index);
        void resetFactoryPatterns();

    private:
        void updateSettings() noexcept;
        void handleMidi (const juce::MidiMessage&) noexcept;
        void noteOnFromMidi (int note, int velocity) noexcept;
        void noteOffFromMidi (int note) noexcept;
        void applyOversampling (int index) noexcept;
        static float softClip (float x) noexcept;

        dsp::Engine engine;
        seq::Sequencer sequencer;
        std::array<seq::Event, seq::Sequencer::maxEvents> seqEvents {};

        std::unique_ptr<juce::dsp::Oversampling<float>> os2, os4;
        juce::AudioBuffer<float> mono;
        static constexpr int chunkSize = 512;
        double baseRate = 48000.0;
        int osIndex = -1, osFactor = 1;

        // Mono note stack (last-note priority)
        std::array<int, 16> heldNotes {};
        std::array<bool, 16> heldAccents {};
        int numHeld = 0;
        bool slidePedal = false;

        // Free-running clock (host stopped, Run on)
        bool freeRunning = false;
        double freePpq = 0.0;
        std::atomic<bool> seqRunning { false }, hostDriving { false };

        // Audition FIFO (editor -> audio thread)
        juce::AbstractFifo auditionFifo { 64 };
        std::array<int, 64> auditionData {};

        int currentProgram = 0;

        std::atomic<float>* pTuning = nullptr;
        std::atomic<float>* pCutoff = nullptr;
        std::atomic<float>* pResonance = nullptr;
        std::atomic<float>* pEnvMod = nullptr;
        std::atomic<float>* pDecay = nullptr;
        std::atomic<float>* pAccent = nullptr;
        std::atomic<float>* pWaveform = nullptr;
        std::atomic<float>* pTempo = nullptr;
        std::atomic<float>* pVolume = nullptr;
        std::atomic<float>* pSeqMode = nullptr;
        std::atomic<float>* pRun = nullptr;
        std::atomic<float>* pPattern = nullptr;
        std::atomic<float>* pTranspose = nullptr;
        std::atomic<float>* pAccentThreshold = nullptr;
        std::atomic<float>* pSlideTime = nullptr;
        std::atomic<float>* pDrive = nullptr;
        std::atomic<float>* pOversampling = nullptr;
        std::atomic<float>* pSwing = nullptr;
        std::atomic<float>* pGateLength = nullptr;
        std::atomic<float>* pSlideCC = nullptr;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Dooblr303Processor)
    };
}
