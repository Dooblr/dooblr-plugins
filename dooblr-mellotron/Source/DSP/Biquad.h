#pragma once

#include <cmath>

namespace dooblrmellotron::dsp
{
    /** RBJ biquad, transposed direct form II. Coefficient updates never allocate. */
    struct Biquad
    {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        float z1 = 0.0f, z2 = 0.0f;

        void reset() noexcept { z1 = z2 = 0.0f; }

        float process (float x) noexcept
        {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }

        void setLowPass (double sampleRate, double frequency, double q) noexcept
        {
            const double w = 2.0 * 3.14159265358979323846 * frequency / sampleRate;
            const double c = std::cos (w), alpha = std::sin (w) / (2.0 * q);
            const double a0 = 1.0 + alpha;
            set ((1.0 - c) * 0.5 / a0, (1.0 - c) / a0, (1.0 - c) * 0.5 / a0, -2.0 * c / a0, (1.0 - alpha) / a0);
        }

        void setHighShelf (double sampleRate, double frequency, double gainDb) noexcept
        {
            const double A = std::pow (10.0, gainDb / 40.0);
            const double w = 2.0 * 3.14159265358979323846 * frequency / sampleRate;
            const double c = std::cos (w), s = std::sin (w);
            const double alpha = s / 2.0 * std::sqrt (2.0); // shelf slope 1
            const double sq = 2.0 * std::sqrt (A) * alpha;
            const double a0 = (A + 1.0) - (A - 1.0) * c + sq;
            set (A * ((A + 1.0) + (A - 1.0) * c + sq) / a0,
                 -2.0 * A * ((A - 1.0) + (A + 1.0) * c) / a0,
                 A * ((A + 1.0) + (A - 1.0) * c - sq) / a0,
                 2.0 * ((A - 1.0) - (A + 1.0) * c) / a0,
                 ((A + 1.0) - (A - 1.0) * c - sq) / a0);
        }

        /** Magnitude response at `frequency` (tests and the UI). */
        double magnitude (double sampleRate, double frequency) const noexcept
        {
            const double w = 2.0 * 3.14159265358979323846 * frequency / sampleRate;
            const double cr = std::cos (w), ci = -std::sin (w), c2r = std::cos (2 * w), c2i = -std::sin (2 * w);
            const double nr = b0 + b1 * cr + b2 * c2r, ni = b1 * ci + b2 * c2i;
            const double dr = 1.0 + a1 * cr + a2 * c2r, di = a1 * ci + a2 * c2i;
            return std::sqrt ((nr * nr + ni * ni) / (dr * dr + di * di));
        }

    private:
        void set (double nb0, double nb1, double nb2, double na1, double na2) noexcept
        {
            b0 = (float) nb0; b1 = (float) nb1; b2 = (float) nb2; a1 = (float) na1; a2 = (float) na2;
        }
    };
}
