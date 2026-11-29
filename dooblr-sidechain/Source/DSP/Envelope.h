#pragma once

#include <algorithm>
#include <cmath>

namespace dooblrsidechain::dsp
{
    /** Duck amount during the release, from 1 (fully ducked) at p = 0 to 0 (recovered) at p = 1.
        curve 0 = linear, 0.5 = exponential (fast first, long tail), 1 = S-curve (stays down, then
        a smooth return); values between blend the neighbouring shapes. */
    inline float releaseShape (float p, float curve) noexcept
    {
        p = std::clamp (p, 0.0f, 1.0f);
        curve = std::clamp (curve, 0.0f, 1.0f);
        constexpr float k = 5.0f;
        static const float tail = std::exp (-k);
        const float lin = 1.0f - p;
        const float expo = (std::exp (-k * p) - tail) / (1.0f - tail);
        const float s = 1.0f - p * p * (3.0f - 2.0f * p);
        if (curve <= 0.5f)
            return lin + (curve * 2.0f) * (expo - lin);
        return expo + ((curve - 0.5f) * 2.0f) * (s - expo);
    }

    /** Raised-cosine attack, 0 -> 1. */
    inline float attackShape (float q) noexcept
    {
        q = std::clamp (q, 0.0f, 1.0f);
        return 0.5f - 0.5f * std::cos (3.14159265358979f * q);
    }

    struct DuckTiming
    {
        double attackSamples = 96.0, holdSamples = 480.0, releaseSamples = 8640.0;
        float curve = 0.5f;
    };

    /**
        The duck envelope: 0 = no ducking, 1 = full depth. A trigger starts the attack from the
        current value (so a retrigger during the release never jumps), then holds at 1, then
        releases with releaseShape(). Advances by a (possibly fractional) number of samples per
        call so the learner can run it on a coarser grid with the same timing.
    */
    class DuckEnvelope
    {
    public:
        enum class Stage { idle, attack, hold, release };

        void reset() noexcept { stage = Stage::idle; value = 0.0f; pos = 0.0; start = 0.0f; }

        void trigger() noexcept
        {
            start = value;
            stage = Stage::attack;
            pos = 0.0;
        }

        /** Advances by step samples and returns the duck amount at the new position. */
        float next (const DuckTiming& t, double step = 1.0) noexcept
        {
            if (stage == Stage::idle)
                return value = 0.0f;

            pos += step;
            for (int guard = 0; guard < 4; ++guard)
            {
                if (stage == Stage::attack)
                {
                    if (pos < t.attackSamples)
                        return value = start + (1.0f - start) * attackShape ((float) (pos / std::max (1.0e-9, t.attackSamples)));
                    pos -= t.attackSamples;
                    stage = Stage::hold;
                }
                if (stage == Stage::hold)
                {
                    if (pos < t.holdSamples)
                        return value = 1.0f;
                    pos -= t.holdSamples;
                    stage = Stage::release;
                }
                if (stage == Stage::release)
                {
                    if (pos < t.releaseSamples)
                        return value = releaseShape ((float) (pos / std::max (1.0e-9, t.releaseSamples)), t.curve);
                    stage = Stage::idle;
                    return value = 0.0f;
                }
                if (stage == Stage::idle)
                    return value = 0.0f;
            }
            return value;
        }

        float getValue() const noexcept { return value; }
        Stage getStage() const noexcept { return stage; }

    private:
        Stage stage = Stage::idle;
        float value = 0.0f, start = 0.0f;
        double pos = 0.0;
    };

    /** Linear gain for a duck amount e at a given full-duck gain (gMin = 10^(-depth/20)) and mix. */
    inline float duckGain (float e, float gMin, float mix) noexcept
    {
        const float g = 1.0f - (1.0f - gMin) * e;
        return 1.0f + mix * (g - 1.0f);
    }
}
