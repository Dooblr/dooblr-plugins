#pragma once

#include "Ladder.h"

#include <algorithm>
#include <cmath>

namespace dooblr303::dsp
{
    /** Front-panel and Advanced settings, in engineering units. Smoothed inside the engine. */
    struct Settings
    {
        double tuneSemis  = 0.0;    // Tuning, semitones
        double cutoffHz   = 900.0;  // Cut Off Freq: resonant frequency of the VCF
        double resonance  = 0.6;    // 0..1 (VR4 50K B: linear)
        double envMod     = 0.5;    // 0..1
        double decayMs    = 600.0;  // MEG decay, time to fall to 10 %
        double accent     = 0.6;    // 0..1
        double square     = 0.0;    // 0 saw .. 1 square (the Waveform switch, crossfaded over 5 ms)
        double drive      = 0.3;    // 0..1, VCF input drive
        double slideMs    = 60.0;   // slide: time to reach 95 % of the interval (3 RC time constants)
        double gain       = 1.0;    // linear output gain (Volume)
    };

    /** Monophonic voice: VCO -> waveshaper -> VCF (+ accent sweep) -> VCA, with MEG / VEG.
        Runs at the (oversampled) internal rate; one call to process() per internal sample. */
    class Engine
    {
    public:
        // ---- circuit constants (see design/plugins/dooblr-303.md for where each one comes from)
        static constexpr double minDecayMs = 200.0, maxDecayMs = 2000.0;
        static constexpr double envModOctaves = 4.0;       // MEG peak at Env Mod 100 %
        static constexpr double envModShiftOctaves = 0.8;  // Env Mod also lowers the base cutoff
        static constexpr double accentOctaves = 2.0;       // accent CV into the filter at Accent 100 %
        static constexpr double accentAmpBoost = 1.0;      // VCA: x(1 + boost) at Accent 100 % (+6 dB)
        static constexpr double kMaxOverCritical = 1.25;   // Resonance 100 % loop gain / linear threshold
        static constexpr double resonanceMakeup = 0.3;     // output level makeup per unit loop gain
        static constexpr double vegAttackMs = 1.0;         // VCA attack time constant
        static constexpr double vegDecayMs = 3000.0;       // VCA fixed decay, time to 10 %
        static constexpr double vegReleaseMs = 3.0;        // gate-off release time constant
        static constexpr double megAttackMs = 0.3;         // MEG rise time constant
        static constexpr double sweepChargeMs = 25.0;      // accent sweep cap: charge through the diode
        static constexpr double sweepDischargeMs = 220.0;  // accent sweep cap: discharge resistor
        static constexpr double inputLevel = 0.5;          // VCO level into the VCF
        static constexpr double outputHighpassHz = 7.0;    // output coupling cap (1 uF into ~22 k)
        static constexpr double squareRiseUs = 12.0, squareFallUs = 5.0, squareTilt = 0.12;

        void prepare (double sampleRate) noexcept
        {
            fs = sampleRate;
            ladder.setSampleRate (fs);
            smoothCoef = coefForTau (3.0);
            waveCoef = coefForTau (5.0 / 3.0);
            accentSmoothCoef = coefForTau (1.0);
            vegAttackCoef = coefForTau (vegAttackMs);
            vegReleaseCoef = coefForTau (vegReleaseMs);
            vegDecayMul = decayMultiplier (vegDecayMs);
            megAttackCoef = coefForTau (megAttackMs);
            sweepChargeCoef = coefForTau (sweepChargeMs);
            sweepDischargeCoef = coefForTau (sweepDischargeMs);
            outHpCoef = std::exp (-2.0 * pi * outputHighpassHz / fs);
            riseCoef = coefForTau (squareRiseUs / 1000.0);
            fallCoef = coefForTau (squareFallUs / 1000.0);
            if (! prepared) { cur = target; prepared = true; }
        }

        double getSampleRate() const noexcept { return fs; }

        void setSettings (const Settings& s) noexcept { target = s; }
        void snapSettings() noexcept { cur = target; }

