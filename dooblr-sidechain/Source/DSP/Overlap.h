#pragma once

#include <array>
#include <vector>

namespace dooblrsidechain::dsp
{
    /**
        Band-energy analysis used by Learn and by the tests: a bank of 10 band-pass filters
        (2nd-order high-pass + 2nd-order low-pass per band, 25 Hz .. 8 kHz) and the mean energy
        of each band in short hops (2 ms by default).
    */
    inline constexpr int numBands = 10;
    const std::array<float, numBands + 1>& bandEdges() noexcept;
    float bandCentre (int band) noexcept;
    /** Rough K-weighting per band (the loudness weight). */
    float loudnessWeight (int band) noexcept;
    /** Amplitude share of a band that the low-band crossover (Linkwitz-Riley 4th order) sends to
        the ducked low side; the rest goes to the untouched high side (the two add to 1). */
    float lowShare (int band, float crossoverHz) noexcept;

    struct BandEnergy
    {
        int frames = 0, hop = 0;
        double sampleRate = 48000.0;
        std::vector<float> e; // frames * numBands

        float at (int frame, int band) const noexcept { return e[(size_t) (frame * numBands + band)]; }
        float& at (int frame, int band) noexcept { return e[(size_t) (frame * numBands + band)]; }
    };

    BandEnergy analyseBands (const float* x, int n, double sampleRate, double hopSeconds = 0.002);

    /** Audible overlap of one band in one hop: min(trigger, main) energy, faded out as the main
        drops from level with the trigger to 15 dB below it (where it no longer masks anything). */
    double audibleOverlap (double trigger, double main) noexcept;
    /** Masking overlap: audibleOverlap summed over hops and bands. */
    double overlap (const BandEnergy& trigger, const BandEnergy& main) noexcept;
    /** K-weighted energy of a signal over all hops. */
    double weightedEnergy (const BandEnergy& x) noexcept;
}
