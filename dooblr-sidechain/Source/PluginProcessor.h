#pragma once

#include <array>
#include <atomic>
#include <limits>
#include <memory>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include "DSP/Detector.h"
#include "DSP/Envelope.h"
#include "DSP/Learn.h"
#include "Parameters.h"

namespace dooblrsidechain
{
    /**
        dooblr-sidechain: a ducker driven by the sidechain input (or the host beat). Full band, or
        only the low band through a Linkwitz-Riley crossover so the top of the ducked part stays
        loud. Learn captures a few bars of trigger + main and picks attack, hold, release, depth,
        curve and threshold on a background thread. Zero latency unless Lookahead is on.
    */
    class DooblrSidechainProcessor final : public juce::AudioProcessor, private juce::AsyncUpdater
    {
    public:
        enum class TriggerStatus { sidechain = 0, noSidechain, silent, beat, beatStopped };
        enum class LearnState { idle = 0, capturing, analysing, done, failed };

        DooblrSidechainProcessor();
        ~DooblrSidechainProcessor() override;

        void prepareToPlay (double sampleRate, int samplesPerBlock) override;
        void releaseResources() override;
        bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
        void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
        using AudioProcessor::processBlock;

        juce::AudioProcessorEditor* createEditor() override;
        bool hasEditor() const override { return true; }

        const juce::String getName() const override { return JucePlugin_Name; }
        bool acceptsMidi() const override { return false; }
        bool producesMidi() const override { return false; }
        bool isMidiEffect() const override { return false; }
        double getTailLengthSeconds() const override { return 0.0; }

        int getNumPrograms() override;
        int getCurrentProgram() override { return currentProgram; }
        void setCurrentProgram (int) override;
        const juce::String getProgramName (int) override;
        void changeProgramName (int, const juce::String&) override {}

        void getStateInformation (juce::MemoryBlock& destData) override;
        void setStateInformation (const void* data, int sizeInBytes) override;

        juce::AudioProcessorValueTreeState& getState() noexcept { return state; }

        /** Current parameter values in plain units. Safe from any thread. */
        dsp::DuckSettings readSettings() const;
        /** The tempo the release sync and the display use: the host's, else 120. */
        double getTempo() const noexcept { const auto b = hostBpm.load(); return b > 0.0 ? b : 120.0; }
        bool hasHostTempo() const noexcept { return hostBpm.load() > 0.0; }

        // ---- status / meters (read by the editor) -------------------------------------------
        TriggerStatus getTriggerStatus() const noexcept { return (TriggerStatus) triggerStatus.load(); }
        /** Deepest gain reduction in the last block, dB (>= 0). */
        float getGainReductionDb() const noexcept { return grDb.load(); }
        juce::int64 getHitCount() const noexcept { return hitCount.load(); }

        // ---- display history: one frame per 32 samples --------------------------------------
        static constexpr int displayDecimation = 32, displayFrames = 8192, onsetSlots = 64;
        juce::int64 getDisplayCount() const noexcept { return displayCount.load (std::memory_order_acquire); }
        /** Copies frames [first, first + n) (they must still be in the ring). Levels are linear. */
        void readDisplay (juce::int64 first, int n, float* trigger, float* main, float* gain) const noexcept;
        /** The most recent hit frames, newest first; returns how many were written. */
        int readOnsets (juce::int64* dest, int maxCount) const noexcept;

        // ---- learn ----------------------------------------------------------------------------
        void startLearn();
        void cancelLearn();
        LearnState getLearnState() const noexcept { return (LearnState) learnState.load(); }
        float getLearnProgress() const noexcept;
        double getLearnSeconds() const noexcept;
        std::shared_ptr<const dsp::LearnResult> getLastLearn() const;
        /** Tests: call before prepareToPlay to run the analysis by hand with runPendingLearnNow(). */
        void setLearnThreadEnabled (bool enabled) noexcept { learnThreadEnabled = enabled; }
        /** Runs a pending analysis and applies the result on the calling thread. Returns true if one ran. */
        bool runPendingLearnNow();

    private:
        class LearnThread;
        void handleAsyncUpdate() override;
        void analysePending();
        void applyResult (const dsp::LearnResult&);
        void updateLatency (int lookaheadIndex);

        juce::AudioProcessorValueTreeState state;
        int currentProgram = 0;

        // Parameters
        std::atomic<float>* pDepth = nullptr;
        std::atomic<float>* pRelease = nullptr;
        std::atomic<float>* pSync = nullptr;
        std::atomic<float>* pReleaseDiv = nullptr;
        std::atomic<float>* pCurve = nullptr;
        std::atomic<float>* pBand = nullptr;
        std::atomic<float>* pAttack = nullptr;
        std::atomic<float>* pHold = nullptr;
        std::atomic<float>* pThreshold = nullptr;
        std::atomic<float>* pTriggerLp = nullptr;
        std::atomic<float>* pSource = nullptr;
        std::atomic<float>* pBeatRate = nullptr;
        std::atomic<float>* pCrossover = nullptr;
        std::atomic<float>* pMix = nullptr;
        std::atomic<float>* pOutput = nullptr;
        std::atomic<float>* pLookahead = nullptr;
        std::atomic<float>* pLearnBars = nullptr;
        std::atomic<float>* pLearnGoal = nullptr;

        // DSP
        double sr = 48000.0;
        dsp::TriggerDetector detector;
        dsp::DuckEnvelope envelope;
        juce::dsp::LinkwitzRileyFilter<float> crossover;
        float crossoverHz = -1.0f;
        juce::SmoothedValue<float> gMinSmooth, mixSmooth, outSmooth, bandSmooth;
        juce::AudioBuffer<float> delay;
        int delayWrite = 0, lookaheadSamples = 0, lookaheadIndex = -1;
        int silentSamples = 0;

        // Beat trigger
        juce::int64 lastBeatIndex = std::numeric_limits<juce::int64>::min();
        double expectedPpq = -1.0;
        std::array<int, 64> beatHits {};

        // Status and meters
        std::atomic<double> hostBpm { 0.0 };
        std::atomic<int> triggerStatus { (int) TriggerStatus::noSidechain };
        std::atomic<float> grDb { 0.0f };
        std::atomic<juce::int64> hitCount { 0 };

        // Display ring
        std::unique_ptr<std::atomic<float>[]> ringTrigger, ringMain, ringGain;
        std::array<std::atomic<juce::int64>, onsetSlots> onsetRing {};
        std::atomic<int> onsetWrite { 0 };
        std::atomic<juce::int64> displayCount { 0 };
        int frameFill = 0;
        float accTrigger = 0.0f, accMain = 0.0f, accGain = 1.0f;
        float mainFollow = 0.0f, mainFollowCoef = 0.999f; // display: main peak envelope (30 ms release)

        // Learn capture (allocated in prepareToPlay; the audio thread only writes into it)
        std::vector<float> capTrigger, capMain;
        std::vector<int> capHits;
        std::atomic<int> capWrite { 0 }, capTarget { 0 }, capHitCount { 0 };
        std::atomic<int> learnState { (int) LearnState::idle };
        std::atomic<double> capBpm { 0.0 };
        std::atomic<bool> capBeatMode { false };
        bool learnThreadEnabled = true;
        std::unique_ptr<LearnThread> learnThread;

        mutable juce::CriticalSection resultLock;   // never taken on the audio thread
        std::shared_ptr<const dsp::LearnResult> lastLearn, pendingApply;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DooblrSidechainProcessor)
    };
}
