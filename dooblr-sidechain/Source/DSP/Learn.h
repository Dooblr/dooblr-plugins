#pragma once

#include <string>
#include <vector>

#include "Envelope.h"

namespace dooblrsidechain::dsp
{
    /** The duck settings the learner reads and writes (plain units). */
    struct DuckSettings
    {
        float attackMs = 2.0f, holdMs = 10.0f, releaseMs = 180.0f;
        bool sync = false;
        int releaseDiv = 5;
        float depthDb = 12.0f, curve = 0.5f;
        float thresholdDb = -30.0f, triggerLpHz = 200.0f;
        bool lowBand = false;
        float crossoverHz = 150.0f;
        float mix = 1.0f;          // 0..1
        double lookaheadMs = 0.0;
    };

    struct LearnInput
    {
        const float* trigger = nullptr; // mono sidechain as captured
        const float* main = nullptr;    // mono main input (before ducking)
        int numSamples = 0;
        double sampleRate = 48000.0;
        double hostBpm = 0.0;           // 0 = unknown
        /** Beat trigger: the hits the audio thread generated (sample offsets into the capture). */
        bool useRecordedHits = false;
        std::vector<int> recordedHits;
        DuckSettings current;
        int goal = 1;                   // 0 Clean, 1 Balanced, 2 Loud
    };

    struct LearnResult
    {
        bool ok = false;
        std::string message;
        DuckSettings settings;          // the learned settings (others copied from the input)
        int hits = 0;
        double bpm = 0.0;
        bool bpmFromHost = false;
        double spacingMs = 0.0;         // median time between hits
        double kickDecayMs = 0.0;       // trigger low end: peak to -20 dB
        double seconds = 0.0;
        double overlapBefore = 1.0;     // masking left (1 = no ducking) with the settings before
        double overlapAfter = 1.0;      // ... and with the learned settings
        double lossBeforeDb = 0.0;      // K-weighted level the main loses to the ducking
        double lossAfterDb = 0.0;
        double costBefore = 0.0, costAfter = 0.0;
        std::vector<float> scanReleaseMs, scanCost; // cost against release, others at the result
    };

    /** Runs the analysis and the rule-based optimisation. Allocates; never call on the audio thread. */
    LearnResult learn (const LearnInput& input);

    /** Release in ms for a synced division at a tempo. */
    double divisionMs (int divisionIndex, double bpm) noexcept;

    /** Converts settings to envelope timing in samples. */
    DuckTiming toTiming (const DuckSettings& s, double sampleRate, double bpm) noexcept;

    /** The goal's loudness weight: cost = remaining overlap + weight * loudness lost (dB). */
    double goalWeight (int goal) noexcept;
}
