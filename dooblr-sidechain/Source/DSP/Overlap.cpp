#include "Overlap.h"

#include <algorithm>
#include <cmath>

#include "Detector.h"

namespace dooblrsidechain::dsp
{
    namespace
    {
        struct HighPass2
        {
            float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;

            void set (double sr, double hz) noexcept
            {
                const double w = 2.0 * 3.14159265358979323846 * hz / sr;
                const double c = std::cos (w), s = std::sin (w), alpha = s / (2.0 * 0.70710678118654752);
                const double a0 = 1.0 + alpha;
                b0 = (float) ((1.0 + c) * 0.5 / a0);
                b1 = (float) (-(1.0 + c) / a0);
                b2 = b0;
                a1 = (float) (-2.0 * c / a0);
                a2 = (float) ((1.0 - alpha) / a0);
            }

            float process (float x) noexcept
            {
                const float y = b0 * x + z1;
                z1 = b1 * x - a1 * y + z2;
                z2 = b2 * x - a2 * y;
                return y;
            }
        };
    }

    const std::array<float, numBands + 1>& bandEdges() noexcept
    {
        static const std::array<float, numBands + 1> edges { 25.0f, 45.0f, 70.0f, 100.0f, 150.0f, 230.0f,
                                                             350.0f, 600.0f, 1200.0f, 3000.0f, 8000.0f };
        return edges;
    }

    float bandCentre (int band) noexcept
    {
        const auto& e = bandEdges();
        return std::sqrt (e[(size_t) band] * e[(size_t) band + 1]);
    }

    float loudnessWeight (int band) noexcept
    {
        // |K|^2 at the band centre: 2nd-order high-pass at 38 Hz and a +4 dB shelf around 1.5 kHz.
        const double f = bandCentre (band);
        const double hp = std::pow (f / 38.0, 4.0) / (1.0 + std::pow (f / 38.0, 4.0));
        const double shelf = 1.0 + (std::pow (10.0, 0.4) - 1.0) * (f * f) / (f * f + 1500.0 * 1500.0);
        return (float) (hp * shelf);
    }

    float lowShare (int band, float crossoverHz) noexcept
    {
        const double r = std::pow (bandCentre (band) / std::max (1.0f, crossoverHz), 4.0);
        return (float) (1.0 / (1.0 + r));
    }

    BandEnergy analyseBands (const float* x, int n, double sampleRate, double hopSeconds)
    {
        BandEnergy out;
        out.sampleRate = sampleRate;
        out.hop = std::max (1, (int) std::lround (hopSeconds * sampleRate));
        out.frames = n / out.hop;
        out.e.assign ((size_t) out.frames * numBands, 0.0f);
        const auto& edges = bandEdges();

        for (int b = 0; b < numBands; ++b)
        {
            HighPass2 hp;
            LowPass2 lp;
            hp.set (sampleRate, edges[(size_t) b]);
            lp.set (sampleRate, std::min ((double) edges[(size_t) b + 1], 0.45 * sampleRate));
            int i = 0;
            for (int f = 0; f < out.frames; ++f)
            {
                double acc = 0.0;
                for (int k = 0; k < out.hop; ++k, ++i)
                {
                    const float y = lp.process (hp.process (x[i]));
                    acc += (double) y * y;
                }
                out.at (f, b) = (float) (acc / out.hop);
            }
        }
        return out;
    }

    double audibleOverlap (double t, double m) noexcept
    {
        if (t <= 0.0 || m <= 0.0)
            return 0.0;
        if (m >= t)
            return t;
        const double belowDb = 10.0 * std::log10 (t / m); // > 0
        return belowDb >= 15.0 ? 0.0 : m * (1.0 - belowDb / 15.0);
    }

    double overlap (const BandEnergy& trigger, const BandEnergy& main) noexcept
    {
        const int frames = std::min (trigger.frames, main.frames);
        double sum = 0.0;
        for (int f = 0; f < frames; ++f)
            for (int b = 0; b < numBands; ++b)
                sum += audibleOverlap (trigger.at (f, b), main.at (f, b));
        return sum;
    }

    double weightedEnergy (const BandEnergy& x) noexcept
    {
        double sum = 0.0;
        for (int f = 0; f < x.frames; ++f)
            for (int b = 0; b < numBands; ++b)
                sum += (double) loudnessWeight (b) * x.at (f, b);
        return sum;
    }
}
