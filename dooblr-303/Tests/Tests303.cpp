/*
    dooblr-303 console tests: the real engine, ladder, sequencer, processor and editor.

    Every check prints nothing on success; failures print what was expected. Each test ends with
    "[PASS]" or "[FAIL]" and the summary line counts all checks. Measurements are printed so the
    numbers behind each check are visible in the log.
    Set DOOBLR303_EDITOR_SNAPSHOT=/path/prefix to write editor PNGs and
    DOOBLR303_DEMO=/path/file.wav to render an audio demo of a preset pattern.
*/

#include <juce_audio_formats/juce_audio_formats.h>

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "Parameters.h"
#include "Presets.h"
#include "DSP/Engine.h"
#include "DSP/Ladder.h"
#include "DSP/Sequencer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <new>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    std::atomic<bool> countAllocations { false };
    std::atomic<int> allocationCount { 0 };
}

void* operator new (std::size_t size)
{
    if (countAllocations.load (std::memory_order_relaxed))
        allocationCount.fetch_add (1, std::memory_order_relaxed);
    if (auto* p = std::malloc (size == 0 ? 1 : size))
        return p;
    throw std::bad_alloc();
}
void* operator new[] (std::size_t size) { return operator new (size); }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete[] (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept { std::free (p); }

namespace
{
    using namespace dooblr303;
    using Processor = Dooblr303Processor;
    using Editor = Dooblr303Editor;
    using dsp::Engine;
    using dsp::Ladder;
    namespace id = params::id;
    constexpr double pi = 3.14159265358979323846;

    int failedChecks = 0, passedChecks = 0;

    void check (bool condition, const std::string& description)
    {
        if (condition) { ++passedChecks; return; }
        ++failedChecks;
        std::cout << "    FAILED: " << description << "\n";
    }
    void note (const std::string& text) { std::cout << "    " << text << "\n"; }
    std::string fmt (double v, int decimals = 2)
    {
        std::ostringstream s;
        s << std::fixed << std::setprecision (decimals) << v;
        return s.str();
    }
    double midiHz (double n) { return 440.0 * std::pow (2.0, (n - 69.0) / 12.0); }
    double cents (double f, double ref) { return 1200.0 * std::log2 (f / ref); }
    double db (double g) { return 20.0 * std::log10 (std::max (1.0e-12, g)); }

    /** Frequency from positive-going zero crossings (linear interpolation) after removing the mean. */
    double zeroCrossingHz (const std::vector<float>& x, double fs, size_t from = 0)
    {
        double mean = 0.0;
        for (size_t i = from; i < x.size(); ++i) mean += x[i];
        mean /= (double) (x.size() - from);
        double first = -1.0, last = -1.0;
        int count = 0;
        for (size_t i = from + 1; i < x.size(); ++i)
        {
            const double a = x[i - 1] - mean, b = x[i] - mean;
            if (a < 0.0 && b >= 0.0)
            {
                const double t = (double) (i - 1) + a / (a - b);
                if (first < 0.0) first = t;
                last = t;
                ++count;
            }
        }
        return count > 1 ? (count - 1) * fs / (last - first) : 0.0;
    }

    // ------------------------------------------------------------------ processor helpers

    struct MockHost final : juce::AudioPlayHead
    {
        bool playing = false;
        double bpm = 120.0, ppq = 0.0;
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo p;
            p.setIsPlaying (playing);
            p.setBpm (bpm);
            p.setPpqPosition (ppq);
            return p;
        }
    };

    void setParam (Processor& p, const char* pid, float value)
    {
        auto* param = p.apvts.getParameter (pid);
        param->setValueNotifyingHost (param->convertTo0to1 (value));
    }

    struct Ev { int sample; juce::MidiMessage msg; };

    /** Renders n samples (left channel) in blocks of `block`, with MIDI events at absolute positions. */
    std::vector<float> render (Processor& p, int n, const std::vector<Ev>& events = {}, int block = 256, MockHost* host = nullptr,
                               std::vector<float>* right = nullptr)
    {
        std::vector<float> out;
        out.reserve ((size_t) n);
        juce::AudioBuffer<float> buf (2, block);
        juce::MidiBuffer midi;
        for (int pos = 0; pos < n; pos += block)
        {
            const int len = std::min (block, n - pos);
            juce::AudioBuffer<float> view (buf.getArrayOfWritePointers(), 2, len);
            midi.clear();
            for (const auto& e : events)
                if (e.sample >= pos && e.sample < pos + len)
                    midi.addEvent (e.msg, e.sample - pos);
            p.processBlock (view, midi);
            for (int i = 0; i < len; ++i) out.push_back (view.getSample (0, i));
            if (right != nullptr) for (int i = 0; i < len; ++i) right->push_back (view.getSample (1, i));
            if (host != nullptr && host->playing) host->ppq += len * host->bpm / (60.0 * p.getSampleRate());
        }
        return out;
    }

    Ev on (int s, int n, int vel = 90) { return { s, juce::MidiMessage::noteOn (1, n, (juce::uint8) vel) }; }
    Ev off (int s, int n) { return { s, juce::MidiMessage::noteOff (1, n) }; }

    std::unique_ptr<Processor> makeProcessor (double sr = 48000.0, int block = 256)
    {
        auto p = std::make_unique<Processor>();
        p->setRateAndBufferSizeDetails (sr, block);
        p->prepareToPlay (sr, block);
        return p;
    }

    float peakOf (const std::vector<float>& x, size_t from = 0, size_t to = SIZE_MAX)
    {
        float m = 0.0f;
        for (size_t i = from; i < std::min (to, x.size()); ++i) m = std::max (m, std::abs (x[i]));
        return m;
    }

    float maxStep (const std::vector<float>& x, size_t from, size_t to)
    {
        float m = 0.0f;
        for (size_t i = std::max<size_t> (from, 1); i < std::min (to, x.size()); ++i) m = std::max (m, std::abs (x[i] - x[i - 1]));
        return m;
    }

    // ------------------------------------------------------------------ independent filter model

    /** The coupled ladder's open-loop response, written out separately from Ladder.h (nodal
        equations, Cramer-free elimination) so the tests do not grade the code with itself. */
    std::complex<double> coupledH (double w) // w in units of the stage rate
    {
        using C = std::complex<double>;
        const double r = 0.033 / 0.018;
        const C s (0.0, w);
        // v3 = v2 / (s + 1); v2 (s + 2) = v1 + v3; v1 (s + 2) = v0 + v2; v0 (s + 2r) = r u + r v1
        // Work backwards with v3 = 1.
        const C v3 = 1.0;
        const C v2 = v3 * (s + 1.0);
        const C v1 = v2 * (s + 2.0) - v3;
        const C v0 = v1 * (s + 2.0) - v2;
        const C u = (v0 * (s + 2.0 * r) - r * v1) / r;
        return v3 / u;
    }
    std::complex<double> idealH (double w) { const std::complex<double> p = 1.0 / std::complex<double> (1.0, w); return p * p * p * p; }

    double unwrappedArg (const std::function<std::complex<double> (double)>& h, double w)
    {
        double ph = 0.0, last = 0.0;
        const int steps = 4000;
        for (int i = 1; i <= steps; ++i)
        {
            const double wi = 1.0e-4 * std::pow (w / 1.0e-4, (double) i / steps);
            const double a = std::arg (h (wi));
            double d = a - last;
            while (d > pi) d -= 2 * pi;
            while (d < -pi) d += 2 * pi;
            ph += d; last = a;
        }
        return ph;
    }

    double findArg (const std::function<std::complex<double> (double)>& h, double target)
    {
        double lo = 1.0e-3, hi = 1.0e3;
        for (int i = 0; i < 60; ++i)
        {
            const double mid = std::sqrt (lo * hi);
            if (unwrappedArg (h, mid) > target) lo = mid; else hi = mid;
        }
        return std::sqrt (lo * hi);
    }

    /** Steady-state magnitude of the ladder at frequency f (small signal, I/Q demodulation). */
    double ladderMagnitude (Ladder::Topology t, double fs, double fc, double k, double f)
    {
        Ladder l; l.setTopology (t); l.setSampleRate (fs); l.reset();
        const double amp = 1.0e-3;
        const int settle = (int) (fs * 0.4), cycles = std::max (20, (int) (f * 0.2));
        const int n = (int) std::round (cycles * fs / f);
        double I = 0.0, Q = 0.0;
        for (int i = 0; i < settle + n; ++i)
        {
            const double ph = 2.0 * pi * f * i / fs;
            const double y = l.process (amp * std::sin (ph), fc, k, 1.0);
            if (i >= settle) { I += y * std::sin (ph); Q += y * std::cos (ph); }
        }
        return 2.0 * std::sqrt (I * I + Q * Q) / n / amp;
    }

    // ================================================================== tests

    void testTuning()
    {
        for (double sr : { 44100.0, 48000.0, 96000.0 })
            for (int os : { 0, 1 })
            {
                auto p = makeProcessor (sr);
                setParam (*p, id::cutoff, 10000.0f); setParam (*p, id::resonance, 0.0f); setParam (*p, id::envMod, 0.0f);
                setParam (*p, id::accent, 0.0f); setParam (*p, id::oversampling, (float) os); setParam (*p, id::volume, -6.0f);
                for (int n : { 24, 36, 48, 60, 72 })
                {
                    render (*p, 2048);
                    auto x = render (*p, (int) sr, { on (0, n) });
                    render (*p, 4096, { off (0, n) });
                    const double f = zeroCrossingHz (x, sr, (size_t) (sr * 0.2));
                    check (std::abs (cents (f, midiHz (n))) < 1.0, "note " + std::to_string (n) + " at " + fmt (sr, 0) + " Hz, os " + std::to_string (os)
                                                                   + ": " + fmt (f, 3) + " Hz vs " + fmt (midiHz (n), 3) + " (" + fmt (cents (f, midiHz (n)), 3) + " ct)");
                }
            }
        auto p = makeProcessor();
        setParam (*p, id::cutoff, 10000.0f); setParam (*p, id::resonance, 0.0f); setParam (*p, id::envMod, 0.0f);
        for (float tune : { -12.0f, 7.0f, 12.0f })
        {
            setParam (*p, id::tuning, tune);
            render (*p, 4800);
            auto x = render (*p, 48000, { on (0, 45) });
            render (*p, 4096, { off (0, 45) });
            const double f = zeroCrossingHz (x, 48000.0, 9600);
            check (std::abs (cents (f, midiHz (45 + tune))) < 1.0, "Tuning " + fmt (tune, 0) + " st: " + fmt (f, 3) + " Hz (" + fmt (cents (f, midiHz (45 + tune)), 3) + " ct)");
        }
        auto* tuning = dynamic_cast<juce::AudioParameterFloat*> (p->apvts.getParameter (id::tuning));
        check (tuning != nullptr && std::abs (tuning->range.start + 12.0f) < 1e-6f && std::abs (tuning->range.end - 12.0f) < 1e-6f, "Tuning spans +-1 octave");
    }

    void testCutoffTracking()
    {
        const double fs = 96000.0;
        for (auto t : { Ladder::Topology::Coupled303, Ladder::Topology::IdealFourPole })
        {
            const bool coupled = t == Ladder::Topology::Coupled303;
            double prev = 0.0;
            for (double fc : { 200.0, 400.0, 800.0, 1600.0, 3200.0, 6400.0 })
            {
                // Ring the filter just below the oscillation threshold; the ring frequency is the resonance.
                Ladder l; l.setTopology (t); l.setSampleRate (fs); l.setFeedbackHighpassHz (0.01); l.reset();
                const double k = 0.97 * Ladder::criticalGain (t);
                std::vector<float> y;
                for (int i = 0; i < (int) (fs * 0.3); ++i) y.push_back ((float) l.process (i == 0 ? 0.5 : 0.0, fc, k, 1.0));
                const double f = zeroCrossingHz (std::vector<float> (y.begin(), y.begin() + (long) (fs * 0.15)), fs, (size_t) (fs * 0.01));
                check (std::abs (f / fc - 1.0) < 0.02, std::string (coupled ? "coupled" : "ideal") + " ladder rings at " + fmt (f, 1) + " Hz for cutoff " + fmt (fc, 0));
                if (prev > 0.0)
                    check (std::abs (f / prev - 2.0) < 0.04, "one octave of cutoff moves the resonance one octave (" + fmt (f / prev, 3) + "x)");
                prev = f;
            }
        }
        // Engine: the exponential converter (Cut Off Freq, Env Mod offset) in Hz
        Engine e; e.prepare (96000.0);
        dsp::Settings s; s.envMod = 0.0; s.accent = 0.0;
        for (double fc : { 150.0, 900.0, 5000.0 })
        {
            s.cutoffHz = fc; e.setSettings (s); e.snapSettings(); e.reset();
            e.process();
            check (std::abs (e.getCutoffNow() / fc - 1.0) < 1.0e-6, "engine cutoff " + fmt (e.getCutoffNow(), 2) + " Hz for " + fmt (fc, 0));
        }
        s.cutoffHz = 1000.0; s.envMod = 1.0; e.setSettings (s); e.snapSettings(); e.reset();
        e.process();
        check (std::abs (std::log2 (e.getCutoffNow() / 1000.0) + Engine::envModShiftOctaves) < 1.0e-6, "Env Mod 100 % with the MEG at rest lowers the cutoff by " + fmt (Engine::envModShiftOctaves, 1) + " oct");
        e.noteOn (36, false, false);
        double peak = 0.0;
        for (int i = 0; i < 2000; ++i) { e.process(); peak = std::max (peak, e.getCutoffNow()); }
        check (std::abs (std::log2 (peak / 1000.0) - (Engine::envModOctaves - Engine::envModShiftOctaves)) < 0.01,
               "Env Mod 100 %: MEG peak sweeps the cutoff to +" + fmt (std::log2 (peak / 1000.0), 2) + " oct");
    }

    void testResonance()
    {
        const double fs = 96000.0, hp = 20.0;
        const double kc = Ladder::criticalGain (Ladder::Topology::Coupled303);
        note ("coupled ladder: -180 deg at " + fmt (Ladder::phase180Ratio (Ladder::Topology::Coupled303), 4) + " x stage rate, linear threshold k = " + fmt (kc, 3)
              + " (ideal 4-pole: k = " + fmt (Ladder::criticalGain (Ladder::Topology::IdealFourPole), 3) + ")");
        // Independent check of the threshold from the test's own model
        const double w180 = findArg (coupledH, -pi);
        check (std::abs (w180 / Ladder::phase180Ratio (Ladder::Topology::Coupled303) - 1.0) < 1.0e-3, "phase -180 deg frequency agrees with the test model (" + fmt (w180, 4) + ")");
        check (std::abs (1.0 / std::abs (coupledH (w180)) / kc - 1.0) < 1.0e-3, "threshold gain agrees with the test model (" + fmt (1.0 / std::abs (coupledH (w180)), 3) + ")");

        for (double fc : { 300.0, 1000.0, 3000.0 })
        {
            const double k = Engine::loopGainFor (1.0);
            Ladder l; l.setSampleRate (fs); l.reset();
            std::vector<float> y;
            for (int i = 0; i < (int) (fs * 3.0); ++i) y.push_back ((float) l.process (i < 10 ? 0.1 : 0.0, fc, k, 1.0));
            const std::vector<float> tail (y.begin() + (long) (fs * 2.0), y.end());
            const float amp = peakOf (tail);
            // Predicted oscillation frequency: loop phase -180 deg including the 20 Hz feedback high-pass,
            // mapped through the bilinear transform the filter uses (prewarped at the cutoff).
            const double T = 1.0 / fs;
            const double unit = 2.0 / T * std::tan (pi * fc * T) / w180;
            const double whN = 2.0 / T * std::tan (pi * hp * T) / unit;
            auto loop = [whN] (double w) { const std::complex<double> s (0.0, w); return coupledH (w) * s / (s + whN); };
            const double wx = findArg (loop, -pi) * unit;
            const double predicted = std::atan (wx * T / 2.0) / (pi * T);
            const double f = zeroCrossingHz (tail, fs);
            note ("Resonance 100 %, cutoff " + fmt (fc, 0) + " Hz: sustained " + fmt (amp, 4) + " peak at " + fmt (f, 2) + " Hz (linear prediction " + fmt (predicted, 2) + " Hz)");
            check (amp > 0.005f, "self-oscillates at Resonance 100 %, cutoff " + fmt (fc, 0));
            check (std::abs (f / predicted - 1.0) < 0.015, "self-oscillation frequency within 1.5 % of the prediction at " + fmt (fc, 0) + " Hz");
            check (amp < 0.2f, "self-oscillation amplitude is limited by the input tanh (" + fmt (amp, 4) + ")");

            Ladder l2; l2.setSampleRate (fs); l2.reset();
            float tail2 = 0.0f;
            for (int i = 0; i < (int) (fs * 2.0); ++i)
            {
                const float v = (float) l2.process (i < 10 ? 0.1 : 0.0, fc, Engine::loopGainFor (0.7), 1.0);
                if (i > fs * 1.5) tail2 = std::max (tail2, std::abs (v));
            }
            check (tail2 < 1.0e-5f, "Resonance 70 % rings down at " + fmt (fc, 0) + " Hz (tail " + std::to_string (tail2) + ")");
        }
        // The feedback high-pass stops self-oscillation at low cutoff, as on the original.
        Ladder l; l.setSampleRate (fs); l.reset();
        float tail = 0.0f;
        for (int i = 0; i < (int) (fs * 2.0); ++i)
        {
            const float v = (float) l.process (i < 10 ? 0.1 : 0.0, 100.0, Engine::loopGainFor (1.0), 1.0);
            if (i > fs * 1.5) tail = std::max (tail, std::abs (v));
        }
        check (tail < 1.0e-4f, "no sustained self-oscillation at a 100 Hz cutoff (feedback high-pass), tail " + std::to_string (tail));
    }

    void testPoleSpread()
    {
        const double fs = 96000.0, fc = 1000.0;
        const double w180 = findArg (coupledH, -pi);
        double measured[2][5] {};
        const double ratios[5] { 0.25, 0.5, 1.0, 2.0, 4.0 };
        for (int ti = 0; ti < 2; ++ti)
        {
            const auto t = ti == 0 ? Ladder::Topology::Coupled303 : Ladder::Topology::IdealFourPole;
            std::string line;
            for (int i = 0; i < 5; ++i)
            {
                const double f = fc * ratios[i];
                const double m = db (ladderMagnitude (t, fs, fc, 0.0, f));
                measured[ti][i] = m;
                // Analog prediction through the bilinear map (prewarped at fc)
                const double T = 1.0 / fs;
                const double wa = 2.0 / T * std::tan (pi * f * T) / (2.0 / T * std::tan (pi * fc * T));
                const double expected = db (std::abs (ti == 0 ? coupledH (wa * w180) : idealH (wa)));
                check (std::abs (m - expected) < 0.3, std::string (ti == 0 ? "coupled" : "ideal") + " |H| at " + fmt (ratios[i], 2) + " fc: "
                                                        + fmt (m, 2) + " dB, expected " + fmt (expected, 2));
                line += fmt (ratios[i], 2) + "fc " + fmt (m, 1) + " dB  ";
            }
            note (std::string (ti == 0 ? "coupled 303 ladder (k = 0): " : "ideal 4-pole ladder (k = 0): ") + line);
        }
        const double slopeCoupled = measured[0][4] - measured[0][3], slopeIdeal = measured[1][4] - measured[1][3];
        note ("slope 2fc..4fc: coupled " + fmt (slopeCoupled, 1) + " dB/oct, ideal " + fmt (slopeIdeal, 1) + " dB/oct");
        check (slopeCoupled > slopeIdeal + 2.0, "the spread poles roll off more gently above the resonance than the ideal ladder");
        check (slopeCoupled > -20.0 && slopeCoupled < -16.0, "coupled slope is close to 18 dB/oct");
        check (measured[0][0] < measured[1][0] - 6.0, "the spread poles start rolling off well below the resonance (" + fmt (measured[0][0], 1) + " vs " + fmt (measured[1][0], 1) + " dB at fc/4)");
        check (Ladder::criticalGain (Ladder::Topology::Coupled303) > 4.0 * 4.0, "the coupled ladder needs far more loop gain to oscillate than the ideal one (k = 4)");
    }

    void testEnvelopesAndAccent()
    {
        const double fs = 96000.0;
        // MEG decay range: time to 10 %
        for (double d : { 200.0, 600.0, 2000.0 })
        {
            Engine e; e.prepare (fs);
            dsp::Settings s; s.decayMs = d; e.setSettings (s); e.snapSettings(); e.reset();
            e.noteOn (36, false, false);
            int peakAt = -1, tenAt = -1;
            for (int i = 0; i < (int) (fs * 3.0); ++i)
            {
                e.process();
                if (peakAt < 0 && e.getMeg() >= 1.0) peakAt = i;
                if (peakAt >= 0 && tenAt < 0 && e.getMeg() <= 0.1) tenAt = i;
            }
            const double ms = (tenAt - peakAt) * 1000.0 / fs;
            check (std::abs (ms / d - 1.0) < 0.01, "Decay " + fmt (d, 0) + " ms: MEG falls to 10 % in " + fmt (ms, 1) + " ms");
            // Accent forces the minimum decay
            e.reset(); e.noteOn (36, true, false);
            peakAt = tenAt = -1;
            for (int i = 0; i < (int) (fs * 3.0); ++i)
            {
                e.process();
                if (peakAt < 0 && e.getMeg() >= 1.0) peakAt = i;
                if (peakAt >= 0 && tenAt < 0 && e.getMeg() <= 0.1) tenAt = i;
            }
            const double msA = (tenAt - peakAt) * 1000.0 / fs;
            check (std::abs (msA / Engine::minDecayMs - 1.0) < 0.01, "accented note at Decay " + fmt (d, 0) + ": MEG decays in " + fmt (msA, 1) + " ms (minimum)");
        }
        auto holder = makeProcessor();
        auto* decay = dynamic_cast<juce::AudioParameterFloat*> (holder->apvts.getParameter (id::decay));
        check (decay != nullptr && std::abs (decay->range.start - 200.0f) < 1e-3f && std::abs (decay->range.end - 2000.0f) < 1e-3f, "Decay parameter spans 200 ms .. 2 s");

        // Accent sweep build-up: 16ths at 125 BPM, every step accented
        auto sweepPeaks = [fs] (double resonance, double spacingSteps)
        {
            Engine e; e.prepare (fs);
            dsp::Settings s; s.resonance = resonance; s.accent = 1.0; s.envMod = 0.0; s.cutoffHz = 500.0;
            e.setSettings (s); e.snapSettings(); e.reset();
            const int step = (int) (fs * 60.0 / 125.0 / 4.0 * spacingSteps);
            std::vector<double> peaks, cutoffPeaks;
            for (int n = 0; n < 6; ++n)
            {
                e.noteOn (36, true, false);
                double pk = 0.0, cpk = 0.0;
                for (int i = 0; i < step; ++i)
                {
                    if (i == step / 2) e.gateOff();
                    e.process();
                    pk = std::max (pk, e.getSweep());
                    cpk = std::max (cpk, e.getCutoffNow());
                }
                peaks.push_back (pk); cutoffPeaks.push_back (cpk);
            }
            return std::make_pair (peaks, cutoffPeaks);
        };
        const auto [sw, cut] = sweepPeaks (1.0, 1.0);
        note ("accent sweep peaks (Resonance 100 %, 16ths at 125 BPM): " + fmt (sw[0], 3) + " " + fmt (sw[1], 3) + " " + fmt (sw[2], 3) + " " + fmt (sw[3], 3) + " " + fmt (sw[4], 3) + " " + fmt (sw[5], 3));
        note ("cutoff peaks: " + fmt (cut[0], 0) + " " + fmt (cut[1], 0) + " " + fmt (cut[2], 0) + " " + fmt (cut[3], 0) + " Hz");
        check (sw[1] > sw[0] && sw[2] > sw[1] && sw[3] > sw[2], "consecutive accents build up the sweep");
        check (sw[3] > 1.25 * sw[0], "4th accent's sweep is at least 25 % above the 1st (" + fmt (sw[3] / sw[0], 2) + "x)");
        check (cut[3] > cut[0] * 1.15, "and the filter opens further on each accent (" + fmt (cut[3] / cut[0], 2) + "x)");
        const auto [swSpaced, cutSpaced] = sweepPeaks (1.0, 16.0);
        check (std::abs (swSpaced[3] / swSpaced[0] - 1.0) < 0.03, "accents a bar apart do not build up (" + fmt (swSpaced[3] / swSpaced[0], 3) + "x)");
        const auto [swDirect, cutDirect] = sweepPeaks (0.0, 1.0);
        check (std::abs (cutDirect[3] / cutDirect[0] - 1.0) < 0.03, "Resonance 0 %: accent CV bypasses the sweep cap, no build-up (" + fmt (cutDirect[3] / cutDirect[0], 3) + "x)");

        // VCA accent boost
        auto p = makeProcessor();
        setParam (*p, id::accent, 100.0f); setParam (*p, id::envMod, 0.0f); setParam (*p, id::resonance, 0.0f); setParam (*p, id::accentThreshold, 100.0f);
        render (*p, 4800);
        auto plain = render (*p, 9600, { on (0, 36, 90), off (9000, 36) });
        render (*p, 24000);
        auto acc = render (*p, 9600, { on (0, 36, 110), off (9000, 36) });
        const double boost = db (peakOf (acc) / peakOf (plain));
        note ("accent boost at Accent 100 %: " + fmt (boost, 2) + " dB");
        check (boost > 3.0, "velocity >= threshold accents the note (VCA boost > 3 dB)");
    }

    void testSlide()
    {
        const double fs = 96000.0;
        for (double slideMs : { 60.0, 120.0 })
            for (int interval : { 12, 2, -7 })
            {
                Engine e; e.prepare (fs);
                dsp::Settings s; s.slideMs = slideMs; e.setSettings (s); e.snapSettings(); e.reset();
                e.noteOn (40, false, false);
                for (int i = 0; i < 9600; ++i) e.process();
                const double megBefore = e.getMeg();
                e.noteOn (40 + interval, false, true);
                int at95 = -1;
                for (int i = 0; i < (int) fs; ++i)
                {
                    e.process();
                    if (at95 < 0 && std::abs (e.getPitch() - 40.0) >= 0.95 * std::abs (interval)) at95 = i + 1;
                }
                const double ms = at95 * 1000.0 / fs;
                check (std::abs (ms / slideMs - 1.0) < 0.02, "slide " + std::to_string (interval) + " st reaches 95 % in " + fmt (ms, 2) + " ms (Slide Time " + fmt (slideMs, 0) + ")");
                check (e.getMeg() < megBefore, "a slid note does not retrigger the MEG");
            }

        // MIDI: overlapping notes slide (legato), last-note priority, return to the held key
        auto p = makeProcessor();
        render (*p, 2400);
        render (*p, 4800, { on (0, 36) });
        check (std::abs (p->getEngine().getPitch() - 36.0) < 1e-9, "first note plays at its pitch");
        render (*p, 48000, { on (0, 43) });
        check (std::abs (p->getEngine().getPitch() - 43.0) < 1e-3, "overlapping note glides to the new pitch (last-note priority)");
        render (*p, 48000, { off (0, 43) });
        check (std::abs (p->getEngine().getPitch() - 36.0) < 1e-3 && p->getEngine().isGateOn(), "releasing the top key returns to the held key with the gate still on");
        render (*p, 4800, { off (0, 36) });
        check (! p->getEngine().isGateOn(), "releasing the last key closes the gate");

        // Slide CC 65 (Advanced): when enabled, a pedal-down note glides even without overlap
        setParam (*p, id::slideCC, 1.0f);
        render (*p, 4800, { { 0, juce::MidiMessage::controllerEvent (1, 65, 127) }, on (10, 48) });
        render (*p, 4800, { off (0, 48) });
        render (*p, 480, { on (0, 60) });
        const double mid = p->getEngine().getPitch();
        check (mid > 48.0 && mid < 59.0, "Slide CC 65 on: a detached note glides (pitch " + fmt (mid, 2) + " 10 ms in)");
        render (*p, 4800, { off (0, 60), { 1, juce::MidiMessage::controllerEvent (1, 65, 0) } });
        render (*p, 480, { on (0, 36) });
        check (std::abs (p->getEngine().getPitch() - 36.0) < 1e-9, "pedal up: detached notes jump");
    }

    void testSequencerTiming()
    {
        using namespace seq;
        PatternBank bank;
        // Every step a note, so every 16th produces a note-on.
        for (int i = 0; i < numSteps; ++i) { Step s; s.note = i % 12; bank.set (0, i, s); }
        std::mt19937 rng (7);
        for (double sr : { 44100.0, 48000.0 })
            for (double bpm : { 120.0, 97.3, 174.0 })
                for (double swing : { 0.5, 0.62 })
                {
                    Sequencer sq; sq.prepare (sr);
                    BlockSettings bs; bs.swing = swing;
                    const double spq = 60.0 * sr / bpm;
                    long long t = 0;
                    std::vector<long long> starts;
                    Event ev[Sequencer::maxEvents];
                    while (t < (long long) (sr * 30.0))
                    {
                        const int n = 1 + (int) (rng() % 2048);
                        const double ppq = (double) t / spq;  // host clock: samples -> ppq
                        const int c = sq.process (bank, bs, true, ppq, bpm, n, ev, Sequencer::maxEvents);
                        for (int i = 0; i < c; ++i) if (ev[i].kind == Event::Kind::noteOn) starts.push_back (t + ev[i].sample);
                        t += n;
                    }
                    int wrong = 0;
                    const double sw = (swing - 0.5) * 2.0;
                    for (size_t k = 0; k < starts.size(); ++k)
                    {
                        const double exact = ((double) k + ((k & 1) ? sw : 0.0)) / 4.0 * spq;
                        if (starts[k] != (long long) std::ceil (exact - 1.0e-6)) ++wrong;
                    }
                    const size_t expected = (size_t) std::floor ((double) t / spq * 4.0) + 1;
                    check (wrong == 0 && (starts.size() == expected || starts.size() + 1 == expected),
                           "step starts land on the exact sample: " + fmt (sr, 0) + " Hz, " + fmt (bpm, 1) + " BPM, swing " + fmt (swing * 100, 0) + " %: "
                           + std::to_string (starts.size()) + " steps over 30 s in random blocks, " + std::to_string (wrong) + " off");
                }

        // Host relocation (loop jump) re-anchors immediately
        {
            Sequencer sq; sq.prepare (48000.0);
            BlockSettings bs;
            Event ev[Sequencer::maxEvents];
            sq.process (bank, bs, true, 0.0, 120.0, 512, ev, Sequencer::maxEvents);
            const int c = sq.process (bank, bs, true, 8.0 - 100.0 / 24000.0, 120.0, 512, ev, Sequencer::maxEvents);
            check (c >= 1 && ev[0].kind == Event::Kind::noteOn && ev[0].sample == 100 && ev[0].step == 0, "after a jump to just before bar 3 the step lands 100 samples in");
        }

        // Gate, tie, rest and slide semantics
        {
            PatternBank b;
            b.fromNotation (0, "C Ds E _ . F G _s A . C C C C C C");
            Sequencer sq; sq.prepare (48000.0);
            BlockSettings bs; bs.gateLength = 0.5;
            Event ev[Sequencer::maxEvents];
            std::vector<Event> all;
            long long t = 0;
            for (int blk = 0; blk < 200; ++blk)
            {
                const int c = sq.process (b, bs, true, (double) t / 24000.0, 120.0, 480, ev, Sequencer::maxEvents);
                for (int i = 0; i < c; ++i) { auto e = ev[i]; e.sample += (int) t; all.push_back (e); }
                t += 480;
                if (t >= 16 * 6000) break;
            }
            auto at = [&] (int sample, Event::Kind k) { for (auto& e : all) if (e.sample == sample && e.kind == k) return &e; return (Event*) nullptr; };
            check (at (0, Event::Kind::noteOn) && at (3000, Event::Kind::gateOff), "step 1: note, gate off at 50 %");
            check (at (6000, Event::Kind::noteOn) && ! at (9000, Event::Kind::gateOff), "step 2 (slide): gate stays high");
            auto* e3 = at (12000, Event::Kind::noteOn);
            check (e3 && e3->slide && e3->note == 40, "step 3 slides in from step 2");
            check (! at (15000, Event::Kind::gateOff) && ! at (18000, Event::Kind::noteOn) && at (21000, Event::Kind::gateOff), "step 4 (tie) holds step 3 and releases at its own 50 %");
            check (at (24000, Event::Kind::noteOn) == nullptr && at (30000, Event::Kind::noteOn) && ! at (30000, Event::Kind::noteOn)->slide, "step 5 (rest) is silent; step 6 retriggers");
            auto e7 = std::find_if (all.begin(), all.end(), [] (const Event& e) { return e.sample == 36000; });
            check (e7 != all.end() && e7->kind == Event::Kind::noteOn && ! e7->slide, "step 7 (after a non-slide step) retriggers");
            check (! at (45000, Event::Kind::gateOff) && at (48000, Event::Kind::noteOn) && at (48000, Event::Kind::noteOn)->slide, "step 8 is a tie with slide: gate held, step 9 slides in");
            check (at (51000, Event::Kind::gateOff) && ! at (54000, Event::Kind::gateOff) && ! at (54000, Event::Kind::noteOn), "step 9 closes at 50 %; step 10 (rest) stays silent");
        }

        // Pattern length and transpose
        {
            PatternBank b;
            b.fromNotation (0, "C D E F G A B C' C D E F G A B C'");
            b.setLength (0, 3);
            Sequencer sq; sq.prepare (48000.0);
            BlockSettings bs; bs.transpose = 5;
            Event ev[Sequencer::maxEvents];
            std::vector<int> notes;
            for (int blk = 0; blk < 75; ++blk)
            {
                const int c = sq.process (b, bs, true, blk * 480 / 24000.0, 120.0, 480, ev, Sequencer::maxEvents);
                for (int i = 0; i < c; ++i) if (ev[i].kind == Event::Kind::noteOn) notes.push_back (ev[i].note);
            }
            check (notes.size() >= 6 && notes[0] == 41 && notes[1] == 43 && notes[2] == 45 && notes[3] == 41, "3-step pattern loops, transposed +5");
        }

        // Processor: audio onsets follow the host clock to the sample (1x: no decimation filter)
        for (int os : { 0, 1 })
        {
            auto p = makeProcessor (48000.0, 512);
            MockHost host; host.bpm = 120.0;
            p->setPlayHead (&host);
            setParam (*p, id::seqMode, 1.0f); setParam (*p, id::oversampling, (float) os);
            p->patterns.fromNotation (0, "C . . . C . . . C . . . C . . .");
            render (*p, 4800);
            host.playing = true; host.ppq = 0.0;
            std::vector<int> onsets;
            const auto y = render (*p, 48000 * 4, {}, 333, &host);
            bool quiet = true;
            for (size_t i = 0; i < y.size(); ++i)
            {
                if (quiet && std::abs (y[i]) > 1.0e-5f) { onsets.push_back ((int) i); quiet = false; }
                if (! quiet && i > (size_t) onsets.back() + 12000) quiet = std::abs (y[i]) < 1.0e-7f;
            }
            bool ok = onsets.size() >= 7;
            int worst = 0;
            for (size_t k = 0; k < onsets.size(); ++k)
                worst = std::max (worst, std::abs (onsets[k] - (int) (k * 24000)));
            note ("oversampling " + std::string (os == 0 ? "1x" : "2x") + ": " + std::to_string (onsets.size()) + " onsets, worst offset " + std::to_string (worst) + " samples");
            if (os == 0) check (ok && worst == 0, "1x: every note starts exactly on its beat sample");
            else check (ok && worst <= 2, "2x: onsets within the decimation filter's delay (<= 2 samples)");
            host.playing = false;
            render (*p, 4800, {}, 512, &host);
            check (! p->isSequencerRunning() && ! p->getEngine().isGateOn(), "host stop closes the gate");
            p->setPlayHead (nullptr);
        }

        // Free-running Run (host stopped) at the Tempo knob
        {
            auto p = makeProcessor (48000.0, 512);
            setParam (*p, id::seqMode, 1.0f); setParam (*p, id::tempo, 150.0f);
            p->patterns.fromNotation (0, "C . . . C . . . C . . . C . . .");
            render (*p, 4800); // the VCO free-runs before the first note, as in a session
            setParam (*p, id::run, 1.0f);
            const auto y = render (*p, 48000 * 2);
            std::vector<int> onsets;
            bool quiet = true;
            for (size_t i = 0; i < y.size(); ++i)
            {
                if (quiet && std::abs (y[i]) > 1.0e-5f) { onsets.push_back ((int) i); quiet = false; }
                if (! quiet && i > (size_t) onsets.back() + 12000) quiet = std::abs (y[i]) < 1.0e-7f;
            }
            const int beat = (int) (48000.0 * 60.0 / 150.0);
            { std::string o; for (auto v : onsets) o += std::to_string (v) + " "; note ("free-run onsets: " + o); }
            check (onsets.size() >= 4 && onsets[0] <= 1 && std::abs (onsets[1] - onsets[0] - beat) <= 1 && std::abs (onsets[3] - onsets[2] - beat) <= 1,
                   "Run free-runs at the Tempo knob (beat " + std::to_string (beat) + " samples)");
        }
    }

    void testPatternState()
    {
        using namespace seq;
        PatternBank b;
        check (b.fromNotation (0, "C . C^a C D#s F . C^ C Ga C . A#s G^ C D#a"), "notation parses");
        check (! b.fromNotation (1, "C D E"), "short notation rejected");
        check (! b.fromNotation (1, "H . . . . . . . . . . . . . . ."), "unknown note rejected");
        const auto text = b.toString (0);
        PatternBank b2;
        check (b2.fromString (3, text) && b2.toString (3) == text, "pattern text round-trips: " + text);
        check (! b2.fromString (3, "16:zz"), "malformed pattern text rejected");
        for (int pz = 0; pz < 4; ++pz) { Step s = b.get (0, pz); check (Step::unpack (s.pack()) == s, "step packs losslessly"); }

        for (int i = 0; i < presets::count(); ++i)
            if (presets::get (i).pattern != nullptr)
                check (b2.fromNotation (0, presets::get (i).pattern), std::string ("factory pattern parses: ") + presets::get (i).name);

        auto p = makeProcessor();
        check (p->patterns.toString (0) == [] { PatternBank x; x.fromNotation (0, presets::factoryPattern (0)); return x.toString (0); }(), "fresh instance has the factory patterns");
        Step s; s.note = 7; s.octave = 1; s.accent = true; s.slide = true; s.time = Time::tie;
        p->patterns.set (5, 9, s);
        p->patterns.setLength (5, 11);
        p->patterns.clear (2);
        setParam (*p, id::pattern, 5.0f); setParam (*p, id::cutoff, 1234.0f); setParam (*p, id::transpose, -3.0f); setParam (*p, id::seqMode, 1.0f);
        juce::MemoryBlock mb;
        p->getStateInformation (mb);
        auto q = makeProcessor();
        q->setStateInformation (mb.getData(), (int) mb.getSize());
        bool same = true;
        for (int pat = 0; pat < numPatterns; ++pat) same = same && p->patterns.toString (pat) == q->patterns.toString (pat);
        check (same, "all 8 patterns restored");
        check (q->patterns.get (5, 9) == s && q->patterns.getLength (5) == 11, "edited step and length restored");
        check (q->getCurrentPatternIndex() == 5 && std::abs (q->apvts.getRawParameterValue (id::cutoff)->load() - 1234.0f) < 0.5f
               && std::lround (q->apvts.getRawParameterValue (id::transpose)->load()) == -3, "parameters restored");
        // Saving twice does not duplicate the pattern node
        juce::MemoryBlock mb2;
        q->getStateInformation (mb2);
        auto xml = juce::AudioProcessor::getXmlFromBinary (mb2.getData(), (int) mb2.getSize());
        int nodes = 0;
        if (xml != nullptr) for (auto* c : xml->getChildIterator()) if (c->hasTagName ("patterns")) ++nodes;
        check (nodes == 1, "one patterns node after save / load / save");

        // Programs
        check (presets::count() == 16, "16 presets");
        juce::StringArray names;
        int lines = 0;
        for (int i = 0; i < presets::count(); ++i) { names.addIfNotAlreadyThere (presets::get (i).name); if (presets::get (i).pattern) ++lines; }
        check (names.size() == 16 && lines == 10, "unique names, 10 acid lines + 6 sounds");
        setParam (*q, id::pattern, 2.0f);
        q->setCurrentProgram (3);
        PatternBank ref; ref.fromNotation (0, presets::get (3).pattern);
        check (q->patterns.toString (2) == ref.toString (0) && q->getCurrentProgram() == 3, "a line preset writes its pattern into the selected slot");
        check (q->patterns.toString (5) == p->patterns.toString (5), "other slots are untouched");
        const auto before = q->patterns.toString (2);
        q->setCurrentProgram (12);
        check (q->patterns.toString (2) == before && std::abs (q->apvts.getRawParameterValue (id::cutoff)->load() - presets::get (12).cutoff) < 1.0f,
               "a sound preset changes the sound only");
    }

    void testClickFree()
    {
        for (int os : { 0, 1 })
        {
            auto p = makeProcessor();
            setParam (*p, id::oversampling, (float) os);
            setParam (*p, id::cutoff, 500.0f); setParam (*p, id::resonance, 40.0f); setParam (*p, id::envMod, 0.0f); setParam (*p, id::accent, 0.0f);
            render (*p, 9600);
            const auto y = render (*p, 48000, { on (2000, 36), off (30000, 36), on (40000, 38), off (40500, 38), on (40600, 41) });
            const float sustain = maxStep (y, 8000, 29000);
            const float onset = maxStep (y, 1990, 2200);
            const float release = maxStep (y, 29990, 30300);
            const float retrig = maxStep (y, 40490, 40700);
            const float sustain41 = maxStep (y, 41500, 47000);
            note (std::string (os ? "2x" : "1x") + ": max sample step sustain " + fmt (sustain, 4) + ", note on " + fmt (onset, 4) + ", note off " + fmt (release, 4) + ", fast retrigger " + fmt (retrig, 4));
            check (onset <= sustain, "note on is no steeper than the sustained waveform");
            check (release <= sustain, "note off is no steeper than the sustained waveform");
            check (retrig <= sustain41, "retrigger during the release is no steeper than the new note's sustain (" + fmt (sustain41, 4) + ")");
            check (peakOf (y, 1000, 2000) < 1.0e-30f, "silence before the first note is exact");
        }
        // Default patch (Env Mod on): the MEG snap is a filter sweep, not a step in the output
        auto p = makeProcessor();
        render (*p, 9600);
        const auto y = render (*p, 24000, { on (2000, 36), off (20000, 36) });
        const float sustain = maxStep (y, 6000, 19000), onset = maxStep (y, 1990, 2400), release = maxStep (y, 19990, 20400);
        note ("default patch: sustain " + fmt (sustain, 4) + ", note on " + fmt (onset, 4) + ", note off " + fmt (release, 4));
        check (onset < 0.25f && release <= sustain * 1.05f, "default patch: bounded onset step, smooth release");
        // Waveform switch while a note sounds crossfades
        setParam (*p, id::waveform, 0.0f);
        render (*p, 4800, { on (0, 36) });
        auto a = render (*p, 2400);
        const float before = maxStep (a, 0, a.size());
        setParam (*p, id::waveform, 1.0f);
        auto b = render (*p, 2400);
        check (maxStep (b, 0, 400) <= std::max (before, maxStep (b, 800, 2400)) * 1.05f, "Waveform switch while playing does not click");
    }

    void testRealtimeSafety()
    {
        auto p = makeProcessor (48000.0, 512);
        MockHost host; host.bpm = 128.0;
        p->setPlayHead (&host);
        setParam (*p, id::seqMode, 1.0f);
        host.playing = true;
        juce::AudioBuffer<float> buf (2, 512);
        juce::MidiBuffer midi;
        midi.ensureSize (4096);
        int allocations = 0;
        for (int blk = 0; blk < 600; ++blk)
        {
            midi.clear();
            if (blk % 7 == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 30 + blk % 40, (juce::uint8) (60 + blk % 67)), blk % 500);
            if (blk % 7 == 3) midi.addEvent (juce::MidiMessage::noteOff (1, 30 + (blk - 3) % 40), 17);
            if (blk % 50 == 10) midi.addEvent (juce::MidiMessage::allNotesOff (1), 3);
            if (blk == 200) setParam (*p, id::oversampling, 2.0f);
            if (blk == 300) setParam (*p, id::oversampling, 0.0f);
            if (blk == 400) { setParam (*p, id::swing, 66.0f); setParam (*p, id::pattern, 4.0f); }
            if (blk == 450) host.playing = false;
            if (blk == 460) setParam (*p, id::run, 1.0f);
            if (blk % 97 == 0) p->auditionNote (50, true);
            if (blk % 97 == 5) p->auditionNote (50, false);
            allocationCount = 0;
            countAllocations = true;
            p->processBlock (buf, midi);
            countAllocations = false;
            allocations += allocationCount.load();
            if (host.playing) host.ppq += 512 * 128.0 / (60.0 * 48000.0);
        }
        check (allocations == 0, "no heap allocation in processBlock (MIDI, sequencer, host stop, Run, oversampling changes, audition): " + std::to_string (allocations));
        p->setPlayHead (nullptr);

        // CPU budget
        for (int os : { 0, 1, 2 })
        {
            auto q = makeProcessor (48000.0, 256);
            setParam (*q, id::seqMode, 1.0f); setParam (*q, id::run, 1.0f); setParam (*q, id::oversampling, (float) os);
            q->loadPreset (0);
            juce::AudioBuffer<float> b (2, 256);
            juce::MidiBuffer m;
            const int blocks = (int) (48000.0 * 10.0 / 256.0);
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < blocks; ++i) q->processBlock (b, m);
            const double sec = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
            const double pct = 100.0 * sec / 10.0;
            const double budget = os == 2 ? 12.0 : 6.0;
            note ("CPU, " + juce::String (params::oversamplingFactor (os)).toStdString() + "x oversampling: 10 s of audio in " + fmt (sec * 1000.0, 1) + " ms (" + fmt (pct, 2) + " % of one core)");
            check (pct < budget, "within the CPU budget (" + fmt (budget, 0) + " % of one core)");
        }
    }

    void testOutputSafety()
    {
        for (int os : { 0, 1, 2 })
            for (int wave : { 0, 1 })
                for (float cutoff : { 100.0f, 1500.0f, 10000.0f })
                {
                    auto p = makeProcessor();
                    setParam (*p, id::oversampling, (float) os); setParam (*p, id::waveform, (float) wave);
                    setParam (*p, id::cutoff, cutoff); setParam (*p, id::resonance, 100.0f); setParam (*p, id::accent, 100.0f);
                    setParam (*p, id::envMod, 100.0f); setParam (*p, id::drive, 100.0f); setParam (*p, id::volume, 6.0f);
                    setParam (*p, id::seqMode, 1.0f); setParam (*p, id::run, 1.0f); setParam (*p, id::tempo, 140.0f);
                    p->patterns.fromNotation (0, "Ca C^as Ca Cvas C'a C^a Cva Ca Cas C^as Cva C'as Ca Ca C^a Cva");
                    std::vector<float> right;
                    const auto y = render (*p, 48000 * 3, {}, 256, nullptr, &right);
                    bool finite = true;
                    for (auto v : y) finite = finite && std::isfinite (v);
                    const float pk = std::max (peakOf (y), peakOf (right));
                    check (finite && pk < 1.0f && pk > 0.05f, "max settings, " + juce::String (params::oversamplingFactor (os)).toStdString() + "x, " + (wave ? "square" : "saw")
                                                               + ", cutoff " + fmt (cutoff, 0) + ": peak " + fmt (db (pk), 2) + " dBFS");
                    check (y == right, "both channels carry the voice");
                }
        // Typical level (no limiting): the default patch peaks well under the knee
        auto p = makeProcessor();
        const auto y = render (*p, 48000, { on (0, 36, 90), off (40000, 36) });
        note ("default patch peak " + fmt (db (peakOf (y)), 2) + " dBFS");
        check (peakOf (y) < 0.7f, "default patch stays below the safety knee");
    }

    void testPresetsPlay()
    {
        for (int i = 0; i < presets::count(); ++i)
        {
            auto p = makeProcessor();
            p->setCurrentProgram (i);
            setParam (*p, id::seqMode, 1.0f); setParam (*p, id::run, 1.0f);
            const auto y = render (*p, 48000 * 2);
            const float pk = peakOf (y);
            check (pk > 0.03f && pk < 1.0f, std::string (presets::get (i).name) + ": plays its pattern, peak " + fmt (db (pk), 1) + " dBFS");
        }
    }

    // ------------------------------------------------------------------ editor

    void collect (juce::Component& c, std::vector<juce::Component*>& out)
    {
        for (auto* child : c.getChildren()) { out.push_back (child); collect (*child, out); }
    }

    juce::Component* findId (juce::Component& root, const juce::String& cid)
    {
        std::vector<juce::Component*> all;
        collect (root, all);
        for (auto* c : all) if (c->getComponentID() == cid) return c;
        return nullptr;
    }

    void snapshot (juce::Component& c, const juce::String& prefix, const juce::String& name)
    {
        if (prefix.isEmpty()) return;
        const juce::File file (prefix + name + ".png");
        file.deleteFile();
        juce::FileOutputStream stream (file);
        const auto image = c.createComponentSnapshot (c.getLocalBounds(), true, 1.0f);
        if (stream.openedOk() && juce::PNGImageFormat().writeImageToStream (image, stream))
            note ("snapshot: " + file.getFullPathName().toStdString());
        else
            check (false, "could not write snapshot " + file.getFullPathName().toStdString());
    }

    void testEditor()
    {
        const juce::String prefix = juce::SystemStats::getEnvironmentVariable ("DOOBLR303_EDITOR_SNAPSHOT", {});
        auto p = makeProcessor();
        std::unique_ptr<juce::AudioProcessorEditor> ed (p->createEditor());
        auto& editor = dynamic_cast<Editor&> (*ed);

        // Brand rule: no original maker / product wording anywhere in the UI
        juce::StringArray texts = editor.getPaintedText();
        std::vector<juce::Component*> all;
        collect (editor, all);
        for (auto* c : all)
        {
            if (auto* l = dynamic_cast<juce::Label*> (c)) texts.add (l->getText());
            if (auto* b = dynamic_cast<juce::Button*> (c)) texts.add (b->getButtonText());
            if (auto* k = dynamic_cast<ui::KeyButton*> (c)) { texts.add (k->caption); texts.add (k->faceText); }
            if (auto* cb = dynamic_cast<juce::ComboBox*> (c)) for (int i = 0; i < cb->getNumItems(); ++i) texts.add (cb->getItemText (i));
        }
        for (auto* param : p->getParameters()) texts.add (param->getName (100));
        for (int i = 0; i < p->getNumPrograms(); ++i) texts.add (p->getProgramName (i));
        texts.add (p->getName());
        int banned = 0;
        for (const auto& t : texts)
            for (const char* word : { "Roland", "Bass Line", "TB-303", "TB303", "Computer Controlled" })
                if (t.containsIgnoreCase (word)) { ++banned; note ("banned wording: " + t.toStdString()); }
        check (banned == 0, "no original maker / model wording in " + std::to_string (texts.size()) + " UI strings");
        check (texts.contains ("dooblr-303"), "branded dooblr-303");

        // Sizes
        for (auto [w, h] : { std::pair { 940, 600 }, std::pair { 1080, 660 }, std::pair { 2400, 1400 } })
        {
            editor.setSize (w, h);
            check (editor.getWidth() == w && editor.getHeight() == h, "editor accepts " + std::to_string (w) + "x" + std::to_string (h));
            int outside = 0, tiny = 0;
            std::vector<juce::Component*> kids;
            collect (editor, kids);
            for (auto* c : kids)
            {
                if (! c->isVisible() || c->getParentComponent() == &editor) continue;
                const auto r = c->getBoundsInParent();
                if (c->getParentComponent() != nullptr && ! c->getParentComponent()->getLocalBounds().contains (r)) { ++outside; note ("outside: " + c->getComponentID().toStdString() + " " + r.toString().toStdString()); }
                if (r.getWidth() < 12 || r.getHeight() < 12) ++tiny;
            }
            check (outside == 0 && tiny == 0, "every control fits inside the window at " + std::to_string (w) + "x" + std::to_string (h));

            // Nothing overlaps (design checklist 5): no two visible controls on the surface intersect
            int overlaps = 0;
            std::vector<juce::Component*> leaves;
            for (auto* c : kids)
                if (c->isVisible() && c->getParentComponent() != nullptr && c->getParentComponent()->getComponentID() == "surface")
                    leaves.push_back (c);
            for (size_t a = 0; a < leaves.size(); ++a)
                for (size_t b2 = a + 1; b2 < leaves.size(); ++b2)
                    if (leaves[a]->getBounds().intersects (leaves[b2]->getBounds()))
                    {
                        ++overlaps;
                        note ("overlap: " + leaves[a]->getComponentID().toStdString() + " / " + leaves[b2]->getComponentID().toStdString()
                              + " " + leaves[a]->getBounds().toString().toStdString() + " " + leaves[b2]->getBounds().toString().toStdString());
                    }
            check (overlaps == 0 && leaves.size() > 30, "no two controls overlap at " + std::to_string (w) + "x" + std::to_string (h)
                                                         + " (" + std::to_string (leaves.size()) + " controls)");
            const float scale = editor.getSurfaceScale();
            check (w > 1080 ? scale > 1.0f && scale <= 2.0f : scale <= 1.0f, "surface scale " + fmt (scale, 3));
            snapshot (editor, prefix, "main-" + juce::String (w) + "x" + juce::String (h));
        }
        editor.setSize (1080, 660);

        // Suite look: version label, header Output slider, segmented switches bound to parameters
        if (auto* v = dynamic_cast<juce::Label*> (findId (editor, "version")))
            check (v->getText() == "v" DOOBLR303_PROJECT_VERSION, "version label shows the CMake version v" DOOBLR303_PROJECT_VERSION);
        else
            check (false, "version label present");
        if (auto* outSlider = dynamic_cast<juce::Slider*> (findId (editor, id::volume)))
        {
            outSlider->setValue (-6.0, juce::sendNotificationSync);
            check (std::abs (p->apvts.getRawParameterValue (id::volume)->load() + 6.0f) < 0.11f, "header Output slider drives Volume");
            outSlider->setValue (0.0, juce::sendNotificationSync);
        }
        else
            check (false, "header Output slider present");
        {
            auto* wave = dynamic_cast<ui::SegmentedSwitch*> (findId (editor, id::waveform));
            auto* mode = dynamic_cast<ui::SegmentedSwitch*> (findId (editor, id::seqMode));
            auto* pat = dynamic_cast<ui::SegmentedSwitch*> (findId (editor, id::pattern));
            auto* ccs = dynamic_cast<ui::SegmentedSwitch*> (findId (editor, id::slideCC));
            check (wave && mode && pat && ccs && pat->getLabels().size() == 8, "Waveform, Mode, Pattern and slide-pedal selectors are segmented switches");
            if (wave && mode && pat && ccs)
            {
                wave->select (1);
                check (p->apvts.getRawParameterValue (id::waveform)->load() >= 0.5f, "Waveform switch writes the parameter");
                wave->select (0);
                mode->select (1);
                check (p->apvts.getRawParameterValue (id::seqMode)->load() >= 0.5f, "Mode switch writes the parameter");
                mode->select (0);
                pat->select (3);
                check (p->getCurrentPatternIndex() == 3, "Pattern switch selects slot 4");
                pat->select (0);
                check (p->getCurrentPatternIndex() == 0, "Pattern switch returns to slot 1");
                ccs->select (1);
                check (p->apvts.getRawParameterValue (id::slideCC)->load() >= 0.5f, "Slide pedal switch writes the parameter");
                ccs->select (0);
                setParam (*p, id::seqMode, 1.0f);
                check (mode->getSelected() == 1, "Mode switch follows a host parameter change");
                setParam (*p, id::seqMode, 0.0f);
                check (mode->getSelected() == 0, "Mode switch follows the parameter back");
            }
        }

        // Every key has a handler; lit state follows the selected step
        for (auto* c : all)
            if (auto* k = dynamic_cast<ui::KeyButton*> (c))
                check (k->onPress != nullptr, "key " + k->getComponentID().toStdString() + " has a handler");
        auto& grid = editor.getStepGrid();
        p->patterns.set (0, 4, seq::Step {});
        grid.setSelected (4);
        editor.pressKey (9);
        auto s = p->patterns.get (0, 4);
        check (s.note == 9 && s.time == seq::Time::note, "pressing A writes A into the selected step");
        auto* key = dynamic_cast<ui::KeyButton*> (findId (editor, "note_9"));
        check (key != nullptr && key->lit && key->lit(), "A key lights for the step's pitch");
        auto press = [&] (const char* cid) { auto* k = dynamic_cast<ui::KeyButton*> (findId (editor, cid)); if (k && k->onPress) k->onPress(); return k; };
        press ("key_accent"); press ("key_slide"); press ("key_up");
        s = p->patterns.get (0, 4);
        check (s.accent && s.slide && s.octave == 1, "Accent, Slide and Up keys edit the step");
        press ("key_down");
        check (p->patterns.get (0, 4).octave == -1, "Down sets the step an octave down");
        press ("key_time");
        check (p->patterns.get (0, 4).time == seq::Time::tie, "Time Mode cycles note -> tie");
        press ("key_next");
        check (grid.getSelected() == 5, "Write / Next moves to the next step");
        press ("key_back"); press ("key_back");
        check (grid.getSelected() == 3, "Back moves to the previous step");
        grid.clickCell (7, 3);
        check (p->patterns.get (0, 7).accent == ! [] { seq::PatternBank x; x.fromNotation (0, presets::factoryPattern (0)); return x.get (0, 7).accent; }(), "clicking the accent row toggles accent");
        grid.nudgePitch (7, 2);
        press ("key_transpose_up"); press ("key_transpose_up");
        check (std::lround (p->apvts.getRawParameterValue (id::transpose)->load()) == 2, "Transpose + steps the transpose");
        press ("key_run");
        check (p->apvts.getRawParameterValue (id::run)->load() >= 0.5f, "Run / Stop toggles Run");
        press ("key_clear");
        check (p->patterns.get (0, 0).time == seq::Time::rest && p->patterns.get (0, 15).time == seq::Time::rest, "Pattern Clear clears the selected pattern");

        // Audition reaches the engine through the lock-free queue
        p->apvts.getParameter (id::run)->setValueNotifyingHost (0.0f);
        editor.pressKey (0);
        render (*p, 256);
        check (p->getEngine().isGateOn(), "a key held on the panel sounds");
        if (auto* k = dynamic_cast<ui::KeyButton*> (findId (editor, "note_0"))) k->onRelease();
        render (*p, 256);
        check (! p->getEngine().isGateOn(), "releasing the panel key closes the gate");

        // Advanced page
        editor.showPage (1);
        check (findId (editor, id::accentThreshold)->isVisible() && ! grid.isVisible(), "Advanced page shows its controls and hides the panel");
        auto* len = dynamic_cast<juce::Slider*> (findId (editor, "pattern_length"));
        if (len != nullptr) len->setValue (12.0, juce::sendNotificationSync);
        check (len != nullptr && p->patterns.getLength (0) == 12, "Pattern Length edits the selected pattern");
        snapshot (editor, prefix, "advanced-1080x660");
        for (auto [w, h] : { std::pair { 940, 600 }, std::pair { 2400, 1400 } })
        {
            editor.setSize (w, h);
            snapshot (editor, prefix, "advanced-" + juce::String (w) + "x" + juce::String (h));
        }
        editor.setSize (1080, 660);
        editor.showPage (0);

        // Snapshot with a running pattern and a selected step for the record
        if (prefix.isNotEmpty())
        {
            auto q = makeProcessor();
            q->loadPreset (0);
            setParam (*q, id::seqMode, 1.0f); setParam (*q, id::run, 1.0f);
            std::unique_ptr<juce::AudioProcessorEditor> e2 (q->createEditor());
            render (*q, 30000);
            auto& ed2 = dynamic_cast<Editor&> (*e2);
            ed2.getStepGrid().setSelected (2);
            ed2.refreshFromProcessor();
            snapshot (ed2, prefix, "running-1080x660");
        }
    }

    // ------------------------------------------------------------------ demo

    void writeDemo()
    {
        const juce::String path = juce::SystemStats::getEnvironmentVariable ("DOOBLR303_DEMO", {});
        if (path.isEmpty()) { note ("SKIPPED (set DOOBLR303_DEMO to render)"); return; }
        const double sr = 48000.0;
        auto p = makeProcessor (sr, 256);
        MockHost host; host.bpm = 125.0;
        p->setPlayHead (&host);
        p->loadPreset (0);
        setParam (*p, id::seqMode, 1.0f);
        host.playing = true;
        const int bars = 8, total = (int) (bars * 4 * 60.0 / host.bpm * sr);
        juce::AudioBuffer<float> out (2, total + (int) sr);
        juce::AudioBuffer<float> buf (2, 256);
        juce::MidiBuffer midi;
        for (int pos = 0; pos < out.getNumSamples(); pos += 256)
        {
            const int len = std::min (256, out.getNumSamples() - pos);
            const double bar = pos / (sr * 4 * 60.0 / host.bpm);
            // Slow cutoff / resonance sweep over the 8 bars, like turning the knobs by hand
            setParam (*p, id::cutoff, (float) (400.0 * std::pow (2.0, 2.0 * std::sin (pi * std::min (1.0, bar / bars)))));
            setParam (*p, id::envMod, (float) (40.0 + 40.0 * std::min (1.0, bar / bars)));
            if (pos >= total) host.playing = false;
            juce::AudioBuffer<float> view (buf.getArrayOfWritePointers(), 2, len);
            p->processBlock (view, midi);
            for (int ch = 0; ch < 2; ++ch) out.copyFrom (ch, pos, view, ch, 0, len);
            if (host.playing) host.ppq += len * host.bpm / (60.0 * sr);
        }
        p->setPlayHead (nullptr);
        const juce::File file (path);
        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream (file.createOutputStream().release());
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (2).withBitsPerSample (24));
        check (writer != nullptr && writer->writeFromAudioSampleBuffer (out, 0, out.getNumSamples()), "demo written");
        note ("demo: " + path.toStdString() + " (" + fmt (out.getNumSamples() / sr, 1) + " s, peak " + fmt (db (out.getMagnitude (0, out.getNumSamples())), 2) + " dBFS)");
    }
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] {
        { "VCO tuning accuracy (sample rates, oversampling, Tuning knob)", testTuning },
        { "VCF cutoff tracking (ladder and exponential converter)",       testCutoffTracking },
        { "VCF resonance and self-oscillation frequency",                 testResonance },
        { "VCF pole spread vs the ideal ladder",                          testPoleSpread },
        { "MEG decay range, accent decay, accent sweep build-up, VCA boost", testEnvelopesAndAccent },
        { "slide time, legato, last-note priority, Slide CC",             testSlide },
        { "sequencer timing vs host tempo, gate / tie / rest / slide",    testSequencerTiming },
        { "pattern state save / load, presets",                           testPatternState },
        { "click-free note on / off",                                     testClickFree },
        { "real-time safety (no allocation) and CPU budget",              testRealtimeSafety },
        { "output under 0 dBFS at max resonance / accent",                testOutputSafety },
        { "every preset plays",                                           testPresetsPlay },
        { "editor: branding, sizes, keys, step strip, advanced page",     testEditor },
        { "audio demo (optional)",                                        writeDemo },
    };

    int failedTests = 0;
    for (const auto& t : tests)
    {
        const int before = failedChecks;
        std::cout << "== " << t.name << "\n" << std::flush;
        t.fn();
        const bool ok = failedChecks == before;
        failedTests += ok ? 0 : 1;
        std::cout << (ok ? "   [PASS] " : "   [FAIL] ") << t.name << "\n" << std::flush;
    }
    std::cout << "\n" << (sizeof (tests) / sizeof (tests[0])) - (size_t) failedTests << " / " << (sizeof (tests) / sizeof (tests[0]))
              << " tests passed, " << passedChecks << " checks passed, " << failedChecks << " failed\n";
    return failedChecks == 0 ? 0 : 1;
}
