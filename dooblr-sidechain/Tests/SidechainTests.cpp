/*
    dooblr-sidechain console tests: the real processor, DSP, learner and editor.

    Every check prints nothing on success; failures print what was expected. Each test ends with
    "[PASS]" or "[FAIL]" and the summary line counts all checks. All signals are synthesised here.
    Set DOOBLRSIDECHAIN_EDITOR_SNAPSHOT=/path/prefix to write editor PNGs.
*/

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "Parameters.h"
#include "Presets.h"
#include "DSP/Envelope.h"
#include "DSP/Learn.h"
#include "DSP/Overlap.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iomanip>
#include <iostream>
#include <new>
#include <random>
#include <sstream>
#include <string>
#include <thread>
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
    using namespace dooblrsidechain;
    using Processor = DooblrSidechainProcessor;
    using Editor = DooblrSidechainEditor;
    using LearnState = Processor::LearnState;
    using TriggerStatus = Processor::TriggerStatus;
    namespace id = params::id;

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

    constexpr double pi = 3.14159265358979323846;

    // ---- host stand-in -------------------------------------------------------------------------
    struct TestPlayHead final : juce::AudioPlayHead
    {
        double bpm = 120.0, ppq = 0.0, sampleRate = 48000.0;
        bool playing = true, hasTempo = true;

        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying (playing);
            if (hasTempo)
            {
                info.setBpm (bpm);
                info.setPpqPosition (ppq);
                info.setTimeSignature (TimeSignature { 4, 4 });
            }
            return info;
        }

        void advance (int samples)
        {
            if (playing)
                ppq += samples * bpm / 60.0 / sampleRate;
        }
    };

    // ---- signals -------------------------------------------------------------------------------
    using Gen = std::function<float (juce::int64 n)>;

    /** A synthetic kick every `spacing` seconds from `first`: pitch 150 -> 50 Hz, decay tau. */
    Gen kicks (double sr, double spacing, double tau, double amp = 0.8, double first = 0.05)
    {
        return [=] (juce::int64 n) -> float
        {
            const double t = n / sr - first;
            if (t < 0.0)
                return 0.0f;
            const double u = std::fmod (t, spacing);
            const double phase = 2.0 * pi * (50.0 * u + 100.0 * 0.03 * (1.0 - std::exp (-u / 0.03)));
            const double click = u < 0.002 ? u / 0.002 : 1.0;
            return (float) (amp * click * std::exp (-u / tau) * std::sin (phase));
        };
    }

    /** Sustained bass: 55 Hz with two harmonics. */
    Gen bass (double sr, double amp = 0.3)
    {
        return [=] (juce::int64 n) -> float
        {
            const double t = n / sr;
            return (float) (amp * (std::sin (2 * pi * 55 * t) + 0.5 * std::sin (2 * pi * 110 * t) + 0.25 * std::sin (2 * pi * 165 * t)) / 1.75);
        };
    }

    Gen sine (double sr, double hz, double amp)
    {
        return [=] (juce::int64 n) { return (float) (amp * std::sin (2.0 * pi * hz * n / sr)); };
    }

    Gen constant (float v) { return [=] (juce::int64) { return v; }; }
    Gen silence() { return constant (0.0f); }
    Gen add (Gen a, Gen b) { return [=] (juce::int64 n) { return a (n) + b (n); }; }

    Gen noise (unsigned seed, float amp)
    {
        auto values = std::make_shared<std::vector<float>> (1 << 18);
        std::mt19937 rng (seed);
        std::uniform_real_distribution<float> d (-1.0f, 1.0f);
        for (auto& v : *values)
            v = amp * d (rng);
        return [=] (juce::int64 n) { return (*values)[(size_t) (n % (juce::int64) values->size())]; };
    }

    /** A burst of 60 Hz from t0 for `length` seconds. */
    Gen burst (double sr, double t0, double length, double amp = 0.5)
    {
        return [=] (juce::int64 n) -> float
        {
            const double t = n / sr - t0;
            return t >= 0.0 && t < length ? (float) (amp * std::sin (2.0 * pi * 60.0 * t + pi / 2.0)) : 0.0f;
        };
    }

    // ---- processor helpers ---------------------------------------------------------------------
    struct Rig
    {
        std::unique_ptr<Processor> p;
        TestPlayHead head;
        juce::int64 pos = 0;
        int block = 512;
        bool sidechain = true;
    };

    void setParam (Processor& p, const char* pid, float plain)
    {
        auto* param = p.getState().getParameter (pid);
        param->setValueNotifyingHost (param->convertTo0to1 (plain));
    }

    float getParam (Processor& p, const char* pid) { return p.getState().getRawParameterValue (pid)->load(); }

    std::unique_ptr<Rig> makeRig (double sr = 48000.0, int block = 512, bool sidechain = true,
                                  std::function<void (Processor&)> before = {}, bool learnThread = false)
    {
        auto rig = std::make_unique<Rig>();
        rig->p = std::make_unique<Processor>();
        rig->block = block;
        rig->sidechain = sidechain;
        rig->head.sampleRate = sr;
        rig->p->setLearnThreadEnabled (learnThread);
        auto layout = rig->p->getBusesLayout();
        layout.inputBuses.getReference (0) = juce::AudioChannelSet::stereo();
        layout.outputBuses.getReference (0) = juce::AudioChannelSet::stereo();
        layout.inputBuses.getReference (1) = sidechain ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled();
        rig->p->setBusesLayout (layout);
        rig->p->setPlayHead (&rig->head);
        if (before)
            before (*rig->p);
        rig->p->setRateAndBufferSizeDetails (sr, block);
        rig->p->prepareToPlay (sr, block);
        return rig;
    }

    struct Out { std::vector<float> l, r; };

    /** Runs `seconds` of main (both channels) and sidechain (both channels) through the processor. */
    Out run (Rig& rig, const Gen& main, const Gen& sc, double seconds, const std::function<void (int)>& afterBlock = {})
    {
        auto& p = *rig.p;
        const double sr = rig.head.sampleRate;
        const auto total = (juce::int64) std::llround (seconds * sr);
        const int channels = std::max (p.getTotalNumInputChannels(), p.getTotalNumOutputChannels());
        juce::AudioBuffer<float> buffer (channels, rig.block);
        juce::MidiBuffer midi;
        Out out;
        out.l.reserve ((size_t) total);
        out.r.reserve ((size_t) total);
        for (juce::int64 done = 0; done < total;)
        {
            const int n = (int) std::min<juce::int64> (rig.block, total - done);
            buffer.setSize (channels, n, false, false, true);
            for (int i = 0; i < n; ++i)
            {
                const auto m = main (rig.pos + i);
                buffer.setSample (0, i, m);
                buffer.setSample (1, i, m);
                if (channels >= 4)
                {
                    const auto s = sc (rig.pos + i);
                    buffer.setSample (2, i, s);
                    buffer.setSample (3, i, s);
                }
            }
            p.processBlock (buffer, midi);
            for (int i = 0; i < n; ++i)
            {
                out.l.push_back (buffer.getSample (0, i));
                out.r.push_back (buffer.getSample (1, i));
            }
            rig.head.advance (n);
            rig.pos += n;
            done += n;
            if (afterBlock)
                afterBlock (n);
        }
        return out;
    }

    /** Learns from the rig's signals: captures through processBlock, then analyses on this thread. */
    std::shared_ptr<const dsp::LearnResult> learnOn (Rig& rig, const Gen& main, const Gen& sc)
    {
        run (rig, main, sc, 0.1); // the host plays before Learn is pressed (tempo known)
        rig.p->startLearn();
        const double seconds = rig.p->getLearnSeconds() + 0.2;
        run (rig, main, sc, seconds);
        const bool ran = rig.p->runPendingLearnNow();
        check (ran, "learn capture completed and analysis ran");
        return rig.p->getLastLearn();
    }

    double releaseOf (const dsp::LearnResult& r)
    {
        return r.settings.sync ? dsp::divisionMs (r.settings.releaseDiv, r.bpm) : r.settings.releaseMs;
    }

    // ---- tests ---------------------------------------------------------------------------------

    void testMetadata()
    {
        Processor p;
        check (p.getName() == "dooblr-sidechain", "name is dooblr-sidechain");
        check (juce::String (JucePlugin_VersionString) == DOOBLRSIDECHAIN_PROJECT_VERSION, "plugin version matches the project version");
        check (p.getBusCount (true) == 2 && p.getBusCount (false) == 1, "two input buses (main + sidechain) and one output");
        check (p.getBus (true, 1) != nullptr && p.getBus (true, 1)->getName() == "Sidechain", "second input bus is named Sidechain");
        check (p.getBus (true, 1)->isEnabledByDefault(), "sidechain bus is on by default (hosts show the sidechain selector)");

        auto layout = p.getBusesLayout();
        const auto supports = [&] (juce::AudioChannelSet main, juce::AudioChannelSet sc)
        {
            auto l = layout;
            l.inputBuses.getReference (0) = main;
            l.outputBuses.getReference (0) = main;
            l.inputBuses.getReference (1) = sc;
            return p.checkBusesLayoutSupported (l);
        };
        check (supports (juce::AudioChannelSet::stereo(), juce::AudioChannelSet::stereo()), "stereo main + stereo sidechain");
        check (supports (juce::AudioChannelSet::stereo(), juce::AudioChannelSet::mono()), "stereo main + mono sidechain");
        check (supports (juce::AudioChannelSet::stereo(), juce::AudioChannelSet::disabled()), "stereo main, sidechain disabled");
        check (supports (juce::AudioChannelSet::mono(), juce::AudioChannelSet::mono()), "mono main + mono sidechain");
        check (! supports (juce::AudioChannelSet::stereo(), juce::AudioChannelSet::create5point1()), "5.1 sidechain rejected");

        // Append-only parameter IDs: this list may only grow at the end.
        const std::vector<std::string> expected { "depth", "release", "sync", "release_div", "curve", "band", "attack", "hold",
                                                  "threshold", "trigger_lp", "source", "beat_rate", "crossover", "mix", "output",
                                                  "lookahead", "learn_bars", "learn_goal" };
        std::vector<std::string> ids;
        for (auto* param : p.getParameters())
            if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (param))
                ids.push_back (r->getParameterID().toStdString());
        check (ids == expected, "parameter IDs in their append-only order (" + std::to_string (ids.size()) + ")");
    }

    void testLatency()
    {
        const double sr = 48000.0;
        auto rig = makeRig (sr);
        check (rig->p->getLatencySamples() == 0, "zero latency by default");
        setParam (*rig->p, id::lookahead, 3.0f); // 5 ms
        run (*rig, silence(), silence(), 0.02);
        check (rig->p->getLatencySamples() == 240, "Lookahead 5 ms reports 240 samples at 48 kHz (" + std::to_string (rig->p->getLatencySamples()) + ")");
        setParam (*rig->p, id::lookahead, 1.0f);
        run (*rig, silence(), silence(), 0.02);
        check (rig->p->getLatencySamples() == 48, "Lookahead 1 ms reports 48 samples");
        setParam (*rig->p, id::lookahead, 0.0f);
        run (*rig, silence(), silence(), 0.02);
        check (rig->p->getLatencySamples() == 0, "Lookahead Off reports zero again");

        // With 5 ms lookahead and depth 0 the output is the input delayed by exactly the latency.
        {
            auto r = makeRig (sr, 512, true, [] (Processor& p) { setParam (p, id::lookahead, 3.0f); setParam (p, id::depth, 0.0f); });
            const auto in = noise (3, 0.4f);
            const auto out = run (*r, in, kicks (sr, 0.5, 0.08), 1.0);
            bool exact = true;
            for (int i = 240; i < (int) out.l.size(); ++i)
                exact = exact && out.l[(size_t) i] == in (i - 240);
            check (exact, "Lookahead output = input delayed by the reported latency (bit-exact at depth 0)");
        }
        // The duck leads the (delayed) main by the lookahead: the gain change lands at the same output
        // sample with and without lookahead, i.e. 240 samples earlier relative to the audio.
        {
            int firstDuck[2] = { -1, -1 };
            for (int la : { 0, 1 })
            {
                auto r = makeRig (sr, 512, true, [la] (Processor& p) { setParam (p, id::lookahead, la ? 3.0f : 0.0f); });
                const auto out = run (*r, constant (0.5f), burst (sr, 0.2, 0.03), 0.4);
                for (int i = 260; i < (int) out.l.size(); ++i)
                    if (out.l[(size_t) i] < 0.4999f) { firstDuck[la] = i; break; }
            }
            check (firstDuck[0] > 0 && firstDuck[0] == firstDuck[1], "the duck starts at the same output sample with lookahead (so it leads the delayed audio by 240) ("
                                                                         + std::to_string (firstDuck[0]) + ", " + std::to_string (firstDuck[1]) + ")");
        }
    }

    void testTransparency()
    {
        const double sr = 48000.0;
        const auto in = add (noise (11, 0.3f), bass (sr));
        const auto bitExact = [&] (std::function<void (Processor&)> setup, const Gen& sc, const std::string& what)
        {
            auto r = makeRig (sr, 480, true, setup);
            const auto out = run (*r, in, sc, 3.0);
            bool exact = true;
            for (size_t i = 0; i < out.l.size(); ++i)
                exact = exact && out.l[i] == in ((juce::int64) i) && out.r[i] == in ((juce::int64) i);
            check (exact, what);
        };
        bitExact ([] (Processor& p) { setParam (p, id::depth, 0.0f); }, kicks (sr, 0.5, 0.1),
                  "Full band, depth 0, kicks on the sidechain: output bit-identical to the input");
        bitExact ([] (Processor& p) { setParam (p, id::mix, 0.0f); }, kicks (sr, 0.5, 0.1),
                  "Full band, mix 0: output bit-identical");
        bitExact ({}, silence(), "Full band, default settings, silent sidechain: output bit-identical");

        // Odd block sizes and a mono sidechain behave the same.
        {
            auto r = makeRig (sr, 77, true, [] (Processor& p) { setParam (p, id::depth, 0.0f); });
            auto layout = r->p->getBusesLayout();
            layout.inputBuses.getReference (1) = juce::AudioChannelSet::mono();
            r->p->setBusesLayout (layout);
            r->p->prepareToPlay (sr, 77);
            const auto out = run (*r, in, kicks (sr, 0.5, 0.1), 1.0);
            bool exact = true;
            for (size_t i = 0; i < out.l.size(); ++i)
                exact = exact && out.l[i] == in ((juce::int64) i);
            check (exact, "mono sidechain, 77-sample blocks, depth 0: bit-identical");
        }
    }

    void testCrossoverFlat()
    {
        for (double sr : { 44100.0, 48000.0, 96000.0 })
        {
            auto r = makeRig (sr, 512, true, [] (Processor& p) { setParam (p, id::band, 1.0f); setParam (p, id::depth, 0.0f); });
            constexpr int order = 15, n = 1 << order;
            const auto out = run (*r, [] (juce::int64 i) { return i == 0 ? 1.0f : 0.0f; }, silence(), (double) n / sr);
            juce::dsp::FFT fft (order);
            std::vector<float> data ((size_t) n * 2, 0.0f);
            std::copy (out.l.begin(), out.l.begin() + std::min ((int) out.l.size(), n), data.begin());
            fft.performFrequencyOnlyForwardTransform (data.data());
            double worst = 0.0;
            for (int k = 1; k < n / 2; ++k)
            {
                const double hz = k * sr / n;
                if (hz < 20.0 || hz > 20000.0)
                    continue;
                worst = std::max (worst, std::abs (20.0 * std::log10 (std::max (1.0e-9f, data[(size_t) k]))));
            }
            check (worst < 0.05, "Low band at depth 0 sums flat 20 Hz - 20 kHz at " + fmt (sr / 1000.0, 1) + " kHz (worst " + fmt (worst, 4) + " dB)");
        }

        // While ducking in Low mode the top stays: 4 kHz loses almost nothing, 45 Hz loses ~the depth.
        const double sr = 48000.0;
        for (double hz : { 45.0, 4000.0 })
        {
            auto r = makeRig (sr, 512, true, [] (Processor& p)
            {
                setParam (p, id::band, 1.0f); setParam (p, id::depth, 18.0f); setParam (p, id::hold, 100.0f);
                setParam (p, id::release, 200.0f); setParam (p, id::crossover, 150.0f);
            });
            const auto out = run (*r, sine (sr, hz, 0.5), burst (sr, 0.5, 0.03), 0.75);
            const auto rms = [&] (double t0, double t1)
            {
                double acc = 0.0;
                int count = 0;
                for (auto i = (size_t) (t0 * sr); i < (size_t) (t1 * sr); ++i, ++count)
                    acc += (double) out.l[i] * out.l[i];
                return 10.0 * std::log10 (acc / count + 1e-20);
            };
            const auto drop = rms (0.3, 0.45) - rms (0.52, 0.6); // before vs while fully ducked
            if (hz < 100.0)
                check (drop > 15.0 && drop < 19.0, "Low band ducks 45 Hz by about the depth (" + fmt (drop, 1) + " dB of 18)");
            else
                check (drop < 0.3, "Low band leaves 4 kHz alone while ducking (" + fmt (drop, 2) + " dB)");
        }
        // Full band ducks 4 kHz by the depth.
        {
            auto r = makeRig (sr, 512, true, [] (Processor& p) { setParam (p, id::depth, 18.0f); setParam (p, id::hold, 100.0f); });
            const auto out = run (*r, sine (sr, 4000.0, 0.5), burst (sr, 0.5, 0.03), 0.75);
            double a = 0, b = 0;
            for (auto i = (size_t) (0.3 * sr); i < (size_t) (0.45 * sr); ++i) a += (double) out.l[i] * out.l[i];
            for (auto i = (size_t) (0.52 * sr); i < (size_t) (0.6 * sr); ++i) b += (double) out.l[i] * out.l[i];
            const auto drop = 10.0 * std::log10 ((a / 0.15) / (b / 0.08));
            check (std::abs (drop - 18.0) < 0.5, "Full band ducks 4 kHz by the depth (" + fmt (drop, 2) + " dB)");
        }
    }

    struct Trace { int start = -1, attackEnd = -1, holdEnd = -1, releaseEnd = -1; std::vector<float> g; };

    Trace measureTrace (const Out& out, float level, float gMin)
    {
        Trace t;
        t.g.resize (out.l.size());
        for (size_t i = 0; i < out.l.size(); ++i)
            t.g[i] = out.l[i] / level;
        for (int i = 0; i < (int) t.g.size(); ++i)
        {
            const auto g = t.g[(size_t) i];
            if (t.start < 0 && g < 1.0f - 1.0e-6f) t.start = i;
            if (t.start >= 0 && t.attackEnd < 0 && g <= gMin + 1.0e-5f) t.attackEnd = i;
            if (t.attackEnd >= 0 && g <= gMin + 1.0e-5f) t.holdEnd = i;
            if (t.holdEnd >= 0 && t.releaseEnd < 0 && i > t.holdEnd && g >= 1.0f - 1.0e-6f) t.releaseEnd = i;
        }
        return t;
    }

    void testTiming()
    {
        const double sr = 48000.0;
        struct Case { float attack, hold, release; float curve; bool sync; int div; };
        for (const auto& c : { Case { 5.0f, 20.0f, 100.0f, 0.0f, false, 0 }, Case { 0.5f, 0.0f, 40.0f, 0.0f, false, 0 },
                               Case { 12.0f, 50.0f, 400.0f, 1.0f, false, 0 }, Case { 2.0f, 10.0f, 0.0f, 0.5f, true, 5 } })
        {
            auto r = makeRig (sr, 512, true, [&] (Processor& p)
            {
                setParam (p, id::depth, 12.0f); setParam (p, id::attack, c.attack); setParam (p, id::hold, c.hold);
                setParam (p, id::release, c.sync ? 180.0f : c.release); setParam (p, id::curve, c.curve);
                setParam (p, id::sync, c.sync ? 1.0f : 0.0f); setParam (p, id::releaseDiv, (float) c.div);
            });
            const double t0 = 0.1;
            const auto out = run (*r, constant (0.5f), burst (sr, t0, 0.03), 1.0);
            const float gMin = std::pow (10.0f, -12.0f / 20.0f);
            const auto t = measureTrace (out, 0.5f, gMin);
            const double releaseMs = c.sync ? dsp::divisionMs (c.div, 120.0) : c.release;
            const std::string what = "A " + fmt (c.attack, 1) + " / H " + fmt (c.hold, 0) + " / R " + fmt (releaseMs, 0) + " ms" + (c.sync ? " (1/8 synced at 120 BPM)" : "");
            const auto ms = [&] (int samples) { return samples * 1000.0 / sr; };
            check (t.start >= 0 && t.attackEnd > 0 && t.holdEnd > 0 && t.releaseEnd > 0, what + ": all stages found");
            if (t.releaseEnd < 0)
                continue;
            const double detect = ms (t.start - (int) (t0 * sr));
            const double attack = ms (t.attackEnd - t.start + 1);
            const double hold = ms (t.holdEnd - t.attackEnd);
            const double release = ms (t.releaseEnd - t.holdEnd);
            note (what + ": detect " + fmt (detect, 2) + ", attack " + fmt (attack, 2) + ", hold " + fmt (hold, 2) + ", release " + fmt (release, 2) + " ms");
            check (detect >= 0.0 && detect < 1.5, what + ": duck starts within 1.5 ms of the hit (" + fmt (detect, 2) + " ms)");
            const double tol = 2.0 * 1000.0 / sr; // two samples
            check (std::abs (attack - c.attack) <= tol + 0.001, what + ": attack " + fmt (attack, 3) + " ms");
            if (c.curve < 0.75f)
            {
                // An S-curve leaves the floor and lands too gently to time by threshold; it is covered
                // by the sample-by-sample comparison below.
                check (std::abs (hold - c.hold) <= tol + 0.001, what + ": hold " + fmt (hold, 3) + " ms");
                check (std::abs (release - releaseMs) <= tol + 0.001, what + ": release " + fmt (release, 3) + " ms");
            }

            // Sample by sample against the stage times measured from the detected start.
            {
                dsp::DuckTiming timing;
                timing.attackSamples = c.attack * 0.001 * sr;
                timing.holdSamples = c.hold * 0.001 * sr;
                timing.releaseSamples = releaseMs * 0.001 * sr;
                timing.curve = c.curve;
                dsp::DuckEnvelope env;
                env.trigger();
                double worst = 0.0;
                for (int i = t.start; i < (int) t.g.size(); ++i)
                {
                    const float expectedG = dsp::duckGain (env.next (timing), gMin, 1.0f);
                    worst = std::max (worst, (double) std::abs (expectedG - t.g[(size_t) i]));
                }
                const int endSample = t.start + (int) std::ceil ((c.attack + c.hold) * 0.001 * sr + releaseMs * 0.001 * sr);
                check (worst < 2.0e-5, what + ": the gain follows attack / hold / release sample-accurately from the hit (worst " + fmt (worst * 1e6, 2) + "e-6)");
                check (endSample < (int) t.g.size() && t.g[(size_t) endSample] == 1.0f && t.g[(size_t) endSample - (int) (0.1 * releaseMs * 0.001 * sr)] < 1.0f,
                       what + ": fully recovered exactly at attack + hold + release");
            }

            // Release shape at a quarter of the way: matches the curve formula.
            const int q = t.holdEnd + (int) std::lround (0.25 * releaseMs * 0.001 * sr);
            const float e = (1.0f - t.g[(size_t) q]) / (1.0f - gMin);
            const float expected = dsp::releaseShape ((float) ((q - t.holdEnd) / (releaseMs * 0.001 * sr)), c.curve);
            check (std::abs (e - expected) < 0.01f, what + ": release shape at 25% (" + fmt (e, 3) + " vs " + fmt (expected, 3) + ")");
        }

        // Curve ordering at 25% of the release: exponential recovers first, S-curve last.
        const float lin = dsp::releaseShape (0.25f, 0.0f), ex = dsp::releaseShape (0.25f, 0.5f), s = dsp::releaseShape (0.25f, 1.0f);
        check (ex < lin && lin < s, "curve: exponential < linear < S-curve duck at 25% (" + fmt (ex, 3) + ", " + fmt (lin, 3) + ", " + fmt (s, 3) + ")");
        check (dsp::releaseShape (0.0f, 0.3f) == 1.0f && dsp::releaseShape (1.0f, 0.7f) < 1.0e-6f, "every curve starts fully ducked and ends recovered");

        // A retrigger during the release starts the attack from where the duck is (no jump).
        {
            auto r = makeRig (sr, 512, true, [] (Processor& p) { setParam (p, id::release, 300.0f); setParam (p, id::attack, 5.0f); });
            const auto out = run (*r, constant (0.5f), add (burst (sr, 0.1, 0.03), burst (sr, 0.25, 0.03)), 0.6);
            float worstStep = 0.0f;
            for (size_t i = 1; i < out.l.size(); ++i)
                worstStep = std::max (worstStep, std::abs (out.l[i] - out.l[i - 1]) / 0.5f);
            check (worstStep < 0.01f, "retrigger during the release has no gain jump (largest step " + fmt (worstStep, 4) + ")");
        }
    }

    void testNoSidechain()
    {
        const double sr = 48000.0;
        const auto in = add (noise (5, 0.3f), bass (sr));
        // Sidechain bus disabled by the host.
        {
            auto r = makeRig (sr, 512, false);
            check (r->p->getTotalNumInputChannels() == 2, "sidechain disabled: only the main channels");
            const auto out = run (*r, in, silence(), 2.0);
            bool exact = true;
            for (size_t i = 0; i < out.l.size(); ++i)
                exact = exact && out.l[i] == in ((juce::int64) i);
            check (exact, "no sidechain: audio passes untouched");
            check (r->p->getTriggerStatus() == TriggerStatus::noSidechain, "no sidechain: status says No sidechain");
            check (r->p->getGainReductionDb() == 0.0f, "no sidechain: no gain reduction");
            r->p->startLearn();
            run (*r, in, silence(), r->p->getLearnSeconds() + 0.1);
            r->p->runPendingLearnNow();
            const auto res = r->p->getLastLearn();
            check (res != nullptr && ! res->ok && r->p->getLearnState() == LearnState::failed, "no sidechain: Learn fails with a reason, settings untouched");
            if (res != nullptr)
                note ("learn message: " + res->message);
            check (std::abs (getParam (*r->p, id::depth) - 12.0f) < 1e-3f && std::abs (getParam (*r->p, id::release) - 180.0f) < 1e-3f, "failed learn leaves the parameters as they were");
        }
        // Sidechain routed but silent.
        {
            auto r = makeRig (sr);
            run (*r, in, silence(), 1.0);
            check (r->p->getTriggerStatus() == TriggerStatus::sidechain, "silent sidechain: not flagged before 1.5 s");
            run (*r, in, silence(), 0.8);
            check (r->p->getTriggerStatus() == TriggerStatus::silent, "silent sidechain: flagged after 1.5 s");
            run (*r, in, kicks (sr, 0.5, 0.1), 0.3);
            check (r->p->getTriggerStatus() == TriggerStatus::sidechain, "status returns to Sidechain when hits arrive");
        }
        // Host beat trigger with no sidechain at all.
        {
            auto r = makeRig (sr, 512, false, [] (Processor& p) { setParam (p, id::source, 1.0f); setParam (p, id::beatRate, 1.0f); });
            r->head.bpm = 120.0;
            r->head.ppq = 0.0;
            const auto out = run (*r, constant (0.5f), silence(), 4.0);
            check (r->p->getTriggerStatus() == TriggerStatus::beat, "host beat: status Host beat while playing");
            check (r->p->getHitCount() == 8, "host beat 1/4 at 120 BPM: 8 ducks in 4 s (" + std::to_string (r->p->getHitCount()) + ")");
            bool onGrid = true;
            for (int k = 0; k < 8; ++k)
            {
                const int beat = k * 24000;
                onGrid = onGrid && out.l[(size_t) beat] < 0.5f && (beat == 0 || out.l[(size_t) beat - 1] == 0.5f);
            }
            check (onGrid, "host beat ducks start on the beat sample (sample-accurate across 512-sample blocks)");
            r->head.playing = false;
            const auto stopped = run (*r, constant (0.5f), silence(), 1.0);
            check (r->p->getTriggerStatus() == TriggerStatus::beatStopped, "host beat: status shows the transport is stopped");
            check (std::all_of (stopped.l.begin() + 24000, stopped.l.end(), [] (float v) { return v == 0.5f; }), "host beat, stopped: no ducking");
        }
        // Transport jump (loop): the beat at the loop start triggers again.
        {
            auto r = makeRig (sr, 500, false, [] (Processor& p) { setParam (p, id::source, 1.0f); });
            run (*r, constant (0.5f), silence(), 1.9);
            const auto before = r->p->getHitCount();
            r->head.ppq = 0.0; // loop back
            run (*r, constant (0.5f), silence(), 0.1);
            check (r->p->getHitCount() == before + 1, "host beat: a loop back to the bar start triggers that beat again");
        }
    }

    // A drum-and-bass style test mix: kick on the sidechain, sustained bass (and a little top) on the main.
    struct Mix { Gen main, sc; };
    Mix testMix (double sr, double bpm, double tau, double kickAmp = 0.8)
    {
        const double spacing = 60.0 / bpm;
        return { add (bass (sr, 0.3), noise (9, 0.02f)), kicks (sr, spacing, tau, kickAmp) };
    }

    void testLearnAdapts()
    {
        const double sr = 48000.0;
        const auto learnFor = [&] (double bpm, double tau)
        {
            auto r = makeRig (sr);
            r->head.bpm = bpm;
            const auto mix = testMix (sr, bpm, tau);
            const auto res = learnOn (*r, mix.main, mix.sc);
            return res;
        };

        const auto shortKick = learnFor (120.0, 0.025);
        const auto boomyKick = learnFor (120.0, 0.15);
        check (shortKick && shortKick->ok && boomyKick && boomyKick->ok, "learn succeeds on both kicks");
        if (shortKick && boomyKick && shortKick->ok && boomyKick->ok)
        {
            note ("short kick: decay " + fmt (shortKick->kickDecayMs, 0) + " ms, learned A " + fmt (shortKick->settings.attackMs, 1) + " H "
                  + fmt (shortKick->settings.holdMs, 0) + " R " + fmt (releaseOf (*shortKick), 0) + " depth " + fmt (shortKick->settings.depthDb, 1)
                  + " curve " + fmt (shortKick->settings.curve, 2) + ", masking " + fmt (shortKick->overlapAfter * 100, 0) + "%, loss " + fmt (shortKick->lossAfterDb, 2) + " dB");
            note ("boomy kick: decay " + fmt (boomyKick->kickDecayMs, 0) + " ms, learned A " + fmt (boomyKick->settings.attackMs, 1) + " H "
                  + fmt (boomyKick->settings.holdMs, 0) + " R " + fmt (releaseOf (*boomyKick), 0) + " depth " + fmt (boomyKick->settings.depthDb, 1)
                  + " curve " + fmt (boomyKick->settings.curve, 2) + ", masking " + fmt (boomyKick->overlapAfter * 100, 0) + "%, loss " + fmt (boomyKick->lossAfterDb, 2) + " dB");
            check (shortKick->hits >= 15 && shortKick->hits <= 17, "4 bars at 120 BPM, a kick per beat: 16 hits found (" + std::to_string (shortKick->hits) + ")");
            check (shortKick->bpmFromHost && std::abs (shortKick->bpm - 120.0) < 1e-6, "learn uses the host tempo");
            check (std::abs (shortKick->spacingMs - 500.0) < 3.0, "hit spacing measured (" + fmt (shortKick->spacingMs, 1) + " ms)");
            check (shortKick->kickDecayMs < boomyKick->kickDecayMs, "the boomy kick measures a longer decay");
            const auto hs = shortKick->settings.holdMs + releaseOf (*shortKick), hb = boomyKick->settings.holdMs + releaseOf (*boomyKick);
            check (releaseOf (*shortKick) < releaseOf (*boomyKick), "short kick gets a shorter release than the boomy kick ("
                                                                      + fmt (releaseOf (*shortKick), 0) + " vs " + fmt (releaseOf (*boomyKick), 0) + " ms)");
            check (hs < 0.8 * hb, "short kick: hold + release clearly shorter (" + fmt (hs, 0) + " vs " + fmt (hb, 0) + " ms)");
        }

        const auto slow = learnFor (90.0, 0.07);
        const auto fast = learnFor (174.0, 0.07);
        check (slow && slow->ok && fast && fast->ok, "learn succeeds at 90 and 174 BPM");
        if (slow && fast && slow->ok && fast->ok)
        {
            note ("90 BPM: R " + fmt (releaseOf (*slow), 0) + " H " + fmt (slow->settings.holdMs, 0) + "; 174 BPM: R " + fmt (releaseOf (*fast), 0)
                  + " H " + fmt (fast->settings.holdMs, 0));
            check (releaseOf (*fast) < releaseOf (*slow), "faster tempo gets a shorter release (" + fmt (releaseOf (*fast), 0) + " vs " + fmt (releaseOf (*slow), 0) + " ms)");
            const auto total = fast->settings.attackMs + fast->settings.holdMs + releaseOf (*fast);
            check (total < fast->spacingMs, "at 174 BPM the duck recovers before the next hit (" + fmt (total, 0) + " of " + fmt (fast->spacingMs, 0) + " ms)");
        }

        // Synced release: learn picks a note value, not a free time.
        {
            auto r = makeRig (sr, 512, true, [] (Processor& p) { setParam (p, id::sync, 1.0f); });
            r->head.bpm = 120.0;
            const auto mix = testMix (sr, 120.0, 0.15);
            const auto res = learnOn (*r, mix.main, mix.sc);
            check (res && res->ok && res->settings.sync, "learn with Sync on keeps Sync");
            if (res && res->ok)
                check (juce::roundToInt (getParam (*r->p, id::releaseDiv)) == res->settings.releaseDiv && std::abs (getParam (*r->p, id::release) - 180.0f) < 1e-3f,
                       "learn with Sync on sets the note value (" + params::divisionNames()[res->settings.releaseDiv].toStdString() + ") and leaves Release ms alone");
        }
    }

    /** Overlap ratio and K-weighted main loss measured on processed audio (independent of the learner's model). */
    struct Measured { double ratio = 1.0, lossDb = 0.0; };
    Measured measureOnAudio (Rig& rig, const Mix& mix, double seconds)
    {
        const double sr = rig.head.sampleRate;
        const auto start = rig.pos;
        const auto out = run (rig, mix.main, mix.sc, seconds);
        std::vector<float> dry (out.l.size()), trig (out.l.size());
        for (size_t i = 0; i < out.l.size(); ++i)
        {
            dry[i] = mix.main (start + (juce::int64) i);
            trig[i] = mix.sc (start + (juce::int64) i);
        }
        const auto T = dsp::analyseBands (trig.data(), (int) trig.size(), sr);
        const auto D = dsp::analyseBands (dry.data(), (int) dry.size(), sr);
        const auto W = dsp::analyseBands (out.l.data(), (int) out.l.size(), sr);
        Measured m;
        m.ratio = dsp::overlap (T, W) / dsp::overlap (T, D);
        m.lossDb = 10.0 * std::log10 (dsp::weightedEnergy (D) / dsp::weightedEnergy (W));
        return m;
    }

    void testLearnImproves()
    {
        const double sr = 48000.0;
        for (const auto& [bpm, tau, label] : { std::tuple { 124.0, 0.12, "boomy kick, 124 BPM" }, std::tuple { 140.0, 0.035, "short kick, 140 BPM" } })
        {
            const auto mix = testMix (sr, bpm, tau);
            // Default settings, measured on the processed audio.
            auto base = makeRig (sr);
            base->head.bpm = bpm;
            run (*base, mix.main, mix.sc, 1.0);
            const auto before = measureOnAudio (*base, mix, 6.0);

            auto r = makeRig (sr);
            r->head.bpm = bpm;
            const auto res = learnOn (*r, mix.main, mix.sc);
            check (res && res->ok, std::string (label) + ": learn ran");
            if (! res || ! res->ok)
                continue;
            run (*r, mix.main, mix.sc, 0.5);
            const auto after = measureOnAudio (*r, mix, 6.0);
            const double w = dsp::goalWeight (1);
            note (std::string (label) + ": default masking " + fmt (before.ratio * 100, 1) + "% / loss " + fmt (before.lossDb, 2) + " dB; learned "
                  + fmt (after.ratio * 100, 1) + "% / loss " + fmt (after.lossDb, 2) + " dB");
            check (after.ratio < before.ratio, std::string (label) + ": learned settings leave less masking than the defaults (measured on the output)");
            check (after.ratio + w * after.lossDb < before.ratio + w * before.lossDb,
                   std::string (label) + ": learned settings score better on masking + loudness (measured, Balanced weight)");
            check (std::abs (after.ratio - res->overlapAfter) < 0.15, std::string (label) + ": learner's predicted masking matches the measurement ("
                                                                            + fmt (res->overlapAfter * 100, 1) + "% vs " + fmt (after.ratio * 100, 1) + "%)");
        }

        // Goals: Clean clears more, Loud keeps more level.
        {
            const auto mix = testMix (sr, 124.0, 0.12);
            std::shared_ptr<const dsp::LearnResult> res[3];
            for (int goal : { 0, 2 })
            {
                auto r = makeRig (sr, 512, true, [goal] (Processor& p) { setParam (p, id::learnGoal, (float) goal); });
                r->head.bpm = 124.0;
                res[goal] = learnOn (*r, mix.main, mix.sc);
            }
            if (res[0] && res[2] && res[0]->ok && res[2]->ok)
            {
                note ("Clean: masking " + fmt (res[0]->overlapAfter * 100, 1) + "%, loss " + fmt (res[0]->lossAfterDb, 2) + " dB; Loud: masking "
                      + fmt (res[2]->overlapAfter * 100, 1) + "%, loss " + fmt (res[2]->lossAfterDb, 2) + " dB");
                check (res[0]->overlapAfter < res[2]->overlapAfter && res[0]->lossAfterDb > res[2]->lossAfterDb,
                       "learn goal: Clean leaves less masking, Loud loses less level");
            }
            else
                check (false, "learn goal runs");
        }

        // Low band learn keeps more level than full band on a mix with a bright top.
        {
            const Mix bright { add (add (bass (sr, 0.3), noise (9, 0.02f)), sine (sr, 2500.0, 0.2)), kicks (sr, 0.5, 0.1) };
            std::shared_ptr<const dsp::LearnResult> full, low;
            for (int band : { 0, 1 })
            {
                auto r = makeRig (sr, 512, true, [band] (Processor& p) { setParam (p, id::band, (float) band); });
                (band ? low : full) = learnOn (*r, bright.main, bright.sc);
            }
            if (full && low && full->ok && low->ok)
                check (low->lossAfterDb < full->lossAfterDb, "Low band: the learned duck costs less main level than Full band ("
                                                                 + fmt (low->lossAfterDb, 2) + " vs " + fmt (full->lossAfterDb, 2) + " dB)");
        }
    }

    void testLearnThreadAndRealtime()
    {
        const double sr = 48000.0;
        // Background analysis: with the learn thread running, the result arrives without the test calling it.
        {
            auto r = makeRig (sr, 512, true, {}, true);
            r->head.bpm = 128.0;
            const auto mix = testMix (sr, 128.0, 0.1);
            setParam (*r->p, id::learnBars, 0.0f); // 2 bars
            r->p->startLearn();
            check (r->p->getLearnState() == LearnState::capturing, "Learn starts capturing");
            run (*r, mix.main, mix.sc, r->p->getLearnSeconds() * 0.5);
            const auto progress = r->p->getLearnProgress();
            check (progress > 0.45f && progress < 0.55f, "progress follows the capture (" + fmt (progress, 2) + ")");
            run (*r, mix.main, mix.sc, r->p->getLearnSeconds() * 0.5 + 0.05);
            const auto t0 = std::chrono::steady_clock::now();
            while ((r->p->getLearnState() == LearnState::analysing || r->p->getLearnState() == LearnState::capturing)
                   && std::chrono::steady_clock::now() - t0 < std::chrono::seconds (20))
            {
                run (*r, mix.main, mix.sc, 0.02); // audio keeps running while the thread analyses
                std::this_thread::sleep_for (std::chrono::milliseconds (5));
            }
            const auto secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
            check (r->p->getLearnState() == LearnState::done && r->p->getLastLearn() && r->p->getLastLearn()->ok,
                   "the learn thread analysed in the background (" + fmt (secs, 2) + " s)");
            r->p->startLearn();
            run (*r, mix.main, mix.sc, 0.2);
            r->p->cancelLearn();
            check (r->p->getLearnState() == LearnState::idle, "Cancel stops a capture");
        }

        // No allocations in processBlock: every mode, including while Learn captures.
        struct Mode { const char* name; std::function<void (Processor&)> setup; bool learn; };
        const std::vector<Mode> modes {
            { "default", {}, false },
            { "low band + lookahead + sync", [] (Processor& p) { setParam (p, id::band, 1.0f); setParam (p, id::lookahead, 3.0f); setParam (p, id::sync, 1.0f); }, false },
            { "host beat", [] (Processor& p) { setParam (p, id::source, 1.0f); }, false },
            { "learn capturing", {}, true },
        };
        const auto mix = testMix (sr, 120.0, 0.1);
        for (const auto& m : modes)
        {
            auto r = makeRig (sr, 512, true, m.setup);
            run (*r, mix.main, mix.sc, 0.3);
            if (m.learn)
                r->p->startLearn();
            juce::AudioBuffer<float> buffer (4, 512);
            juce::MidiBuffer midi;
            allocationCount = 0;
            countAllocations = true;
            for (int b = 0; b < 300; ++b)
            {
                for (int i = 0; i < 512; ++i)
                {
                    const auto n = r->pos + i;
                    buffer.setSample (0, i, mix.main (n));
                    buffer.setSample (1, i, mix.main (n));
                    buffer.setSample (2, i, mix.sc (n));
                    buffer.setSample (3, i, mix.sc (n));
                }
                countAllocations = true;
                r->p->processBlock (buffer, midi);
                countAllocations = false;
                r->pos += 512;
                r->head.advance (512);
            }
            countAllocations = false;
            check (allocationCount.load() == 0, std::string ("processBlock never allocates (") + m.name + ", " + std::to_string (allocationCount.load()) + " allocations)");
            if (m.learn)
                check (r->p->getLearnState() == LearnState::capturing || r->p->getLearnState() == LearnState::analysing, "capture ran during the allocation check");
        }

        // CPU: 60 s of stereo main + stereo sidechain, 512 blocks, worst case (low band, lookahead, S-curve).
        {
            auto r = makeRig (sr, 512, true, [] (Processor& p) { setParam (p, id::band, 1.0f); setParam (p, id::lookahead, 3.0f); setParam (p, id::curve, 0.75f); });
            juce::AudioBuffer<float> buffer (4, 512);
            juce::MidiBuffer midi;
            double seconds = 0.0;
            const int blocks = (int) (60.0 * sr / 512);
            for (int b = 0; b < blocks; ++b)
            {
                for (int i = 0; i < 512; ++i)
                {
                    const auto n = r->pos + i;
                    const auto m = mix.main (n), s = mix.sc (n);
                    buffer.setSample (0, i, m); buffer.setSample (1, i, m); buffer.setSample (2, i, s); buffer.setSample (3, i, s);
                }
                const auto t0 = std::chrono::steady_clock::now();
                r->p->processBlock (buffer, midi);
                seconds += std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
                r->pos += 512;
                r->head.advance (512);
            }
            const auto pct = 100.0 * seconds / 60.0;
            note ("audio thread " + fmt (pct, 3) + "% of real time (60 s, 48 kHz, stereo + stereo sidechain, low band, lookahead)");
            check (pct < 1.0, "audio thread under 1% of one core (" + fmt (pct, 3) + "%)");
        }
        // Learn analysis time for the longest common case (8 bars at 120 BPM = 16 s).
        {
            auto r = makeRig (sr, 512, true, [] (Processor& p) { setParam (p, id::learnBars, 2.0f); });
            r->p->startLearn();
            run (*r, mix.main, mix.sc, r->p->getLearnSeconds() + 0.1);
            const auto t0 = std::chrono::steady_clock::now();
            r->p->runPendingLearnNow();
            const auto secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
            note ("8-bar learn analysis took " + fmt (secs, 2) + " s (background thread)");
            check (secs < 3.0, "8-bar learn analysis under 3 s (" + fmt (secs, 2) + " s)");
        }
    }

    void testStateAndPresets()
    {
        const double sr = 48000.0;
        const auto& all = presets::factory();
        auto r = makeRig (sr);
        check (r->p->getNumPrograms() == (int) all.size() && all.size() >= 8, "factory presets exposed as programs (" + std::to_string (all.size()) + ")");
        bool namesOk = true;
        for (int i = 0; i < r->p->getNumPrograms(); ++i)
            namesOk = namesOk && r->p->getProgramName (i).isNotEmpty();
        check (namesOk, "every preset has a name");

        int lowIndex = -1;
        for (int i = 0; i < (int) all.size(); ++i)
            if (all[(size_t) i].name == "Low-End Only") lowIndex = i;
        r->p->setCurrentProgram (lowIndex);
        check (getParam (*r->p, id::band) == 1.0f && std::abs (getParam (*r->p, id::crossover) - 140.0f) < 0.6f && getParam (*r->p, id::depth) == 15.0f,
               "Low-End Only sets Low band, 140 Hz and 15 dB");
        r->p->setCurrentProgram (0);
        check (getParam (*r->p, id::band) == 0.0f && getParam (*r->p, id::depth) == 12.0f, "Default puts everything back");

        // Every preset changes the sound compared with Default (or the trigger source).
        bool allDistinct = true;
        for (size_t i = 1; i < all.size(); ++i)
            allDistinct = allDistinct && ! all[i].values.empty();
        check (allDistinct, "every preset other than Default sets something");

        // State round trip: parameters and the last learn result.
        const auto mix = testMix (sr, 120.0, 0.1);
        learnOn (*r, mix.main, mix.sc);
        setParam (*r->p, id::output, -3.0f);
        setParam (*r->p, id::lookahead, 2.0f);
        juce::MemoryBlock block;
        r->p->getStateInformation (block);
        auto q = makeRig (sr);
        q->p->setStateInformation (block.getData(), (int) block.getSize());
        bool same = true;
        for (auto* param : r->p->getParameters())
            if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (param))
                same = same && std::abs (getParam (*q->p, rp->getParameterID().toRawUTF8()) - getParam (*r->p, rp->getParameterID().toRawUTF8())) < 1e-4f;
        check (same, "every parameter survives save / load");
        const auto a = r->p->getLastLearn(), b = q->p->getLastLearn();
        check (a && b && b->ok && b->hits == a->hits && std::abs (b->overlapAfter - a->overlapAfter) < 1e-3 && b->scanCost.size() == a->scanCost.size(),
               "the learn report survives save / load");
        q->p->setStateInformation ("garbage", 7);
        check (std::abs (getParam (*q->p, id::output) + 3.0f) < 1e-3f, "invalid state data is ignored");
    }

    void testNoDeadParameters()
    {
        const double sr = 48000.0;
        const auto mix = Mix { add (bass (sr, 0.3), sine (sr, 300.0, 0.15)), kicks (sr, 0.5, 0.1) };
        const auto render = [&] (std::function<void (Processor&)> setup, Gen sc = {}, bool beatHost = true)
        {
            auto r = makeRig (sr, 512, true, setup);
            r->head.playing = beatHost;
            return run (*r, mix.main, sc ? sc : mix.sc, 2.0).l;
        };
        const auto base = render ({});
        const auto differs = [&] (const std::vector<float>& a, const std::vector<float>& b)
        {
            double d = 0.0;
            for (size_t i = 0; i < std::min (a.size(), b.size()); ++i)
                d = std::max (d, (double) std::abs (a[i] - b[i]));
            return d > 1.0e-4;
        };
        const auto changes = [&] (const char* name, std::function<void (Processor&)> a, std::function<void (Processor&)> b, Gen sc = {})
        {
            check (differs (render (a, sc), render (b, sc)), std::string (name) + " changes the output");
        };
        const auto none = [] (Processor&) {};
        changes ("depth", none, [] (Processor& p) { setParam (p, id::depth, 24.0f); });
        changes ("release", none, [] (Processor& p) { setParam (p, id::release, 60.0f); });
        changes ("sync", none, [] (Processor& p) { setParam (p, id::sync, 1.0f); });
        changes ("release_div", [] (Processor& p) { setParam (p, id::sync, 1.0f); }, [] (Processor& p) { setParam (p, id::sync, 1.0f); setParam (p, id::releaseDiv, 2.0f); });
        changes ("curve", none, [] (Processor& p) { setParam (p, id::curve, 1.0f); });
        changes ("band", none, [] (Processor& p) { setParam (p, id::band, 1.0f); });
        changes ("attack", none, [] (Processor& p) { setParam (p, id::attack, 20.0f); });
        changes ("hold", none, [] (Processor& p) { setParam (p, id::hold, 80.0f); });
        changes ("threshold", none, [] (Processor& p) { setParam (p, id::threshold, 0.0f); });
        // Hats only (8 kHz bursts): the default trigger filter ignores them, Off lets them trigger.
        const Gen hats = [sr] (juce::int64 n) { const double t = std::fmod (n / sr, 0.25); return t < 0.01 ? (float) (0.9 * std::sin (2 * pi * 8000 * n / sr)) : 0.0f; };
        changes ("trigger_lp", none, [] (Processor& p) { setParam (p, id::triggerLp, 20000.0f); }, hats);
        changes ("source", none, [] (Processor& p) { setParam (p, id::source, 1.0f); });
        changes ("beat_rate", [] (Processor& p) { setParam (p, id::source, 1.0f); }, [] (Processor& p) { setParam (p, id::source, 1.0f); setParam (p, id::beatRate, 0.0f); });
        changes ("crossover", [] (Processor& p) { setParam (p, id::band, 1.0f); }, [] (Processor& p) { setParam (p, id::band, 1.0f); setParam (p, id::crossover, 450.0f); });
        changes ("mix", none, [] (Processor& p) { setParam (p, id::mix, 50.0f); });
        changes ("output", none, [] (Processor& p) { setParam (p, id::output, -6.0f); });
        changes ("lookahead", none, [] (Processor& p) { setParam (p, id::lookahead, 2.0f); });
        check (! differs (base, render ({})), "rendering is deterministic (the comparisons above are meaningful)");

        // learn_bars sets the capture length; learn_goal is covered in "learn improves".
        auto r = makeRig (sr);
        setParam (*r->p, id::learnBars, 0.0f);
        r->p->startLearn();
        const auto two = r->p->getLearnSeconds();
        setParam (*r->p, id::learnBars, 2.0f);
        r->p->startLearn();
        const auto eight = r->p->getLearnSeconds();
        check (std::abs (two - 4.0) < 0.01 && std::abs (eight - 16.0) < 0.01, "learn_bars sets the capture length (2 bars " + fmt (two, 2) + " s, 8 bars " + fmt (eight, 2) + " s at 120 BPM)");
    }

    template <typename Fn>
    void forEachComponent (juce::Component& root, Fn&& fn)
    {
        for (auto* child : root.getChildren())
        {
            fn (*child);
            forEachComponent (*child, fn);
        }
    }

    void saveSnapshot (juce::Component& c, const juce::String& suffix)
    {
        const auto* prefix = std::getenv ("DOOBLRSIDECHAIN_EDITOR_SNAPSHOT");
        if (prefix == nullptr || *prefix == 0)
            return;
        const auto image = c.createComponentSnapshot (c.getLocalBounds(), true, 1.0f);
        const juce::File file (juce::String (prefix) + suffix + ".png");
        file.deleteFile();
        juce::FileOutputStream stream (file);
        if (stream.openedOk() && juce::PNGImageFormat().writeImageToStream (image, stream))
            note ("snapshot: " + file.getFullPathName().toStdString());
        else
            check (false, "could not write snapshot " + file.getFullPathName().toStdString());
    }

    void testEditor()
    {
        const double sr = 48000.0;
        auto r = makeRig (sr);
        r->head.bpm = 124.0;
        const auto mix = testMix (sr, 124.0, 0.12);
        learnOn (*r, mix.main, mix.sc);
        run (*r, mix.main, mix.sc, 1.0); // the display ring holds the last beats
        for (int i = 0; i < 200 && r->p->getGainReductionDb() < 12.0f; ++i)
            run (*r, mix.main, mix.sc, 512.0 / sr); // stop while a duck is on, so the meter shows it

        std::unique_ptr<juce::AudioProcessorEditor> base (r->p->createEditor());
        auto* editor = dynamic_cast<Editor*> (base.get());
        check (editor != nullptr, "createEditor returns the dooblr-sidechain editor");
        if (editor == nullptr)
            return;
        check (editor->getWidth() == 1080 && editor->getHeight() == 660, "default size 1080x660");
        if (auto* c = editor->getConstrainer())
            check (c->getMinimumWidth() == 940 && c->getMinimumHeight() == 600 && c->getMaximumWidth() == 2400 && c->getMaximumHeight() == 1400,
                   "resize limits 940x600 .. 2400x1400");

        juce::Component* surface = nullptr;
        for (auto* c : editor->getChildren())
            if (c->getComponentID() == "surface")
                surface = c;
        check (surface != nullptr, "the editor has its surface");
        if (surface == nullptr)
            return;

        const auto find = [&] (const juce::String& cid) -> juce::Component*
        {
            juce::Component* found = nullptr;
            forEachComponent (*surface, [&] (juce::Component& c) { if (c.getComponentID() == cid) found = &c; });
            return found;
        };

        const auto layoutChecks = [&] (const std::string& where)
        {
            const auto covered = editor->getLocalArea (surface, surface->getLocalBounds());
            check (std::abs (covered.getWidth() - editor->getWidth()) <= 2 && std::abs (covered.getHeight() - editor->getHeight()) <= 2,
                   where + ": the surface fills the window");
            check (surface->getWidth() >= 940 && surface->getHeight() >= 600 && surface->getWidth() <= 1240 && surface->getHeight() <= 700,
                   where + ": layout size within the designed range (" + surface->getLocalBounds().toString().toStdString() + ")");
            const auto bounds = surface->getLocalBounds();
            std::vector<juce::Component*> visible;
            for (auto* c : surface->getChildren())
                if (c->isVisible() && dynamic_cast<juce::TooltipWindow*> (c) == nullptr)
                    visible.push_back (c);
            std::string offenders;
            for (auto* c : visible)
                if (! bounds.contains (c->getBounds()) || c->getWidth() < 8 || c->getHeight() < 8)
                    offenders += c->getComponentID().toStdString() + " " + c->getBounds().toString().toStdString() + "; ";
            check (offenders.empty(), where + ": every visible control inside the window and of usable size " + offenders);
            std::string overlaps;
            for (size_t i = 0; i < visible.size(); ++i)
                for (size_t j = i + 1; j < visible.size(); ++j)
                    if (visible[i]->getBounds().intersects (visible[j]->getBounds()))
                        overlaps += visible[i]->getComponentID().toStdString() + "/" + visible[j]->getComponentID().toStdString() + " ";
            check (overlaps.empty(), where + ": no overlapping controls " + overlaps);
        };

        const std::vector<juce::String> mainControls { "learn", "depth", "release", "sync", "release_div", "curve", "bandFull", "bandLow", "duck", "meter", "learnView", "preset" };
        const std::vector<juce::String> advancedControls { "attack", "hold", "threshold", "trigger_lp", "source", "beat_rate", "crossover", "mix", "output",
                                                           "lookahead", "learn_bars", "learn_goal", "report", "scan", "preset" };
        for (const auto& [w, h] : { std::pair { 940, 600 }, std::pair { 1080, 660 }, std::pair { 2400, 1400 } })
        {
            editor->setSize (w, h);
            editor->showPage (0);
            editor->refreshNow();
            const auto where = "main " + std::to_string (w) + "x" + std::to_string (h);
            layoutChecks (where);
            bool all = true;
            std::string missing;
            for (const auto& cid : mainControls)
                if (auto* c = find (cid); c == nullptr || ! c->isVisible()) { all = false; missing += cid.toStdString() + " "; }
            check (all, where + ": every Main control visible " + missing);
            saveSnapshot (*editor, juce::String (w) + "x" + juce::String (h));
        }
        for (const auto& [w, h] : { std::pair { 940, 600 }, std::pair { 1080, 660 }, std::pair { 2400, 1400 } })
        {
            editor->setSize (w, h);
            editor->showPage (1);
            editor->refreshNow();
            const auto where = "advanced " + std::to_string (w) + "x" + std::to_string (h);
            layoutChecks (where);
            bool all = true;
            std::string missing;
            for (const auto& cid : advancedControls)
                if (auto* c = find (cid); c == nullptr || ! c->isVisible()) { all = false; missing += cid.toStdString() + " "; }
            check (all, where + ": every Advanced control visible " + missing);
            if (w == 1080)
                saveSnapshot (*editor, "advanced");
        }

        // Every parameter has a control on one of the two pages.
        bool covered = true;
        std::string uncovered;
        for (auto* param : r->p->getParameters())
            if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (param))
            {
                const auto pid = rp->getParameterID();
                const bool onPage = std::find (mainControls.begin(), mainControls.end(), pid) != mainControls.end()
                                 || std::find (advancedControls.begin(), advancedControls.end(), pid) != advancedControls.end()
                                 || pid == "band";
                if (! onPage) { covered = false; uncovered += pid.toStdString() + " "; }
            }
        check (covered, "every parameter has a control " + uncovered);

        // The duck view shows a measured beat, and the page controls drive the processor.
        editor->setSize (1080, 660);
        editor->showPage (0);
        editor->refreshNow();
        if (auto* duck = dynamic_cast<ui::DuckView*> (find ("duck")))
            check (duck->getData().hasHit && ! duck->getData().gain.empty(), "duck view shows the last measured beat");
        if (auto* low = dynamic_cast<juce::Button*> (find ("bandLow")))
        {
            static_cast<juce::Component*> (low)->handleCommandMessage (0x2f3f4f99);
            check (getParam (*r->p, id::band) == 1.0f, "Band Low button switches to the low band");
        }
        if (auto* full = dynamic_cast<juce::Button*> (find ("bandFull")))
        {
            static_cast<juce::Component*> (full)->handleCommandMessage (0x2f3f4f99);
            check (getParam (*r->p, id::band) == 0.0f, "Band Full button switches back");
        }
        if (auto* learn = dynamic_cast<juce::Button*> (find ("learn")))
        {
            static_cast<juce::Component*> (learn)->handleCommandMessage (0x2f3f4f99);
            check (r->p->getLearnState() == LearnState::capturing && learn->getButtonText() == "Cancel", "Learn button starts a capture and becomes Cancel");
            static_cast<juce::Component*> (learn)->handleCommandMessage (0x2f3f4f99);
            check (r->p->getLearnState() == LearnState::idle, "Cancel stops it");
        }
        if (auto* preset = dynamic_cast<juce::ComboBox*> (find ("preset")))
        {
            preset->setSelectedId (5, juce::sendNotificationSync);
            check (r->p->getCurrentProgram() == 4 && getParam (*r->p, id::sync) == 1.0f, "preset menu loads a factory preset");
        }
    }

    struct TestCase { const char* name; void (*run)(); };
}