        void reset() noexcept
        {
            ladder.reset();
            phase = 0.0; squareState = 0.0;
            veg = meg = sweep = accentCv = accentAmp = 0.0;
            gate = false; vegDecaying = false; megAttacking = false; accentActive = false; sliding = false;
            outHpX = outHpY = 0.0;
            cur = target;
        }

        /** New note. slide = glide from the current pitch without retriggering the envelopes
            (only while the gate is still high; from a closed gate the envelopes restart). */
        void noteOn (int midiNote, bool accent, bool slide) noexcept
        {
            pitchTarget = (double) midiNote;
            const bool legato = slide && gate && hasPitch;
            sliding = legato || (slide && hasPitch);
            if (! sliding || ! hasPitch)
                pitch = pitchTarget;
            hasPitch = true;
            accentActive = accent;

            if (! legato)
            {
                gate = true;
                vegDecaying = false;      // VEG attacks from wherever it is (no reset to 0: no click)
                megAttacking = true;      // MEG restarts
                megDecayMul = decayMultiplier (accent ? minDecayMs : std::clamp (cur.decayMs, minDecayMs, maxDecayMs));
            }
        }

        void gateOff() noexcept { gate = false; }
        /** All notes off: same short release as a gate off. */
        void kill() noexcept { gate = false; }
        bool isGateOn() const noexcept { return gate; }

        double process() noexcept
        {
            // --- parameter smoothing
            cur.tuneSemis += (target.tuneSemis - cur.tuneSemis) * smoothCoef;
            cur.cutoffHz  += (target.cutoffHz - cur.cutoffHz) * smoothCoef;
            cur.resonance += (target.resonance - cur.resonance) * smoothCoef;
            cur.envMod    += (target.envMod - cur.envMod) * smoothCoef;
            cur.accent    += (target.accent - cur.accent) * smoothCoef;
            cur.square    += (target.square - cur.square) * waveCoef;
            cur.gain      += (target.gain - cur.gain) * smoothCoef;
            cur.drive     += (target.drive - cur.drive) * smoothCoef;
            cur.decayMs = target.decayMs;
            cur.slideMs = target.slideMs;

            // --- pitch CV: slide is an RC (constant time, whatever the interval)
            if (sliding)
                pitch += (pitchTarget - pitch) * coefForTau (std::max (1.0, cur.slideMs) / 3.0);
            else
                pitch = pitchTarget;

            // --- VCO: exponential converter, saw + waveshaped square, band-limited (PolyBLEP)
            const double hz = 440.0 * std::exp2 ((pitch + cur.tuneSemis - 69.0) / 12.0);
            const double dt = std::min (0.45, hz / fs);
            phase += dt;
            if (phase >= 1.0) phase -= 1.0;
            const double saw = 2.0 * phase - 1.0 - polyBlep (phase, dt);
            double pulse = phase < 0.5 ? 1.0 : -1.0;
            pulse += polyBlep (phase, dt);
            double ph2 = phase + 0.5; if (ph2 >= 1.0) ph2 -= 1.0;
            pulse -= polyBlep (ph2, dt);
            // Transistor waveshaper: sloping top (follows the saw) and asymmetric rounded edges.
            const double shaped = 0.9 * pulse + squareTilt * saw;
            squareState += (shaped - squareState) * (shaped > squareState ? riseCoef : fallCoef);
            const double osc = saw * (1.0 - cur.square) + squareState * cur.square;

            // --- MEG
            if (megAttacking)
            {
                meg += (1.0 - meg) * megAttackCoef;
                if (meg >= 0.999) { meg = 1.0; megAttacking = false; }
            }
            else
                meg *= megDecayMul;

            // --- accent: MEG-shaped accent CV, the sweep capacitor (charge fast, discharge slow)
            const double accentIn = accentActive ? cur.accent * meg : 0.0;
            accentCv += (accentIn - accentCv) * accentSmoothCoef;
            sweep += (accentCv - sweep) * (accentCv > sweep ? sweepChargeCoef : sweepDischargeCoef);
            const double res = std::clamp (cur.resonance, 0.0, 1.0);
            const double accentToFilter = (1.0 - res) * accentCv + res * sweep;  // VR4's second gang

            // --- VCF
            const double octaves = std::log2 (std::max (20.0, cur.cutoffHz))
                                   + cur.envMod * (envModOctaves * meg - envModShiftOctaves)
                                   + accentOctaves * accentToFilter;
            fcNow = std::clamp (std::exp2 (octaves), 20.0, std::min (20000.0, 0.45 * fs));
            const double k = res * kMaxOverCritical * Ladder::criticalGain (Ladder::Topology::Coupled303);
            const double driveGain = 0.5 + 2.5 * std::clamp (cur.drive, 0.0, 1.0);
            double y = ladder.process (osc * inputLevel, fcNow, k, driveGain) * (1.0 + resonanceMakeup * k);

            // --- VEG and VCA
            if (gate)
            {
                if (! vegDecaying)
                {
                    veg += (1.0 - veg) * vegAttackCoef;
                    if (veg >= 0.995) vegDecaying = true;
                }
                else
                    veg *= vegDecayMul;
            }
            else
                veg -= veg * vegReleaseCoef;

            accentAmp += ((accentActive ? accentAmpBoost * cur.accent * meg : 0.0) - accentAmp) * accentSmoothCoef;
            y *= veg * (1.0 + accentAmp);

            // --- output coupling high-pass and level
            const double hp = outHpCoef * (outHpY + y - outHpX);
            outHpX = y; outHpY = hp;
            return hp * cur.gain;
        }

