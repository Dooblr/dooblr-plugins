#pragma once

#include <cmath>

namespace dooblrsidechain::dsp
{
    /** Second-order Butterworth low-pass (RBJ), transposed direct form II. */
    struct LowPass2
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        bool bypass = true;

        void set (double sr, double hz) noexcept
        {
            bypass = hz >= 19999.0 || hz >= 0.45 * sr;
            if (bypass)
                return;
            const double w = 2.0 * 3.14159265358979323846 * hz / sr;
            const double c = std::cos (w), s = std::sin (w), alpha = s / (2.0 * 0.70710678118654752);
            const double a0 = 1.0 + alpha;
            b0 = (float) ((1.0 - c) * 0.5 / a0);
            b1 = (float) ((1.0 - c) / a0);
            b2 = b0;
            a1 = (float) (-2.0 * c / a0);
            a2 = (float) ((1.0 - alpha) / a0);
        }

        void reset() noexcept { z1 = z2 = 0.0f; }

        float process (float x) noexcept
        {
            if (bypass)
                return x;
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };

    /**
        Trigger detector for the sidechain: low-pass (so hats and snares in a full drum bus do not
        retrigger), a fast peak follower, and a threshold with 6 dB hysteresis and a 40 ms minimum
        spacing between hits.
    */
    class TriggerDetector
    {
    public:
        void prepare (double sampleRate) noexcept
        {
            sr = sampleRate;
            attackCoef = (float) (1.0 - std::exp (-1.0 / (0.0003 * sr)));
            releaseCoef = (float) (1.0 - std::exp (-1.0 / (0.040 * sr)));
            minSpacing = (int) (0.040 * sr);
            lp.set (sr, lpHz);
            reset();
        }

        void reset() noexcept
        {
            lp.reset();
            env = 0.0f;
            armed = true;
            sinceLast = minSpacing;
        }

        void setThresholdDb (float db) noexcept
        {
            threshold = std::pow (10.0f, db / 20.0f);
            rearm = threshold * 0.5f; // 6 dB hysteresis
        }

        void setLowPassHz (double hz) noexcept
        {
            if (hz != lpHz)
            {
                lpHz = hz;
                lp.set (sr, hz);
            }
        }

        /** Returns true on the sample a hit is detected. */
        bool process (float x) noexcept
        {
            const float a = std::abs (lp.process (x));
            env += (a > env ? attackCoef : releaseCoef) * (a - env);
            if (sinceLast < minSpacing)
                ++sinceLast;
            if (! armed && env < rearm && sinceLast >= minSpacing)
                armed = true;
            if (armed && env >= threshold && sinceLast >= minSpacing)
            {
                armed = false;
                sinceLast = 0;
                return true;
            }
            return false;
        }

        float level() const noexcept { return env; }

    private:
        LowPass2 lp;
        double sr = 48000.0, lpHz = 200.0;
        float attackCoef = 0.1f, releaseCoef = 0.001f, env = 0.0f;
        float threshold = 0.0316f, rearm = 0.0158f;
        int minSpacing = 1920, sinceLast = 1920;
        bool armed = true;
    };
}