int main()
{
    std::cout << std::unitbuf;
    juce::ScopedJuceInitialiser_GUI juceInitialiser;

    const std::vector<TestCase> tests {
        { "metadata, buses and parameter IDs",                testMetadata },
        { "latency and lookahead",                            testLatency },
        { "bit-transparent at depth 0 / mix 0 / no hits",     testTransparency },
        { "low-band crossover sums flat; top stays loud",     testCrossoverFlat },
        { "ducking timing accuracy and curves",               testTiming },
        { "no sidechain, silent sidechain, host beat",        testNoSidechain },
        { "learn adapts to kick length and tempo",            testLearnAdapts },
        { "learn reduces measured masking vs defaults",       testLearnImproves },
        { "learn thread, real-time safety, CPU budget",       testLearnThreadAndRealtime },
        { "state and presets",                                testStateAndPresets },
        { "no dead parameters",                               testNoDeadParameters },
        { "editor: sizes, layout, controls, snapshots",       testEditor },
    };

    int failedTests = 0;
    for (const auto& test : tests)
    {
        const auto before = failedChecks;
        std::cout << test.name << "\n";
        test.run();
        const bool ok = failedChecks == before;
        if (! ok) ++failedTests;
        std::cout << "  " << (ok ? "[PASS]" : "[FAIL]") << "\n";
    }

    std::cout << "\n" << (tests.size() - (size_t) failedTests) << " / " << tests.size() << " tests passed, "
              << passedChecks << " checks passed, " << failedChecks << " failed\n";
    return failedChecks == 0 ? 0 : 1;
}
