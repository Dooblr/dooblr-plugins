/*
    dooblr-chroma console tests: the real processor, DSP and editor.

    Every check prints nothing on success; failures print what was expected. Each test
    ends with "[PASS]" or "[FAIL]" and the summary line counts all checks.
    Set DOOBLRCHROMA_EDITOR_SNAPSHOT=/path/prefix to write editor PNG snapshots.
*/

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "Parameters.h"
#include "Presets.h"
#include "PresetPaths.h"
#include "DSP/Modes.h"
#include "DSP/SynthEngine.h"
#include "UI/ControlPanel.h"
#include "UI/Theme.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <functional>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    using namespace dooblrchroma;
    namespace id = params::id;
    using Processor = DooblrChromaProcessor;
    using Editor = DooblrChromaEditor;

    int failedChecks = 0, passedChecks = 0;

    void check (bool condition, const std::string& description)
    {
        if (condition) { ++passedChecks; return; }
        ++failedChecks;
        std::cout << "    FAILED: " << description << "\n";
    }

    void note (const std::string& text) { std::cout << "    " << text << "\n"; }

    std::string fmt (double value, int decimals = 2)
    {
        std::ostringstream s;
        s << std::fixed << std::setprecision (decimals) << value;
        return s.str();
    }

    constexpr double defaultRate = 48000.0;
    constexpr int blockSize = 512;

    std::unique_ptr<Processor> makeProcessor (double rate = defaultRate, int block = blockSize)
    {
        auto p = std::make_unique<Processor>();
        p->setPlayConfigDetails (0, 2, rate, block);
        p->prepareToPlay (rate, block);
        return p;
    }

    juce::RangedAudioParameter* param (Processor& p, const juce::String& pid)
    {
        auto* r = p.getState().getParameter (pid);
        check (r != nullptr, "parameter exists: " + pid.toStdString());
        return r;
    }

    void set (Processor& p, const juce::String& pid, float plain)
    {
        if (auto* r = param (p, pid))
            r->setValueNotifyingHost (r->convertTo0to1 (plain));
    }

    float get (Processor& p, const juce::String& pid)
    {
        auto* r = param (p, pid);
        return r == nullptr ? 0.0f : r->convertFrom0to1 (r->getValue());
    }

    const presets::Factory* findFactory (const juce::String& name)
    {
        for (const auto& f : presets::factory())
            if (f.name == name)
                return &f;
        return nullptr;
    }

    void dryScientific (Processor& p)
    {
        set (p, id::mixDirect, 0.0f);
        set (p, id::mixNoise, 0.0f);
        set (p, id::mixMallet, 0.9f);
        set (p, id::layer2Level, 0.0f);
        set (p, id::layer1Level, 1.0f);
        set (p, id::l1_b_on, 0.0f);
        set (p, id::l1_a_on, 1.0f);
        set (p, id::l1_couple, 0.0f);
        set (p, id::eqLow, 0.0f);
        set (p, id::eqMid, 0.0f);
        set (p, id::eqHigh, 0.0f);
        set (p, id::compMix, 0.0f);
        set (p, id::distDrive, 0.0f);
        set (p, id::chorusMix, 0.0f);
        set (p, id::delayMix, 0.0f);
        set (p, id::reverbMix, 0.0f);
        set (p, id::vibratoDepth, 0.0f);
        set (p, id::glide, 0.0f);
        set (p, id::unisonCount, 0.0f);
        set (p, id::macro1, 0.0f);
        set (p, id::macro2, 0.0f);
        set (p, id::macro3, 0.0f);
        set (p, id::macro4, 0.0f);
        set (p, id::output, 0.0f);
        set (p, id::l1_a_pLevel, 0.0f);
        set (p, id::l1_a_pVel, 0.0f);
        set (p, id::l1_a_pitch, 0.0f);
        set (p, id::l1_a_cents, 0.0f);
        set (p, id::l1_a_key, 1.0f);
        set (p, id::l1_a_decay, 8.0f);
        set (p, id::l1_a_release, 1.0f);
        set (p, id::l1_a_material, 0.0f);
        set (p, id::l1_a_tone, 0.0f);
        set (p, id::l1_a_lowCut, 0.0f);
        set (p, id::l1_a_hit, params::kDefaultHit);
        set (p, id::l1_a_hitY, params::kDefaultHit);
        set (p, id::malletStiffness, 0.7f);
        set (p, id::malletNoise, 0.0f);
    }

    juce::MidiMessage on (int note, float vel = 0.9f)
    {
        return juce::MidiMessage::noteOn (1, note, vel);
    }

    juce::MidiMessage off (int note)
    {
        return juce::MidiMessage::noteOff (1, note);
    }

    struct Event { int sample; juce::MidiMessage message; };

    struct Render
    {
        std::vector<float> left, right;
        float peak() const
        {
            float m = 0.0f;
            for (size_t i = 0; i < left.size(); ++i)
                m = std::max ({ m, std::abs (left[i]), std::abs (right[i]) });
            return m;
        }
        bool finite() const
        {
            for (size_t i = 0; i < left.size(); ++i)
                if (! std::isfinite (left[i]) || ! std::isfinite (right[i]))
                    return false;
            return true;
        }
        int denormals() const
        {
            int n = 0;
            for (size_t i = 0; i < left.size(); ++i)
                for (auto v : { left[i], right[i] })
                    if (v != 0.0f && std::abs (v) < FLT_MIN)
                        ++n;
            return n;
        }
        double rms (size_t from = 0, size_t to = SIZE_MAX) const
        {
            to = std::min (to, left.size());
            double sum = 0.0;
            for (size_t i = from; i < to; ++i)
                sum += 0.5 * ((double) left[i] * left[i] + (double) right[i] * right[i]);
            return to > from ? std::sqrt (sum / (double) (to - from)) : 0.0;
        }
    };

    Render render (Processor& p, int numSamples, const std::vector<Event>& events = {}, int block = blockSize)
    {
        Render out;
        out.left.resize ((size_t) numSamples, 0.0f);
        out.right.resize ((size_t) numSamples, 0.0f);
        int done = 0;
        size_t ev = 0;
        while (done < numSamples)
        {
            const int n = std::min (block, numSamples - done);
            juce::AudioBuffer<float> buffer (2, n);
            buffer.clear();
            juce::MidiBuffer midi;
            while (ev < events.size() && events[ev].sample < done + n)
            {
                midi.addEvent (events[ev].message, events[ev].sample - done);
                ++ev;
            }
            p.processBlock (buffer, midi);
            for (int i = 0; i < n; ++i)
            {
                out.left[(size_t) (done + i)] = buffer.getSample (0, i);
                out.right[(size_t) (done + i)] = buffer.getSample (1, i);
            }
            done += n;
        }
        return out;
    }

    // Hann-windowed Goertzel / DFT magnitude at a frequency.
    double toneMag (const std::vector<float>& x, double sr, double hz, size_t from, size_t count)
    {
        count = std::min (count, x.size() - from);
        if (count < 16)
            return 0.0;
        const double w = 2.0 * 3.14159265358979323846 * hz / sr;
        std::complex<double> acc = 0.0;
        double winSum = 0.0;
        for (size_t n = 0; n < count; ++n)
        {
            const double hann = 0.5 - 0.5 * std::cos (2.0 * 3.14159265358979323846 * (double) n / (double) (count - 1));
            acc += (double) x[from + n] * hann * std::exp (std::complex<double> (0.0, -w * (double) n));
            winSum += hann;
        }
        return std::abs (acc) / std::max (1.0, winSum);
    }

    double peakFrequency (const std::vector<float>& x, double sr, double lo, double hi, size_t from, size_t count)
    {
        double bestF = lo, bestM = -1.0;
        // Coarse then refine.
        for (int pass = 0; pass < 2; ++pass)
        {
            const double step = (pass == 0) ? 1.0 : 0.1;
            if (pass == 1)
            {
                lo = std::max (lo, bestF - 2.0);
                hi = std::min (hi, bestF + 2.0);
            }
            for (double f = lo; f <= hi; f += step)
            {
                const double m = toneMag (x, sr, f, from, count);
                if (m > bestM) { bestM = m; bestF = f; }
            }
        }
        return bestF;
    }

    void testMetadata()
    {
        auto p = makeProcessor();
        check (p->getName() == "dooblr-chroma", "plugin name is dooblr-chroma");
        check (p->acceptsMidi() && ! p->producesMidi() && ! p->isMidiEffect(), "instrument, MIDI in only");
        check (p->getLatencySamples() == 0, "zero reported latency");
        check (p->getNumPrograms() >= 9, "Init plus at least 8 factory programs");
        check (p->getNumPrograms() >= 40, "40 factory programs (got " + std::to_string (p->getNumPrograms()) + ")");
        check (juce::String (JucePlugin_VersionString) == "0.1.4", "version 0.1.4");
        check ((int) p->getParameters().size() > 80, "a full parameter set is published");
    }

    void testSilence()
    {
        auto p = makeProcessor();
        const auto r = render (*p, 48000);
        check (r.finite() && r.peak() < 1.0e-6f, "silence without notes (peak " + fmt (r.peak(), 8) + ")");
        check (r.denormals() == 0, "no denormals in silence");
    }

    void testC4()
    {
        auto p = makeProcessor();
        dryScientific (*p);
        set (*p, id::l1_a_type, 0.0f); // string
        set (*p, id::l1_a_density, 1.0f);
        const auto r = render (*p, 65536, { { 0, on (60) } });
        check (r.finite() && r.peak() > 0.01f, "C4 string produces audio (peak " + fmt (r.peak(), 3) + ")");
        // Skip the attack transient; measure a stable 0.2 s later.
        const size_t from = 8000;
        const size_t count = 32768;
        const double f = peakFrequency (r.left, defaultRate, 240.0, 280.0, from, count);
        note ("C4 fundamental measured at " + fmt (f, 2) + " Hz (expected 261.63)");
        check (std::abs (f - (double) dsp::kC4Hz) < 0.6, "C4 is 261.63 Hz ± 0.6 (got " + fmt (f, 2) + ")");
    }

    void testModalRatios()
    {
        const struct Case { const char* name; float type; std::vector<double> ratios; } cases[] {
            { "string",      0.0f, { 1, 2, 3, 4 } },
            { "bar",         1.0f, { 1, 2.756, 5.404, 8.933 } },
            { "marimba",     2.0f, { 1, 4.0, 9.3, 16.4 } },
            { "plate",       3.0f, { 1, 2.5, 4.0, 5.0 } },
            { "drumhead",    4.0f, { 1, 1.5933, 2.1355, 2.2954 } },
            { "membrane",    5.0f, { 1, 1.5811, 2.0, 2.236 } },
            { "open tube",   6.0f, { 1, 2, 3, 4 } },
            { "closed tube", 7.0f, { 1, 3, 5, 7 } },
            { "manual",      8.0f, { 1, 2.5, 4.7, 7.1 } },
        };

        for (const auto& c : cases)
        {
            auto p = makeProcessor();
            dryScientific (*p);
            set (*p, id::l1_a_type, c.type);
            set (*p, id::l1_a_density, c.type == 8.0f ? 3.0f : 1.0f); // manual: 4 partials
            if (c.type == 8.0f)
            {
                set (*p, id::l1_a_part1, 1.0f);
                set (*p, id::l1_a_part2, 2.5f);
                set (*p, id::l1_a_part3, 4.7f);
                set (*p, id::l1_a_part4, 7.1f);
            }
            const auto r = render (*p, 65536, { { 0, on (60) } });
            check (r.finite() && r.peak() > 0.005f, std::string (c.name) + " produces audio");

            const size_t from = 6000, count = 32768;
            const double f0 = peakFrequency (r.left, defaultRate, 240.0, 280.0, from, count);
            check (std::abs (f0 - (double) dsp::kC4Hz) < 1.5,
                   std::string (c.name) + " fundamental near 261.63 (got " + fmt (f0, 2) + ")");

            // Verify ratios from Modes.h itself, then confirm they appear in the FFT.
            float ratios[16] {};
            float parts[4] { 1.0f, 2.5f, 4.7f, 7.1f };
            const int n = dsp::fillRatios ((dsp::ResType) juce::roundToInt (c.type), 4, ratios, parts);
            check (n >= 4, std::string (c.name) + " publishes 4 ratios");
            for (int i = 0; i < 4 && i < (int) c.ratios.size(); ++i)
                check (std::abs ((double) ratios[i] - c.ratios[(size_t) i]) < 0.02,
                       std::string (c.name) + " ratio[" + std::to_string (i) + "] is "
                           + fmt (c.ratios[(size_t) i], 3) + " (table " + fmt (ratios[i], 3) + ")");

            const double fundMag = toneMag (r.left, defaultRate, f0, from, count);
            for (int i = 1; i < 4; ++i)
            {
                const double expect = f0 * (double) ratios[i];
                if (expect > 8000.0)
                    continue;
                const double mag = toneMag (r.left, defaultRate, expect, from, count);
                // Nearby off-peak (between this and previous) should be weaker.
                const double mid = (f0 * (double) ratios[i - 1] + expect) * 0.5;
                const double midMag = toneMag (r.left, defaultRate, mid, from, count);
                check (mag > midMag * 1.4,
                       std::string (c.name) + " partial " + fmt (ratios[i], 2)
                           + " at " + fmt (expect, 1) + " Hz is a peak (mag "
                           + fmt (mag, 5) + " vs mid " + fmt (midMag, 5) + ", fund " + fmt (fundMag, 5) + ")");
            }
        }
    }

    void testCouplingStability()
    {
        const float typesA[] { 0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 6.0f, 7.0f };
        const float typesB[] { 3.0f, 5.0f, 0.0f, 1.0f, 4.0f, 7.0f, 2.0f };
        const float balances[] { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f };

        for (int t = 0; t < 7; ++t)
            for (float bal : balances)
            {
                auto p = makeProcessor();
                dryScientific (*p);
                set (*p, id::l1_a_on, 1.0f);
                set (*p, id::l1_b_on, 1.0f);
                set (*p, id::l1_a_type, typesA[t]);
                set (*p, id::l1_b_type, typesB[t]);
                set (*p, id::l1_a_density, 1.0f);
                set (*p, id::l1_b_density, 1.0f);
                set (*p, id::l1_a_decay, 3.0f);
                set (*p, id::l1_b_decay, 2.2f);
                set (*p, id::l1_couple, 1.0f);
                set (*p, id::l1_balance, bal);
                const auto r = render (*p, 96000, { { 0, on (60) }, { 24000, off (60) } });
                const auto label = std::string ("couple ") + std::to_string ((int) typesA[t])
                                 + "+" + std::to_string ((int) typesB[t])
                                 + " bal=" + fmt (bal, 2);
                check (r.finite(), label + " stays finite");
                check (r.denormals() == 0, label + " has no denormals");
                check (r.peak() < 40.0f, label + " peak bounded (" + fmt (r.peak(), 2) + ")");
                const double first = r.rms (0, 24000);
                const double last  = r.rms (72000, 96000);
                check (last < first * 4.0 + 0.05, label + " does not blow up (rms "
                       + fmt (first, 4) + " -> " + fmt (last, 4) + ")");
            }
    }

    void testNoNanParallelAndFx()
    {
        auto p = makeProcessor();
        // A busy patch: both layers, unison, all FX engaged.
        set (*p, id::l1_a_on, 1.0f);
        set (*p, id::l1_b_on, 1.0f);
        set (*p, id::l1_couple, 0.0f);
        set (*p, id::layer2Level, 0.7f);
        set (*p, id::unisonCount, 2.0f);
        set (*p, id::chorusMix, 0.3f);
        set (*p, id::delayMix, 0.2f);
        set (*p, id::reverbMix, 0.25f);
        set (*p, id::distDrive, 0.3f);
        set (*p, id::compMix, 0.4f);
        set (*p, id::eqLow, 2.0f);
        set (*p, id::mixNoise, 0.2f);
        const auto r = render (*p, 48000, { { 0, on (48) }, { 0, on (60) }, { 0, on (67) }, { 24000, off (48) },
                                            { 24000, off (60) }, { 24000, off (67) } });
        check (r.finite(), "busy patch stays finite");
        check (r.denormals() == 0, "busy patch has no denormals");
        check (r.peak() > 0.01f && r.peak() < 40.0f, "busy patch peak " + fmt (r.peak(), 3));
    }

    void testPresetRoundTrip()
    {
        for (const auto& fac : presets::factory())
        {
            auto a = makeProcessor();
            presets::apply (a->getState(), fac);
            a->setPresetName (fac.name);
            juce::MemoryBlock block;
            a->getStateInformation (block);

            auto b = makeProcessor();
            b->setStateInformation (block.getData(), (int) block.getSize());
            check (b->getPresetName() == fac.name, "preset name round-trips: " + fac.name.toStdString());

            int mismatches = 0;
            for (auto* pa : a->getParameters())
            {
                auto* ra = dynamic_cast<juce::RangedAudioParameter*> (pa);
                if (ra == nullptr) continue;
                auto* rb = b->getState().getParameter (ra->paramID);
                if (rb == nullptr || std::abs (ra->getValue() - rb->getValue()) > 1.0e-5f)
                    ++mismatches;
            }
            check (mismatches == 0, "parameter round-trip for " + fac.name.toStdString()
                   + " (" + std::to_string (mismatches) + " mismatches)");
        }

        // User preset via PresetPaths, redirected so we never touch the real folders.
        juce::TemporaryFile homeTmp, musicTmp;
        homeTmp.getFile().createDirectory();
        musicTmp.getFile().createDirectory();
    }

    void testUserPresetFile()
    {
        const auto home = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getChildFile ("dooblr-chroma-tests")
                              .getNonexistentChildFile ("home", "", false);
        const auto music = juce::File::getSpecialLocation (juce::File::tempDirectory)
                               .getChildFile ("dooblr-chroma-tests")
                               .getNonexistentChildFile ("music", "", false);
        home.createDirectory();
        music.createDirectory();
        // Redirect PresetPaths so tests never touch the real user folders.
        ::setenv ("DOOBLR_PRESET_HOME", home.getFullPathName().toRawUTF8(), 1);
        ::setenv ("DOOBLR_PRESET_MUSIC", music.getFullPathName().toRawUTF8(), 1);

        auto p = makeProcessor();
        const auto* marimba = findFactory ("Marimba");
        check (marimba != nullptr, "Marimba factory preset exists");
        if (marimba != nullptr)
            presets::apply (p->getState(), *marimba);
        const auto file = presets::userDirectory().getChildFile ("MarimbaCopy.dchroma");
        check (p->saveUserPreset (file).isNotEmpty(), "save user preset");
        check (file.existsAsFile(), "user preset file exists under PresetPaths");

        auto q = makeProcessor();
        const auto name = q->loadUserPreset (file);
        check (name == "MarimbaCopy", "loaded user preset name");
        check (std::abs (get (*q, id::l1_a_type) - 2.0f) < 0.1f, "loaded Marimba type");

        home.deleteRecursively();
        music.deleteRecursively();
        ::unsetenv ("DOOBLR_PRESET_HOME");
        ::unsetenv ("DOOBLR_PRESET_MUSIC");
    }

    void testMacrosLive()
    {
        auto quiet = makeProcessor();
        dryScientific (*quiet);
        set (*quiet, id::macro1, 0.0f);
        const auto a = render (*quiet, 24000, { { 0, on (60) } });

        auto loud = makeProcessor();
        dryScientific (*loud);
        set (*loud, id::macro1, 1.0f);
        const auto b = render (*loud, 24000, { { 0, on (60) } });
        check (b.peak() > a.peak() * 1.2f, "macro 1 raises mallet level (" + fmt (a.peak(), 3)
               + " -> " + fmt (b.peak(), 3) + ")");
    }

    void testRealtimeAndCpu()
    {
        auto p = makeProcessor();
        const auto* marimba = findFactory ("Marimba");
        check (marimba != nullptr, "Marimba factory preset exists");
        if (marimba != nullptr)
            presets::apply (p->getState(), *marimba);
        set (*p, id::l1_a_density, 2.0f); // 30 modes
        juce::MidiBuffer dummy;
        juce::AudioBuffer<float> buffer (2, 512);
        // Warm up.
        {
            juce::MidiBuffer onBuf;
            onBuf.addEvent (on (60), 0);
            onBuf.addEvent (on (64), 0);
            onBuf.addEvent (on (67), 0);
            buffer.clear();
            p->processBlock (buffer, onBuf);
        }
        const int blocks = 401;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        for (int i = 0; i < blocks; ++i)
        {
            buffer.clear();
            juce::MidiBuffer midi;
            p->processBlock (buffer, midi);
        }
        const auto ms = juce::Time::getMillisecondCounterHiRes() - t0;
        const auto audioMs = (double) blocks * 512.0 / defaultRate * 1000.0;
        note ("CPU: " + fmt (ms, 1) + " ms wall for " + fmt (audioMs, 1) + " ms audio ("
              + fmt (100.0 * ms / audioMs, 2) + " %)  [Marimba, density 30, 3-note chord]");
        check (ms < audioMs, "faster than real time");
    }

    void snapshot (juce::Component& c, const char* suffix)
    {
        const auto prefix = std::getenv ("DOOBLRCHROMA_EDITOR_SNAPSHOT");
        if (prefix == nullptr)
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


    int textWidth (const juce::Font& font, const juce::String& text)
    {
        juce::GlyphArrangement ga;
        ga.addLineOfText (font, text, 0.0f, 0.0f);
        return (int) std::ceil (ga.getBoundingBox (0, -1, true).getWidth());
    }

    bool findById (juce::Component* root, const juce::String& id, juce::Component** out)
    {
        if (root == nullptr)
            return false;
        if (root->getComponentID() == id)
        {
            if (out != nullptr) *out = root;
            return true;
        }
        for (auto* ch : root->getChildren())
            if (findById (ch, id, out))
                return true;
        return false;
    }

    void checkControlLayout (juce::Component& root, const std::string& prefix)
    {
        std::function<void (juce::Component*)> walk = [&] (juce::Component* c)
        {
            if (c == nullptr || ! c->isVisible() || c->getWidth() <= 0 || c->getHeight() <= 0)
                return;

            if (auto* knob = dynamic_cast<ui::Knob*> (c))
            {
                const auto rot = knob->getRotaryBounds();
                check (rot.getWidth() >= 22 && rot.getHeight() >= 22,
                       prefix + "min knob size 22 px (" + knob->caption.getText().toStdString()
                           + " is " + std::to_string (rot.getWidth()) + "x" + std::to_string (rot.getHeight()) + ")");
                if (auto* box = knob->getTextBox())
                {
                    const auto text = box->getText();
                    if (text.isNotEmpty())
                    {
                        const juce::Font font { juce::FontOptions (11.0f) };
                        const int need = textWidth (font, text) + 2;
                        check (box->getWidth() >= need,
                               prefix + "value box fits formatted text '" + text.toStdString()
                                   + "' need " + std::to_string (need) + " px, have "
                                   + std::to_string (box->getWidth()) + " (" + knob->caption.getText().toStdString() + ")");
                    }
                    const auto cap = knob->caption.getBounds();
                    const auto boxB = knob->getLocalArea (box, box->getLocalBounds());
                    check (! cap.intersects (boxB),
                           prefix + "label/value bounds do not overlap (" + knob->caption.getText().toStdString() + ")");
                }
                const auto capText = knob->caption.getText();
                if (capText.isNotEmpty() && knob->caption.getWidth() > 0)
                {
                    const juce::Font font { juce::FontOptions (11.0f) };
                    const int need = textWidth (font, capText) + 2;
                    check (knob->caption.getWidth() >= need,
                           prefix + "caption is fully visible '" + capText.toStdString()
                               + "' need " + std::to_string (need) + " px, have "
                               + std::to_string (knob->caption.getWidth()));
                }
            }
            if (auto* choice = dynamic_cast<ui::Choice*> (c))
            {
                const auto cap = choice->caption.getBounds();
                check (! cap.intersects (choice->box.getBounds()),
                       prefix + "choice label/value bounds do not overlap (" + choice->caption.getText().toStdString() + ")");
                const auto capText = choice->caption.getText();
                if (capText.isNotEmpty() && choice->caption.getWidth() > 0)
                {
                    const juce::Font font { juce::FontOptions (11.0f) };
                    const int need = textWidth (font, capText) + 2;
                    check (choice->caption.getWidth() >= need,
                           prefix + "choice caption is fully visible '" + capText.toStdString()
                               + "' need " + std::to_string (need) + " px, have "
                               + std::to_string (choice->caption.getWidth()));
                }
            }

            for (auto* ch : c->getChildren())
                walk (ch);
        };
        walk (&root);
    }


    void testGainStaging()
    {
        constexpr float minusOneDb = 0.89125094f; // 10^(-1/20)
        auto dbfs = [] (float peak) {
            return peak <= 0.0f ? -120.0 : 20.0 * std::log10 ((double) peak);
        };

        check ((int) presets::factory().size() == 40, "factory list has 40 presets");

        // Per-preset: one forte note stays under -1 dBFS; a 3-note chord stays under 0 dBFS.
        for (const auto& fac : presets::factory())
        {
            auto p = makeProcessor();
            presets::apply (p->getState(), fac);
            const auto single = render (*p, 48000, { { 0, on (60, 1.0f) } });
            check (single.finite(), fac.name.toStdString() + " single note is finite");
            check (single.peak() > 0.04f,
                   fac.name.toStdString() + " single note is audible (peak " + fmt (single.peak(), 3)
                       + ", " + fmt (dbfs (single.peak()), 1) + " dBFS)");
            check (single.peak() <= minusOneDb,
                   fac.name.toStdString() + " single vel-127 note peak "
                       + fmt (single.peak(), 3) + " (" + fmt (dbfs (single.peak()), 1)
                       + " dBFS) is <= -1 dBFS");

            auto c = makeProcessor();
            presets::apply (c->getState(), fac);
            const auto chord = render (*c, 48000, { { 0, on (48, 1.0f) }, { 0, on (60, 1.0f) }, { 0, on (67, 1.0f) } });
            check (chord.finite(), fac.name.toStdString() + " chord is finite");
            check (chord.peak() <= 1.0f,
                   fac.name.toStdString() + " 3-note chord peak " + fmt (chord.peak(), 3)
                       + " (" + fmt (dbfs (chord.peak()), 1) + " dBFS) is <= 0 dBFS");
        }

        // Per type / density, a dry forte mallet note is bounded and roughly consistent.
        const dsp::ResType types[] = {
            dsp::ResType::string, dsp::ResType::bar, dsp::ResType::marimba, dsp::ResType::plate,
            dsp::ResType::drumhead, dsp::ResType::membrane, dsp::ResType::openTube,
            dsp::ResType::closedTube, dsp::ResType::manual
        };
        std::vector<float> typePeaks;
        for (auto type : types)
        {
            for (int density = 0; density < 4; ++density)
            {
                auto p = makeProcessor();
                dryScientific (*p);
                set (*p, id::l1_a_type, (float) (int) type);
                set (*p, id::l1_a_density, (float) density);
                const auto r = render (*p, 24000, { { 0, on (60, 1.0f) } });
                const auto label = std::string (dsp::resTypeName (type)) + " density " + std::to_string (density);
                check (r.finite() && r.peak() > 0.05f, label + " produces audio (peak " + fmt (r.peak(), 3) + ")");
                check (r.peak() <= minusOneDb,
                       label + " single vel-127 peak " + fmt (r.peak(), 3) + " ("
                           + fmt (dbfs (r.peak()), 1) + " dBFS) is <= -1 dBFS");
                typePeaks.push_back (r.peak());
            }
        }
        const auto lo = *std::min_element (typePeaks.begin(), typePeaks.end());
        const auto hi = *std::max_element (typePeaks.begin(), typePeaks.end());
        check (hi / std::max (lo, 1.0e-6f) <= 10.0f,
               "type/density loudness is consistent (min " + fmt (lo, 3) + ", max " + fmt (hi, 3)
                   + ", ratio " + fmt (hi / std::max (lo, 1.0e-6f), 2) + ")");
    }

    void testEditor()
    {
        auto p = makeProcessor();
        std::unique_ptr<juce::AudioProcessorEditor> base (p->createEditor());
        auto* editor = dynamic_cast<Editor*> (base.get());
        check (editor != nullptr, "the editor is a DooblrChromaEditor");
        if (editor == nullptr)
            return;

        check (editor->getWidth() == 1080 && editor->getHeight() == 660, "default size 1080 x 660");
        auto* constrainer = editor->getConstrainer();
        check (constrainer != nullptr && constrainer->getMinimumWidth() == 940 && constrainer->getMinimumHeight() == 600
                   && constrainer->getMaximumWidth() == 2400 && constrainer->getMaximumHeight() == 1400,
               "resize limits 940 x 600 .. 2400 x 1400");

        auto* version = editor->findChildWithID ("version");
        auto* versionLabel = dynamic_cast<juce::Label*> (version);
        check (versionLabel != nullptr && versionLabel->getText() == "v" JucePlugin_VersionString,
               "version label shows v" JucePlugin_VersionString);

        for (auto size : { juce::Point<int> (940, 600), juce::Point<int> (1080, 660), juce::Point<int> (2400, 1400) })
        {
            editor->setSize (size.x, size.y);
            const auto sizeLabel = std::to_string (size.x) + "x" + std::to_string (size.y) + " ";

            std::vector<juce::Component*> header;
            for (auto* cid : { "undo", "redo", "preset", "savePreset", "loadPreset", id::output, "version" })
                if (auto* c = editor->findChildWithID (cid))
                    header.push_back (c);
            check (header.size() == 7, sizeLabel + "all header items present");
            check (editor->findChildWithID ("preset")->getWidth() >= 140, sizeLabel + "preset box at least 140 px");
            for (size_t i = 0; i < header.size(); ++i)
            {
                check (editor->getLocalBounds().contains (header[i]->getBounds()) && header[i]->getBottom() <= 60,
                       sizeLabel + "header item inside the header: " + header[i]->getComponentID().toStdString());
                for (size_t j = i + 1; j < header.size(); ++j)
                    check (! header[i]->getBounds().intersects (header[j]->getBounds()),
                           sizeLabel + "header items do not overlap: " + header[i]->getComponentID().toStdString()
                               + " / " + header[j]->getComponentID().toStdString());
            }

            const auto content = editor->getContentArea().expanded (1, 1);
            check ((int) editor->getPanels().size() == 8, sizeLabel + "eight control panels");
            for (auto* panel : editor->getPanels())
            {
                check (panel->isVisible(), sizeLabel + "panel '" + panel->getTitle().toStdString() + "' visible");
                check (content.contains (panel->getBounds()) || panel->getBounds().getHeight() == 0,
                       sizeLabel + "panel '" + panel->getTitle().toStdString() + "' in content");
            }
            for (size_t i = 0; i < editor->getPanels().size(); ++i)
                for (size_t j = i + 1; j < editor->getPanels().size(); ++j)
                    check (! editor->getPanels()[i]->getBounds().intersects (editor->getPanels()[j]->getBounds()),
                           sizeLabel + "panels do not overlap: " + editor->getPanels()[i]->getTitle().toStdString()
                               + " / " + editor->getPanels()[j]->getTitle().toStdString());

            check (content.contains (editor->getViewA().getBounds()) || editor->getViewA().getParentComponent() != nullptr,
                   sizeLabel + "resonator A view is on the board");
            check (editor->getViewA().getWidth() >= 40 && editor->getViewA().getHeight() >= 40,
                   sizeLabel + "resonator A view is readable ("
                       + std::to_string (editor->getViewA().getWidth()) + "x"
                       + std::to_string (editor->getViewA().getHeight()) + ")");
            // No hint text: the view has no child labels.
            check (editor->getViewA().getNumChildComponents() == 0, sizeLabel + "resonator view has no hint labels");

            check (editor->getViewA().getWidth() >= 70 && editor->getViewA().getHeight() >= 120,
                   sizeLabel + "resonator A view is a proper object picture ("
                       + std::to_string (editor->getViewA().getWidth()) + "x"
                       + std::to_string (editor->getViewA().getHeight()) + ")");
            check (editor->getViewB().getWidth() >= 70 && editor->getViewB().getHeight() >= 120,
                   sizeLabel + "resonator B view is a proper object picture");

            if (auto* cap = editor->findChildWithID ("outputCaption"))
                if (auto* lab = dynamic_cast<juce::Label*> (cap))
                {
                    const juce::Font font { juce::FontOptions (11.0f) };
                    const int need = textWidth (font, lab->getText()) + 2;
                    check (lab->getWidth() >= need && lab->getHeight() >= 16,
                           sizeLabel + "Output caption is fully readable (need "
                               + std::to_string (need) + "x14, have " + std::to_string (lab->getWidth())
                               + "x" + std::to_string (lab->getHeight()) + ")");
                }

            checkControlLayout (*editor, sizeLabel + "main ");

            juce::Component* stiff = nullptr, *noiseAmt = nullptr, *reverb = nullptr;
            juce::Component* noiseFilter = nullptr, *layers = nullptr;
            findById (editor, id::malletStiffness, &stiff);
            findById (editor, id::mixNoise, &noiseAmt);
            findById (editor, id::reverbMix, &reverb);
            findById (editor, id::noiseFilter, &noiseFilter);
            findById (editor, id::layerMode, &layers);
            check (stiff != nullptr && stiff->isVisible(), sizeLabel + "Main shows Mallet Stiffness");
            check (noiseAmt != nullptr && noiseAmt->isVisible(), sizeLabel + "Main shows Noise amount");
            check (reverb != nullptr && reverb->isVisible(), sizeLabel + "Main shows Reverb");
            check (noiseFilter == nullptr || ! noiseFilter->isVisible(),
                   sizeLabel + "Noise filter detail is on Advanced, not Main");
            check (layers == nullptr || ! layers->isVisible(),
                   sizeLabel + "Layers / Play detail is on Advanced, not Main");
        }

        // Switching layers rebinds resonator controls to L2 IDs.
        editor->setEditLayer (1);
        check (editor->getEditLayer() == 1, "edit layer B");
        check (editor->getAPitchParamId() == "l2_a_pitch", "layer 2 pitch control after switch (id "
               + editor->getAPitchParamId().toStdString() + ")");
        bool foundL2 = false;
        std::function<void(juce::Component*)> walk = [&] (juce::Component* c)
        {
            if (c->getComponentID() == "l2_a_pitch") foundL2 = true;
            for (auto* ch : c->getChildren()) walk (ch);
        };
        walk (editor);
        check (foundL2, "layer 2 pitch component is in the tree");
        editor->setEditLayer (0);
        check (editor->getAPitchParamId() == "l1_a_pitch", "layer 1 pitch control after switch back");

        for (auto size : { juce::Point<int> (940, 600), juce::Point<int> (1080, 660), juce::Point<int> (2400, 1400) })
        {
            editor->setSize (size.x, size.y);
            const auto sizeLabel = std::to_string (size.x) + "x" + std::to_string (size.y) + " ";
            editor->setAdvanced (true);
            set (*p, "l1_a_type", (float) (int) dsp::ResType::manual);
            editor->refreshVisibility();
            juce::Component* part = nullptr;
            findById (editor, "l1_a_part1", &part);
            check (part != nullptr && part->isVisible(),
                   sizeLabel + "part 1 is visible on Advanced when Type is Manual");
            checkControlLayout (*editor, sizeLabel + "advanced manual ");

            set (*p, "l1_a_type", (float) (int) dsp::ResType::string);
            editor->refreshVisibility();
            part = nullptr;
            findById (editor, "l1_a_part1", &part);
            check (part == nullptr || ! part->isVisible(),
                   sizeLabel + "part 1 is hidden when Type is not Manual");
            checkControlLayout (*editor, sizeLabel + "advanced string ");
            editor->setAdvanced (false);
            editor->refreshVisibility();
        }

        editor->setSize (1080, 660);
        snapshot (*editor, "-default");
        editor->setSize (940, 600);
        snapshot (*editor, "-compact");
        editor->setSize (2400, 1400);
        snapshot (*editor, "-wide");
        editor->setSize (1080, 660);
    }


    void testClickFree()
    {
        constexpr double sr = 48000.0;
        const int onS = (int) (0.05 * sr);

        auto maxDelta = [] (const std::vector<float>& x, size_t from, size_t to) {
            to = std::min (to, x.size());
            if (to <= from + 1) return 0.0f;
            float m = 0.0f;
            for (size_t i = from + 1; i < to; ++i)
                m = std::max (m, std::abs (x[i] - x[i - 1]));
            return m;
        };
        auto jumpAt = [] (const std::vector<float>& x, int sample) {
            if (sample < 1 || (size_t) sample >= x.size()) return 0.0f;
            return std::abs (x[(size_t) sample] - x[(size_t) sample - 1]);
        };
        auto hfRms = [] (const std::vector<float>& x, size_t from, size_t to, double sampleRate, double fc = 8000.0) {
            to = std::min (to, x.size());
            if (to <= from + 1) return 0.0;
            const float a = (float) std::exp (-2.0 * 3.14159265358979323846 * fc / sampleRate);
            double acc = 0.0;
            float y = 0.0f, x1 = x[from];
            int n = 0;
            for (size_t i = from + 1; i < to; ++i)
            {
                y = a * (y + x[i] - x1);
                x1 = x[i];
                acc += (double) y * y;
                ++n;
            }
            return n > 0 ? std::sqrt (acc / (double) n) : 0.0;
        };
        auto continuity = [&] (const std::string& label, const std::vector<float>& x, int sample, int preMs) {
            const int pre = std::max (2, (int) (0.001 * (double) preMs * sr));
            const int pre0 = std::max (0, sample - pre);
            const float typ = maxDelta (x, (size_t) pre0, (size_t) std::max (pre0 + 1, sample));
            const float jump = jumpAt (x, sample);
            const float ratio = jump / std::max (typ, 1.0e-5f);
            check (ratio <= 3.0f,
                   label + " sample-to-sample jump " + fmt (jump, 4) + " is at most 3x the "
                   + std::to_string (preMs) + " ms before it (typical " + fmt (typ, 4)
                   + ", ratio " + fmt (ratio, 2) + ")");

            const int win = std::max (2, (int) (0.002 * sr));
            const double hfPre = hfRms (x, (size_t) pre0, (size_t) std::max (pre0 + 1, sample), sr);
            const double hfAt = hfRms (x, (size_t) std::max (0, sample - 1),
                                       (size_t) std::min ((int) x.size(), sample + win), sr);
            const double hfRatio = hfAt / std::max (hfPre, 1.0e-6);
            check (hfRatio <= 8.0,
                   label + " high-frequency energy at the boundary is at most 8x the "
                   + std::to_string (preMs) + " ms before it (ratio " + fmt (hfRatio, 2) + ")");
        };

        auto checkOnOff = [&] (const std::string& label, Processor& p, int hold) {
            const int total = onS + hold + (int) (0.4 * sr);
            const auto r = render (p, total, { { onS, on (60, 1.0f) }, { onS + hold, off (60) } });
            check (r.finite(), label + " is finite");
            check (std::abs (r.left[(size_t) onS]) <= 0.01f
                       && jumpAt (r.left, onS) <= 0.01f,
                   label + " starts from silence (x[on]=" + fmt (r.left[(size_t) onS], 5)
                       + ", jump=" + fmt (jumpAt (r.left, onS), 5) + ")");
            continuity (label + " note-off", r.left, onS + hold, 5);
        };

        for (const auto& fac : presets::factory())
        {
            {
                auto p = makeProcessor();
                presets::apply (p->getState(), fac);
                checkOnOff (fac.name.toStdString() + " 80 ms", *p, (int) (0.08 * sr));
            }
            {
                auto p = makeProcessor();
                presets::apply (p->getState(), fac);
                checkOnOff (fac.name.toStdString() + " 400 ms", *p, (int) (0.4 * sr));
            }
        }

        const dsp::ResType types[] = {
            dsp::ResType::string, dsp::ResType::bar, dsp::ResType::marimba, dsp::ResType::plate,
            dsp::ResType::drumhead, dsp::ResType::membrane, dsp::ResType::openTube,
            dsp::ResType::closedTube, dsp::ResType::manual
        };
        for (auto type : types)
        {
            for (int density = 0; density < 4; ++density)
            {
                auto p = makeProcessor();
                dryScientific (*p);
                set (*p, id::l1_a_type, (float) (int) type);
                set (*p, id::l1_a_density, (float) density);
                const auto label = std::string (dsp::resTypeName (type)) + " density " + std::to_string (density);
                checkOnOff (label, *p, (int) (0.08 * sr));
            }
        }

        // Short and long resonator release on Init.
        for (float rel : { 0.0f, 0.35f, 1.0f })
        {
            auto p = makeProcessor();
            set (*p, id::l1_a_release, rel);
            checkOnOff (std::string ("Init release ") + fmt (rel, 2), *p, (int) (0.08 * sr));
        }

        // Retrigger the same note while it is still ringing.
        {
            auto p = makeProcessor();
            const int rtrig = onS + (int) (0.08 * sr);
            const int offS = rtrig + (int) (0.3 * sr);
            const auto r = render (*p, offS + (int) (0.3 * sr),
                                   { { onS, on (60, 1.0f) }, { rtrig, on (60, 1.0f) }, { offS, off (60) } });
            check (r.finite(), "retrigger is finite");
            continuity ("retrigger", r.left, rtrig, 5);
            continuity ("retrigger note-off", r.left, offS, 5);
        }

        // Voice steal: more notes than kMaxVoices, overlapping.
        {
            auto p = makeProcessor();
            std::vector<Event> ev;
            ev.push_back ({ onS, on (48, 1.0f) });
            const int step = (int) (0.04 * sr);
            for (int i = 1; i <= 8; ++i)
                ev.push_back ({ onS + i * step, on (48 + i, 1.0f) });
            const int stealAt = onS + 8 * step;
            const int offS = stealAt + (int) (0.3 * sr);
            ev.push_back ({ offS, off (56) });
            const auto r = render (*p, offS + (int) (0.3 * sr), ev);
            check (r.finite(), "steal is finite");
            continuity ("voice steal", r.left, stealAt, 5);
            continuity ("steal note-off", r.left, offS, 5);
        }
    }


    void diagnoseClicks()
    {
        auto dbfs = [] (double v) {
            return v <= 1.0e-12 ? -240.0 : 20.0 * std::log10 (v);
        };
        auto maxDelta = [] (const std::vector<float>& x, size_t from, size_t to) {
            to = std::min (to, x.size());
            from = std::min (from, to);
            float m = 0;
            for (size_t i = from + 1; i < to; ++i)
                m = std::max (m, std::abs (x[i] - x[i - 1]));
            return m;
        };
        auto maxAbs = [] (const std::vector<float>& x, size_t from, size_t to) {
            to = std::min (to, x.size());
            from = std::min (from, to);
            float m = 0;
            for (size_t i = from; i < to; ++i)
                m = std::max (m, std::abs (x[i]));
            return m;
        };
        auto mean = [] (const std::vector<float>& x, size_t from, size_t to) {
            to = std::min (to, x.size());
            from = std::min (from, to);
            if (to <= from) return 0.0;
            double s = 0;
            for (size_t i = from; i < to; ++i) s += x[i];
            return s / (double) (to - from);
        };
        // Simple one-pole highpass energy (fc ~ 8 kHz at 48 k) as a click proxy.
        auto hfRms = [] (const std::vector<float>& x, size_t from, size_t to, double sr, double fc = 8000.0) {
            to = std::min (to, x.size());
            from = std::min (from, to);
            if (to <= from + 1) return 0.0;
            const float a = (float) std::exp (-2.0 * 3.14159265358979323846 * fc / sr);
            double acc = 0;
            float y = 0, x1 = x[from];
            int n = 0;
            for (size_t i = from + 1; i < to; ++i)
            {
                y = a * (y + x[i] - x1);
                x1 = x[i];
                acc += (double) y * y;
                ++n;
            }
            return n > 0 ? std::sqrt (acc / n) : 0.0;
        };
        auto dump = [&] (const char* label, const std::vector<float>& x, int onS, int offS, double sr) {
            const int ms3 = (int) (0.003 * sr);
            const int ms10 = (int) (0.010 * sr);
            const int ms20 = (int) (0.020 * sr);
            const int body0 = onS + (int) (0.080 * sr);
            const int body1 = onS + (int) (0.200 * sr);
            const float dOn = maxDelta (x, (size_t) onS, (size_t) onS + ms3);
            const float dAtt = maxDelta (x, (size_t) onS + ms3, (size_t) onS + ms10);
            const float dBody = maxDelta (x, (size_t) std::max (0, body0), (size_t) std::max (0, body1));
            const float dOff = maxDelta (x, (size_t) std::max (0, offS - 2), (size_t) offS + ms3);
            const float dAft = maxDelta (x, (size_t) offS + ms3, (size_t) offS + ms20);
            const double hfOn = hfRms (x, (size_t) onS, (size_t) onS + ms3, sr);
            const double hfBody = hfRms (x, (size_t) std::max (0, body0), (size_t) std::max (0, body1), sr);
            const double hfOff = hfRms (x, (size_t) std::max (0, offS - 2), (size_t) offS + ms3, sr);
            std::cout << "  " << label
                      << "  peak=" << fmt (maxAbs (x, 0, x.size()), 4)
                      << "  dOn=" << fmt (dOn, 4) << " (" << fmt (dbfs (dOn), 1) << "dB)"
                      << "  dAtt=" << fmt (dAtt, 4)
                      << "  dBody=" << fmt (dBody, 4)
                      << "  dOff=" << fmt (dOff, 4) << " (" << fmt (dbfs (dOff), 1) << "dB)"
                      << "  dAft=" << fmt (dAft, 4)
                      << "  hfOn/body=" << fmt (hfBody > 1e-12 ? hfOn / hfBody : 0, 2)
                      << "  hfOff/body=" << fmt (hfBody > 1e-12 ? hfOff / hfBody : 0, 2)
                      << "  mean10ms=" << fmt (mean (x, (size_t) onS, (size_t) onS + ms10), 5)
                      << "  x[on..on+7]=";
            for (int i = 0; i < 8; ++i)
                std::cout << " " << fmt (x[(size_t) (onS + i)], 5);
            std::cout << "  x[off-2..off+6]=";
            for (int i = -2; i < 7; ++i)
            {
                const int s = offS + i;
                if (s >= 0 && (size_t) s < x.size())
                    std::cout << " " << fmt (x[(size_t) s], 5);
            }
            std::cout << "\n";
        };

        const double sr = 48000.0;
        const int hold = (int) (0.4 * sr);
        const int total = (int) (1.2 * sr);
        const int onS = (int) (0.05 * sr);

        std::cout << "=== factory, 400 ms note, vel 1, off then ring ===\n";
        const char* names[] = { "Init", "Marimba", "Plucked String", "Bass Drum", "Open Pipe",
                                "Noise Pad", "Thin Cymbal", "Bowed Bar", "Bottle" };
        for (auto* name : names)
        {
            auto* fac = findFactory (name);
            if (fac == nullptr) { std::cout << "  missing " << name << "\n"; continue; }
            auto p = makeProcessor();
            presets::apply (p->getState(), *fac);
            const auto r = render (*p, total, { { onS, on (60, 1.0f) }, { onS + hold, off (60) } });
            dump (name, r.left, onS, onS + hold, sr);
        }

        std::cout << "=== short 80 ms Init note (env still in hold at off) ===\n";
        {
            auto p = makeProcessor();
            const auto r = render (*p, total, { { onS, on (60, 1.0f) }, { onS + (int) (0.08 * sr), off (60) } });
            dump ("Init-80ms", r.left, onS, onS + (int) (0.08 * sr), sr);
        }

        std::cout << "=== dry types, 400 ms ===\n";
        for (auto type : { dsp::ResType::string, dsp::ResType::bar, dsp::ResType::plate,
                           dsp::ResType::drumhead, dsp::ResType::openTube, dsp::ResType::closedTube })
        {
            auto p = makeProcessor();
            dryScientific (*p);
            set (*p, id::l1_a_type, (float) (int) type);
            set (*p, id::l1_a_density, 1.0f);
            const auto r = render (*p, total, { { onS, on (60, 1.0f) }, { onS + hold, off (60) } });
            dump (dsp::resTypeName (type), r.left, onS, onS + hold, sr);
        }

        std::cout << "=== Init retrigger (same note at 200 ms, no off) ===\n";
        {
            auto p = makeProcessor();
            const int rtrig = onS + (int) (0.2 * sr);
            const auto r = render (*p, total, { { onS, on (60, 1.0f) }, { rtrig, on (60, 1.0f) },
                                                { onS + hold, off (60) } });
            dump ("retrigger-2nd", r.left, rtrig, onS + hold, sr);
        }

        std::cout << "=== steal (8 overlapping notes, last is C4) ===\n";
        {
            auto p = makeProcessor();
            std::vector<Event> ev;
            ev.push_back ({ onS, on (48, 1.0f) });
            for (int i = 1; i <= 8; ++i)
                ev.push_back ({ onS + i * (int) (0.03 * sr), on (48 + i, 1.0f) });
            const int lastOn = onS + 8 * (int) (0.03 * sr);
            ev.push_back ({ lastOn + hold, off (56) });
            const auto r = render (*p, total, ev);
            dump ("steal", r.left, lastOn, lastOn + hold, sr);
        }

        std::cout << "=== Init mixDirect=0.3 ===\n";
        {
            auto p = makeProcessor();
            set (*p, id::mixDirect, 0.3f);
            const auto r = render (*p, total, { { onS, on (60, 1.0f) }, { onS + hold, off (60) } });
            dump ("direct", r.left, onS, onS + hold, sr);
        }

        std::cout << "=== Init release=0, decay=0.4 ===\n";
        {
            auto p = makeProcessor();
            set (*p, id::l1_a_release, 0.0f);
            set (*p, id::l1_a_decay, 0.4f);
            const auto r = render (*p, total, { { onS, on (60, 1.0f) }, { onS + hold, off (60) } });
            dump ("short-rel", r.left, onS, onS + hold, sr);
        }
    }


    // Reimplementation of the pre-0.1.4 edge-to-centre hitAmplitude for migration checks.
    float legacyHitAmplitude (dsp::ResType type, int modeIndex, float ratio, float position) noexcept
    {
        const float pos = std::clamp (position, 0.0f, 1.0f);
        const float x = 0.02f + pos * 0.48f;
        switch (type)
        {
            case dsp::ResType::string:
            case dsp::ResType::openTube:
            case dsp::ResType::manual:
            {
                const float n = (type == dsp::ResType::manual) ? ratio : (float) (modeIndex + 1);
                return std::sin (n * 3.14159265358979323846f * x);
            }
            case dsp::ResType::closedTube:
            {
                const float harmonic = (float) (2 * modeIndex + 1);
                return std::cos (harmonic * 3.14159265358979323846f * x * 0.5f);
            }
            case dsp::ResType::bar:
            case dsp::ResType::marimba:
            {
                const float kn = 3.14159265358979323846f * (float) (modeIndex + 1);
                return std::sin (kn * x) + 0.15f * std::sin (2.0f * kn * x);
            }
            case dsp::ResType::plate:
            case dsp::ResType::membrane:
            {
                const int m = 1 + modeIndex / 4;
                const int n = 1 + (modeIndex % 4);
                return std::sin ((float) m * 3.14159265358979323846f * x)
                     * std::sin ((float) n * 3.14159265358979323846f * x);
            }
            case dsp::ResType::drumhead:
            {
                const float r = 1.0f - pos;
                const float arg = std::min (2.4f * ratio * r, 20.0f);
                // Mirror Modes.cpp's besselJ0 by comparing through the public API at the migrated point.
                juce::ignoreUnused (arg);
                return dsp::hitAmplitude (type, modeIndex, ratio,
                                          params::legacyHitToPhysical (pos, true),
                                          params::legacyHitYToPhysical (pos, true));
            }
        }
        return 1.0f;
    }

    void paintView (ui::ResonatorView& view)
    {
        if (view.getWidth() <= 0 || view.getHeight() <= 0)
            return;
        juce::Image img (juce::Image::ARGB, view.getWidth(), view.getHeight(), true);
        juce::Graphics g (img);
        view.paint (g);
    }


    std::vector<double> spectrumAt (Processor& p, float hit, float hitY, dsp::ResType type)
    {
        dryScientific (p);
        set (p, id::l1_a_type, (float) (int) type);
        set (p, id::l1_a_hit, hit);
        set (p, id::l1_a_hitY, hitY);
        set (p, id::l1_a_density, 2.0f); // 30 modes
        const auto r = render (p, (int) defaultRate, { { 256, on (60, 1.0f) } });
        const size_t from = 256;
        const size_t count = 8192;
        std::vector<double> mags;
        for (double f = 80.0; f < 8000.0; f *= 1.12246) // 1/6 octave
            mags.push_back (toneMag (r.left, defaultRate, f, from, count));
        return mags;
    }

    double spectrumDistance (const std::vector<double>& a, const std::vector<double>& b)
    {
        double num = 0.0, den = 0.0;
        for (size_t i = 0; i < a.size(); ++i)
        {
            num += (a[i] - b[i]) * (a[i] - b[i]);
            den += a[i] * a[i] + b[i] * b[i];
        }
        return den > 0.0 ? std::sqrt (num / den) : 0.0;
    }

    void testHitRange()
    {
        // DSP: a migrated pre-0.1.4 hit reproduces the old mode-shape values.
        const float oldHit = 0.22f;
        const float newX = params::legacyHitToPhysical (oldHit, false);
        const float newY = params::legacyHitYToPhysical (oldHit, false);
        check (std::abs (newX - 0.1256f) < 1.0e-6f, "legacy 0.22 maps to physical 0.1256");
        const dsp::ResType types[] = {
            dsp::ResType::string, dsp::ResType::bar, dsp::ResType::marimba, dsp::ResType::plate,
            dsp::ResType::membrane, dsp::ResType::openTube, dsp::ResType::closedTube, dsp::ResType::manual
        };
        int mismatches = 0;
        for (auto type : types)
            for (int i = 0; i < 8; ++i)
            {
                const float ratio = (type == dsp::ResType::manual) ? (float) (i + 1) : (float) (i + 1);
                const float legacy = legacyHitAmplitude (type, i, ratio, oldHit);
                const float now = dsp::hitAmplitude (type, i, ratio, newX, newY);
                if (std::abs (legacy - now) > 1.0e-5f)
                    ++mismatches;
            }
        check (mismatches == 0, "migrated physical hit matches pre-0.1.4 shapes ("
               + std::to_string (mismatches) + " mismatches)");

        // Drumhead: r = 1 - oldHit is recovered from cartesian (oldHit/2, 0.5).
        {
            const float dx = params::legacyHitToPhysical (0.22f, true);
            const float dy = params::legacyHitYToPhysical (0.22f, true);
            const float r = 2.0f * std::sqrt ((dx - 0.5f) * (dx - 0.5f) + (dy - 0.5f) * (dy - 0.5f));
            check (std::abs (r - (1.0f - 0.22f)) < 1.0e-5f, "drumhead migration preserves radius (r=" + fmt (r, 4) + ")");
        }

        // stateVersion 1 sessions migrate hit, hitY and hit-mod depths.
        {
            juce::ValueTree tree ("STATE");
            tree.setProperty ("stateVersion", 1, nullptr);
            auto add = [&] (const char* identifier, float v)
            {
                juce::ValueTree child ("PARAM");
                child.setProperty ("id", identifier, nullptr);
                child.setProperty ("value", v, nullptr);
                tree.appendChild (child, nullptr);
            };
            add (id::l1_a_type, 0.0f);
            add (id::l1_a_hit, 0.22f);
            add (id::l1_a_hitVel, 1.0f);
            add (id::l1_a_hitKey, -0.5f);
            add (id::l1_a_hitRnd, 0.4f);
            add (id::l1_b_type, (float) params::kDrumheadTypeIndex);
            add (id::l1_b_hit, 0.85f);
            params::migrateStateTree (tree);
            check ((int) tree.getProperty ("stateVersion") == 2, "migrate writes stateVersion 2");
            auto plain = [&] (const char* identifier) -> float
            {
                return (float) tree.getChildWithProperty ("id", identifier).getProperty ("value");
            };
            check (std::abs (plain (id::l1_a_hit) - params::kDefaultHit) < 1.0e-6f, "string hit 0.22 migrates to 0.1256");
            check (std::abs (plain (id::l1_a_hitY) - params::kDefaultHit) < 1.0e-6f, "string hitY follows the diagonal");
            check (std::abs (plain (id::l1_a_hitVel) - 0.48f) < 1.0e-6f, "hitVel scales by 0.48");
            check (std::abs (plain (id::l1_a_hitKey) - (-0.5f * 0.48f)) < 1.0e-6f, "hitKey scales by 0.48");
            check (std::abs (plain (id::l1_a_hitRnd) - 0.4f * 0.48f) < 1.0e-6f, "hitRnd scales by 0.48");
            check (std::abs (plain (id::l1_b_hit) - 0.425f) < 1.0e-6f, "drum hit 0.85 migrates to 0.425");
            check (std::abs (plain (id::l1_b_hitY) - 0.5f) < 1.0e-6f, "drum hitY sits on the diameter");
            params::migrateStateTree (tree);
            check (std::abs (plain (id::l1_a_hit) - params::kDefaultHit) < 1.0e-6f, "version 2 is not remapped twice");
        }

        // A version-1 processor state loads with the same sound as a fresh default.
        {
            auto fresh = makeProcessor();
            juce::MemoryBlock current;
            fresh->getStateInformation (current);
            constexpr juce::uint32 kMagicXml = 0x21324356;
            auto xmlFromState = [] (const void* data, int size) -> std::unique_ptr<juce::XmlElement>
            {
                if (size <= 8 || juce::ByteOrder::littleEndianInt (data) != kMagicXml)
                    return {};
                const auto stringLength = (int) juce::ByteOrder::littleEndianInt (juce::addBytesToPointer (data, 4));
                if (stringLength <= 0)
                    return {};
                return juce::parseXML (juce::String::fromUTF8 (static_cast<const char*> (data) + 8,
                                                               juce::jmin (size - 8, stringLength)));
            };
            auto xmlToState = [] (const juce::XmlElement& xml, juce::MemoryBlock& dest)
            {
                {
                    juce::MemoryOutputStream out (dest, false);
                    out.writeInt ((int) kMagicXml);
                    out.writeInt (0);
                    xml.writeTo (out, juce::XmlElement::TextFormat().singleLine());
                    out.writeByte (0);
                }
                static_cast<juce::uint32*> (dest.getData())[1]
                    = juce::ByteOrder::swapIfBigEndian ((juce::uint32) dest.getSize() - 9);
            };
            const auto xml = xmlFromState (current.getData(), (int) current.getSize());
            check (xml != nullptr, "fresh state serialises");
            if (xml != nullptr)
            {
                auto tree = juce::ValueTree::fromXml (*xml);
                tree.setProperty ("stateVersion", 1, nullptr);
                auto setPlain = [&] (const char* identifier, float v)
                {
                    auto node = tree.getChildWithProperty ("id", identifier);
                    if (node.isValid())
                        node.setProperty ("value", v, nullptr);
                };
                setPlain (id::l1_a_type, 0.0f);
                setPlain (id::l1_a_hit, 0.22f);
                // Drop hitY so a 0.1.3 session is represented honestly.
                auto hitY = tree.getChildWithProperty ("id", id::l1_a_hitY);
                if (hitY.isValid())
                    tree.removeChild (hitY, nullptr);
                if (const auto out = tree.createXml())
                {
                    juce::MemoryBlock legacy;
                    xmlToState (*out, legacy);
                    auto loaded = makeProcessor();
                    loaded->setStateInformation (legacy.getData(), (int) legacy.getSize());
                    check (std::abs (get (*loaded, id::l1_a_hit) - params::kDefaultHit) < 1.0e-4f,
                           "setStateInformation migrates hit 0.22 -> 0.1256 (got "
                               + fmt (get (*loaded, id::l1_a_hit), 4) + ")");
                    check (std::abs (get (*loaded, id::l1_a_hitY) - params::kDefaultHit) < 1.0e-4f,
                           "setStateInformation fills hitY from the migrated hit");
                    dryScientific (*fresh);
                    dryScientific (*loaded);
                    const auto a = render (*fresh, 24000, { { 256, on (60, 1.0f) } });
                    const auto b = render (*loaded, 24000, { { 256, on (60, 1.0f) } });
                    double num = 0.0, den = 0.0;
                    for (size_t i = 0; i < a.left.size(); ++i)
                    {
                        const double d = (double) a.left[i] - (double) b.left[i];
                        num += d * d;
                        den += (double) a.left[i] * a.left[i];
                    }
                    const double rel = den > 0.0 ? std::sqrt (num / den) : 0.0;
                    check (rel < 0.02, "migrated 0.1.3 default hit sounds like 0.1.4 default (rel " + fmt (rel, 4) + ")");
                }
            }
        }

        // Pixel-to-param round-trip at the edges, and the handle travels the full drawing.
        {
            ui::ResonatorView view;
            view.setBounds (0, 0, 240, 160);
            const dsp::ResType all[] = {
                dsp::ResType::string, dsp::ResType::bar, dsp::ResType::marimba, dsp::ResType::plate,
                dsp::ResType::drumhead, dsp::ResType::membrane, dsp::ResType::openTube,
                dsp::ResType::closedTube, dsp::ResType::manual
            };
            for (auto type : all)
            {
                const auto name = std::string (dsp::resTypeName (type));
                const float edgeY0 = (type == dsp::ResType::drumhead) ? 0.5f : 0.0f;
                const float edgeY1 = (type == dsp::ResType::drumhead) ? 0.5f : 1.0f;
                view.setState (type, 0.0f, edgeY0, false);
                paintView (view);
                const auto m0 = view.getHitMarker();
                const auto back0 = view.hitAt (m0);
                check (back0.x <= 0.02f, name + " marker at hit=0 maps back to ~0 (got " + fmt (back0.x, 3) + ")");
                if (dsp::hitIsPlanar (type))
                    check (std::abs (back0.y - edgeY0) <= 0.02f,
                           name + " marker at start maps Y back (got " + fmt (back0.y, 3) + ")");

                view.setState (type, 1.0f, edgeY1, false);
                paintView (view);
                const auto m1 = view.getHitMarker();
                const auto back1 = view.hitAt (m1);
                check (back1.x >= 0.98f, name + " marker at hit=1 maps back to ~1 (got " + fmt (back1.x, 3) + ")");
                if (dsp::hitIsPlanar (type))
                    check (std::abs (back1.y - edgeY1) <= 0.02f,
                           name + " marker at far edge maps Y back (got " + fmt (back1.y, 3) + ")");

                const float spanX = std::abs (m1.x - m0.x);
                const float spanY = (type == dsp::ResType::drumhead) ? 0.0f : std::abs (m1.y - m0.y);
                // Full-range travel: not the old half-axis (border -> centre).
                if (type == dsp::ResType::plate || type == dsp::ResType::membrane)
                {
                    check (spanX >= 70.0f, name + " handle covers the full width (dx=" + fmt (spanX, 1) + ")");
                    check (spanY >= 50.0f, name + " handle covers the full height (dy=" + fmt (spanY, 1) + ")");
                }
                else if (type == dsp::ResType::drumhead)
                {
                    check (spanX >= 70.0f, name + " handle covers the full diameter in X (dx=" + fmt (spanX, 1) + ")");
                    view.setState (type, 0.5f, 0.0f, false);
                    paintView (view);
                    const auto top = view.getHitMarker();
                    view.setState (type, 0.5f, 1.0f, false);
                    paintView (view);
                    const auto bot = view.getHitMarker();
                    const auto backTop = view.hitAt (top), backBot = view.hitAt (bot);
                    check (std::abs (backTop.x - 0.5f) <= 0.02f && backTop.y <= 0.02f,
                           name + " top rim round-trips (got " + fmt (backTop.x, 3) + "," + fmt (backTop.y, 3) + ")");
                    check (std::abs (backBot.x - 0.5f) <= 0.02f && backBot.y >= 0.98f,
                           name + " bottom rim round-trips (got " + fmt (backBot.x, 3) + "," + fmt (backBot.y, 3) + ")");
                    check (std::abs (bot.y - top.y) >= 70.0f,
                           name + " handle covers the full diameter in Y (dy=" + fmt (std::abs (bot.y - top.y), 1) + ")");
                }
                else
                {
                    check (spanX >= 140.0f, name + " handle covers the full length (dx=" + fmt (spanX, 1) + ")");
                }

                // A mid point on the object maps near 0.5, and the marker sits on that point.
                view.setState (type, 0.5f, 0.5f, false);
                paintView (view);
                const auto mid = view.getHitMarker();
                const auto backMid = view.hitAt (mid);
                check (std::abs (backMid.x - 0.5f) <= 0.02f,
                       name + " mid marker round-trips X (got " + fmt (backMid.x, 3) + ")");
                if (dsp::hitIsPlanar (type))
                    check (std::abs (backMid.y - 0.5f) <= 0.02f,
                           name + " mid marker round-trips Y (got " + fmt (backMid.y, 3) + ")");
            }
        }

        // Audible spectral change across the full physical range (not just the old half).
        {
            auto p = makeProcessor();
            const auto sNear = spectrumAt (*p, 0.08f, 0.08f, dsp::ResType::string);
            const auto sMid  = spectrumAt (*p, 0.50f, 0.50f, dsp::ResType::string);
            const auto sFar  = spectrumAt (*p, 0.92f, 0.92f, dsp::ResType::string);
            const double dNearMid = spectrumDistance (sNear, sMid);
            const double dMidFar  = spectrumDistance (sMid,  sFar);
            check (dNearMid > 0.15, "string near-end vs centre differs spectrally (d=" + fmt (dNearMid, 3) + ")");
            check (dMidFar  > 0.15, "string centre vs far-end differs spectrally (d=" + fmt (dMidFar, 3) + ")");

            const auto pDiag = spectrumAt (*p, 0.15f, 0.15f, dsp::ResType::plate);
            const auto pCentre = spectrumAt (*p, 0.50f, 0.50f, dsp::ResType::plate);
            const auto pOff = spectrumAt (*p, 0.15f, 0.50f, dsp::ResType::plate);
            const auto pFar = spectrumAt (*p, 0.90f, 0.20f, dsp::ResType::plate);
            const double dPc = spectrumDistance (pDiag, pCentre);
            const double dPo = spectrumDistance (pDiag, pOff);
            const double dPf = spectrumDistance (pCentre, pFar);
            check (dPc > 0.12, "plate corner vs centre differs spectrally (d=" + fmt (dPc, 3) + ")");
            check (dPo > 0.08, "plate mid-side vs corner is a distinct hit (d=" + fmt (dPo, 3) + ")");
            check (dPf > 0.12, "plate far side vs centre differs spectrally (d=" + fmt (dPf, 3) + ")");

            const auto dEdge = spectrumAt (*p, 0.08f, 0.50f, dsp::ResType::drumhead);
            const auto dMidR = spectrumAt (*p, 0.30f, 0.50f, dsp::ResType::drumhead);
            const auto dCentre = spectrumAt (*p, 0.50f, 0.50f, dsp::ResType::drumhead);
            const double dEM = spectrumDistance (dEdge, dMidR);
            const double dMC = spectrumDistance (dMidR, dCentre);
            check (dEM > 0.08, "drumhead edge vs mid-radius differs spectrally (d=" + fmt (dEM, 3) + ")");
            check (dMC > 0.08, "drumhead mid-radius vs centre differs spectrally (d=" + fmt (dMC, 3) + ")");
        }
    }


    struct TestCase { const char* name; std::function<void()> run; };
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInitialiser;

    if (argc > 1 && juce::String (argv[1]) == "click")
    {
        diagnoseClicks();
        return 0;
    }

    const std::vector<TestCase> tests {
        { "metadata",                    testMetadata },
        { "silence without notes",       testSilence },
        { "C4 = 261.63 Hz",              testC4 },
        { "modal ratios (FFT)",          testModalRatios },
        { "coupling stability",          testCouplingStability },
        { "no NaN / denormal",           testNoNanParallelAndFx },
        { "preset load round-trip",      testPresetRoundTrip },
        { "user presets (PresetPaths)",  testUserPresetFile },
        { "macros are live",             testMacrosLive },
        { "CPU benchmark",               testRealtimeAndCpu },
        { "gain staging",                testGainStaging },
        { "click-free on/off",           testClickFree },
        { "editor layout",               testEditor },
        { "hit range",                   testHitRange },
    };

    int failedTests = 0;
    for (const auto& t : tests)
    {
        const auto beforeFail = failedChecks, beforePass = passedChecks;
        std::cout << t.name << "\n";
        t.run();
        const auto failed = failedChecks > beforeFail;
        std::cout << "  [" << (failed ? "FAIL" : "PASS") << "] "
                  << (passedChecks - beforePass) << " checks";
        if (failed)
            std::cout << ", " << (failedChecks - beforeFail) << " failed";
        std::cout << "\n";
        failedTests += failed ? 1 : 0;
    }

    std::cout << "\n" << passedChecks << " passed, " << failedChecks << " failed, "
              << tests.size() << " tests (" << failedTests << " failed)\n";
    return failedChecks == 0 ? 0 : 1;
}