        // ---- introspection for the tests and the UI
        double getPitch() const noexcept      { return pitch; }
        double getMeg() const noexcept        { return meg; }
        double getVeg() const noexcept        { return veg; }
        double getSweep() const noexcept      { return sweep; }
        double getAccentCv() const noexcept   { return accentCv; }
        double getCutoffNow() const noexcept  { return fcNow; }
        Ladder& getLadder() noexcept          { return ladder; }

        static double loopGainFor (double resonance) noexcept
        {
            return std::clamp (resonance, 0.0, 1.0) * kMaxOverCritical * Ladder::criticalGain (Ladder::Topology::Coupled303);
        }

    private:
        static constexpr double pi = 3.14159265358979323846;

        double coefForTau (double ms) const noexcept { return 1.0 - std::exp (-1000.0 / (ms * fs)); }
        double decayMultiplier (double msTo10Percent) const noexcept { return std::exp (std::log (0.1) * 1000.0 / (msTo10Percent * fs)); }

        static double polyBlep (double t, double dt) noexcept
        {
            if (t < dt) { t /= dt; return t + t - t * t - 1.0; }
            if (t > 1.0 - dt) { t = (t - 1.0) / dt; return t * t + t + t + 1.0; }
            return 0.0;
        }

        double fs = 96000.0;
        Settings target, cur;
        bool prepared = false;
        Ladder ladder;

        double phase = 0.0, squareState = 0.0;
        double pitch = 48.0, pitchTarget = 48.0;
        bool hasPitch = false, sliding = false;

        bool gate = false, vegDecaying = false, megAttacking = false, accentActive = false;
        double veg = 0.0, meg = 0.0, sweep = 0.0, accentCv = 0.0, accentAmp = 0.0, fcNow = 1000.0;
        double megDecayMul = 0.999;

        double smoothCoef = 0.0, waveCoef = 0.0, accentSmoothCoef = 0.0;
        double vegAttackCoef = 0.0, vegReleaseCoef = 0.0, vegDecayMul = 1.0, megAttackCoef = 0.0;
        double sweepChargeCoef = 0.0, sweepDischargeCoef = 0.0, riseCoef = 1.0, fallCoef = 1.0;
        double outHpCoef = 1.0, outHpX = 0.0, outHpY = 0.0;
    };
}
