/*
    dooblr-mellotron console tests: the real processor, sample library loader and editor.

    Every check prints nothing on success; failures print what was expected. Each test ends with
    "[PASS]" or "[FAIL]" and the summary line counts all checks. All audio used here is synthesised
    by the tests (sine "samples" written as WAV files into a temporary library). The optional real
    library smoke test runs only when the copied library is installed, and prints SKIPPED otherwise.
    Set DOOBLRMELLOTRON_EDITOR_SNAPSHOT=/path/prefix to write editor PNGs.
*/

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "Parameters.h"
#include "SampleLibrary.h"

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
    using namespace dooblrmellotron;
    using Processor = DooblrMellotronProcessor;
    using Editor = DooblrMellotronEditor;
    using SlotState = LibraryCache::SlotState;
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

    double midiHz (double note) { return 440.0 * std::pow (2.0, (note - 69.0) / 12.0); }

    // ------------------------------------------------------------------ synthesised library

    juce::File tempRoot()
    {
        // JUCE's temp folder is $TMPDIR/<executable name>; use $TMPDIR itself so library paths shown in the
        // UI do not contain the test executable's name (the UI text scan below checks every string).
        static const juce::File root = juce::File::getSpecialLocation (juce::File::tempDirectory).getParentDirectory()
                                           .getChildFile ("dooblr-mellotron-tests-" + juce::String (juce::Time::currentTimeMillis()));
        return root;
    }

    /** Writes a mono 16-bit sine "sample" at the root's pitch with a 2 ms fade-in. */
    void writeSine (const juce::File& file, double frequency, float amplitude, double seconds, double sampleRate = 44100.0)
    {
        file.getParentDirectory().createDirectory();
        file.deleteFile();
        const int length = (int) (seconds * sampleRate);
        juce::AudioBuffer<float> buffer (1, length);
        for (int n = 0; n < length; ++n)
        {
            const double fade = std::min (1.0, (double) n / (0.002 * sampleRate));
            buffer.setSample (0, n, (float) (amplitude * fade * std::sin (2.0 * juce::MathConstants<double>::pi * frequency * n / sampleRate)));
        }
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream (file.createOutputStream().release());
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (sampleRate).withNumChannels (1).withBitsPerSample (16));
        if (writer == nullptr) { check (false, "could not create a WAV writer for " + file.getFullPathName().toStdString()); return; }
        writer->writeFromAudioSampleBuffer (buffer, 0, length);
    }

    juce::String noteFileName (int midi, int style)
    {
        static const char* sharps[12] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        static const char* flats[12] { "C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B" };
        const int octave = midi / 12 - 1;
        const auto name = juce::String (style == 1 ? flats[midi % 12] : sharps[midi % 12]) + juce::String (octave);
        return style == 2 ? name + "-3.wav" : name + ".wav";
    }

    struct InstSpec { int index; std::vector<int> roots; float amplitude; double seconds; };

    juce::File makeLibrary (const juce::String& name, const std::vector<InstSpec>& specs)
    {
        const auto dir = tempRoot().getChildFile (name);
        dir.deleteRecursively();
        for (const auto& spec : specs)
        {
            const auto folder = dir.getChildFile (catalogue::folderName (spec.index));
            int style = 0;
            for (int root : spec.roots)
                writeSine (folder.getChildFile (noteFileName (root, style++ % 3)), midiHz (root), spec.amplitude, spec.seconds);
        }
        return dir;
    }

    /** The default test library: four instruments with 0.8 / 0.4 / 0.6 / 0.5 amplitude sines.
        Strings A (0) roots A2 A3 A4, String Section (3) the same, Cello (4) A3 and D#8, Choir (9) A3. */
    juce::File standardLibrary()
    {
        static juce::File dir;
        if (dir == juce::File())
            dir = makeLibrary ("standard", { { 0, { 45, 57, 69 }, 0.8f, 2.0 },
                                            { 3, { 45, 57, 69 }, 0.4f, 2.0 },
                                            { 4, { 57, 111 }, 0.6f, 2.0 },
                                            { 9, { 57 }, 0.5f, 1.0 } });
        return dir;
    }

    void setParam (Processor& p, const char* pid, float plain)
    {
        if (auto* param = p.getState().getParameter (pid))
            param->setValueNotifyingHost (param->convertTo0to1 (plain));
    }

    /** Neutral settings for measurements: no velocity, wow or saturation; tone flat; 0 dB. */
    void neutral (Processor& p)
    {
        setParam (p, id::velocity, 0.0f);
        setParam (p, id::wow, 0.0f);
        setParam (p, id::saturation, 0.0f);
        setParam (p, id::tone, 50.0f);
        setParam (p, id::volume, 0.0f);
        setParam (p, id::attack, 1.0f);
        setParam (p, id::release, 10.0f);
    }

    bool waitLoaded (Processor& p, int timeoutMs = 20000) { return p.getLibrary().waitUntilIdle (timeoutMs); }

    struct Event { int sample; juce::MidiMessage message; };

    /** Renders `numSamples` from channel 0 in `block`-sized blocks, delivering the events at their sample. */
    std::vector<float> render (Processor& p, int numSamples, std::vector<Event> events = {}, int block = 512,
                               std::function<void (int)> beforeBlock = {})
    {
        std::vector<float> out ((size_t) numSamples, 0.0f);
        juce::AudioBuffer<float> buffer (2, block);
        juce::MidiBuffer midi;
        for (int start = 0; start < numSamples; start += block)
        {
            const int n = std::min (block, numSamples - start);
            if (beforeBlock) beforeBlock (start);
            midi.clear();
            for (const auto& e : events)
                if (e.sample >= start && e.sample < start + n)
                    midi.addEvent (e.message, e.sample - start);
            juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, n);
            p.processBlock (view, midi);
            std::memcpy (out.data() + start, view.getReadPointer (0), sizeof (float) * (size_t) n);
        }
        return out;
    }

    Event on (int sample, int noteNumber, juce::uint8 velocity = 100) { return { sample, juce::MidiMessage::noteOn (1, noteNumber, velocity) }; }
    Event off (int sample, int noteNumber) { return { sample, juce::MidiMessage::noteOff (1, noteNumber) }; }

    double maxStep (const std::vector<float>& x, int from = 1, int to = -1)
    {
        if (to < 0) to = (int) x.size();
        double m = 0.0;
        for (int n = std::max (1, from); n < to; ++n)
            m = std::max (m, (double) std::abs (x[(size_t) n] - x[(size_t) n - 1]));
        return m;
    }

    double peak (const std::vector<float>& x, int from = 0, int to = -1)
    {
        if (to < 0) to = (int) x.size();
        double m = 0.0;
        for (int n = from; n < to; ++n)
            m = std::max (m, (double) std::abs (x[(size_t) n]));
        return m;
    }

    /** Frequency from interpolated positive-going zero crossings over [from, to). */
    double frequency (const std::vector<float>& x, double sampleRate, int from, int to)
    {
        double first = -1.0, last = -1.0;
        int count = 0;
        for (int n = from + 1; n < to; ++n)
        {
            const float a = x[(size_t) n - 1], b = x[(size_t) n];
            if (a < 0.0f && b >= 0.0f)
            {
                const double t = (double) (n - 1) + (double) a / (double) (a - b);
                if (first < 0.0) first = t;
                last = t;
                ++count;
            }
        }
        return count > 1 ? (count - 1) * sampleRate / (last - first) : 0.0;
    }

    double cents (double measured, double expected) { return 1200.0 * std::log2 (measured / expected); }

    /** Runs a button's click handler synchronously (triggerClick() posts it to the message loop). */
    void click (juce::Component* c)
    {
        auto* b = dynamic_cast<juce::Button*> (c);
        check (b != nullptr && b->onClick != nullptr, "button exists and has a handler");
        if (b != nullptr && b->onClick)
            b->onClick();
    }

    // ------------------------------------------------------------------ tests

    void testNoteNames()
    {
        const std::pair<const char*, int> cases[] {
            { "A#2-1", 46 }, { "Bb2", 46 }, { "G2", 43 }, { "F5", 77 }, { "C#5-3", 73 }, { "c4", 60 }, { "A4", 69 },
            { "G#2", 44 }, { "B4", 71 }, { "Eb3 2", 51 }, { "C-1", 0 }, { "G9", 127 }, { "A2_take", 45 },
        };
        for (const auto& [text, expected] : cases)
            check (parseNoteName (text) == expected, std::string ("parseNoteName(\"") + text + "\") == " + std::to_string (expected)
                                                         + " (got " + std::to_string (parseNoteName (text)) + ")");
        for (const char* bad : { "", "readme", "H2", "A", "A#", "A12", "Strings", "x4", "A2x", ".DS_Store", "G#9" })
            check (parseNoteName (bad) == -1, std::string ("parseNoteName(\"") + bad + "\") rejects it");
    }

    void testCatalogueAndPaths()
    {
        const auto names = catalogue::displayNames();
        check (names.size() == catalogue::numInstruments && names.size() == 10, "10 instruments");
        juce::StringArray unique (names);
        unique.removeDuplicates (true);
        check (unique.size() == names.size(), "instrument names are unique");
        for (const auto& n : names)
            for (const char* banned : { "Mellotron", "mellotron", "Sonic", "Bloom", "M300", "MK2", "Taiji" })
                check (! n.contains (banned), "display name '" + n.toStdString() + "' has no product / brand word '" + banned + "'");

        Processor p (standardLibrary());
        auto* choice = dynamic_cast<juce::AudioParameterChoice*> (p.getState().getParameter (id::instrument));
        check (choice != nullptr && choice->choices == names, "instrument parameter lists the catalogue in order");
        check (choice != nullptr && choice->isAutomatable(), "instrument parameter is automatable");
        check (choice != nullptr && choice->getIndex() == catalogue::defaultIndex, "default instrument is String Section");
        check (std::string (catalogue::displayName (catalogue::defaultIndex)) == "String Section", "default index names String Section");

        const auto paths = librarypaths::searchOrder();
        juce::StringArray texts;
        for (const auto& f : paths)
            texts.add (f.getFullPathName());
        note ("search order: " + texts.joinIntoString (" | ").toStdString());
        for (const auto& t : texts)
            check (! t.containsIgnoreCase ("Downloads"), "search path does not use Downloads: " + t.toStdString());
        const int sys = texts.indexOf ("/Library/Audio/Plug-Ins/VST3/dooblr-mellotron Samples");
        const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
        const int user = texts.indexOf (home.getChildFile ("Library/Audio/Plug-Ins/VST3/dooblr-mellotron Samples").getFullPathName());
        const int support = texts.indexOf (home.getChildFile ("Library/Application Support/dooblr/mellotron/Samples").getFullPathName());
        check (sys >= 0 && user > sys && support > user && support == texts.size() - 1,
               "order: (bundle sibling,) /Library VST3 sibling folder, ~/Library VST3, then Application Support last");
        check (librarypaths::bundleParentDirectory() == juce::File(), "the test executable is not inside a .vst3 bundle (no sibling path)");
    }

    void testLoaderAndKeyMap()
    {
        const auto dir = makeLibrary ("keymap", { { 0, { 43, 45, 47 }, 0.5f, 0.5 } });
        // A duplicate root and files that are not notes are skipped.
        writeSine (dir.getChildFile ("M300A/A2-2.wav"), midiHz (45), 0.5f, 0.2);
        writeSine (dir.getChildFile ("M300A/notes.wav"), 440.0, 0.5f, 0.1);
        dir.getChildFile ("M300A/readme.txt").replaceWithText ("not audio");

        juce::String error;
        auto inst = loadInstrumentFolder (dir.getChildFile ("M300A"), 0, error);
        check (inst != nullptr, "loads the folder (" + error.toStdString() + ")");
        if (inst == nullptr) return;
        check (inst->zones.size() == 3, "3 zones (got " + std::to_string (inst->zones.size()) + ")");
        check (inst->skippedFiles == 2, "duplicate A2 and 'notes.wav' skipped (got " + std::to_string (inst->skippedFiles) + ")");
        check (inst->lowRoot == 43 && inst->highRoot == 47, "roots G2..B2");
        check (inst->zones[0].sampleRate == 44100.0 && std::abs (inst->zones[0].seconds() - 0.5) < 0.001, "zone keeps sample rate and length");
        // Duplicates: the first file in name order wins ("A2-2.wav", 0.2 s, sorts before "A2.wav").
        check (inst->bytes == (2u * 22050u + 8820u) * 2u, "16-bit storage, first duplicate in name order kept: " + std::to_string (inst->bytes) + " bytes");
        const auto rootOf = [&] (int key) { const int z = inst->zoneForKey (key); return z < 0 ? -1 : inst->zones[(size_t) z].root; };
        check (rootOf (43) == 43 && rootOf (45) == 45 && rootOf (47) == 47, "sampled keys use their own sample");
        check (rootOf (44) == 45, "a key between two samples takes the one above (repitch down)");
        check (rootOf (46) == 47, "A#2 -> B2");
        check (rootOf (42) == 43 && rootOf (31) == 43, "a key below uses the lowest sample, 12 semitones of extension");
        check (rootOf (30) == -1, "beyond 12 semitones below: not playable");
        check (rootOf (59) == 47 && rootOf (60) == -1, "12 semitones above the highest sample, no further");
        check (inst->zones[0].data[0] == 0, "PCM decoded (first sample of the fade-in is 0)");

        juce::String error2;
        check (loadInstrumentFolder (dir.getChildFile ("nope"), 1, error2) == nullptr && error2.contains ("not found"), "missing folder reports an error");
        const auto empty = dir.getChildFile ("Empty");
        empty.createDirectory();
        check (loadInstrumentFolder (empty, 1, error2) == nullptr && error2.contains ("no note samples"), "folder without note samples reports an error");
    }

    void testRepitch()
    {
        for (double sr : { 44100.0, 48000.0, 96000.0 })
        {
            Processor p (standardLibrary());
            check (waitLoaded (p), "library loads");
            neutral (p);
            setParam (p, id::instrument, 3.0f);
            p.prepareToPlay (sr, 512);
            const int len = (int) (sr * 0.9);
            for (const auto& [key, label] : std::vector<std::pair<int, const char*>> { { 57, "sampled A3" }, { 60, "C4 (A3 +3)" }, { 50, "D3 (A2 +5)" },
                                                                                       { 52, "E3 (A3 -5)" }, { 80, "G#5 (A4 +11)" } })
            {
                auto x = render (p, len, { on (0, key, 100), off (len - 1, key) });
                const double f = frequency (x, sr, (int) (0.1 * sr), (int) (0.8 * sr));
                const double c = cents (f, midiHz (key));
                check (std::abs (c) < 0.5, std::string (label) + " at " + fmt (sr, 0) + " Hz plays " + fmt (midiHz (key), 2) + " Hz within 0.5 cent (got "
                                               + fmt (f, 3) + " Hz, " + fmt (c, 3) + " ct)");
                render (p, (int) (0.05 * sr));
            }
        }

        Processor p (standardLibrary());
        waitLoaded (p);
        neutral (p);
        setParam (p, id::instrument, 3.0f);
        p.prepareToPlay (48000.0, 512);
        // Pitch bend +full with a 2 semitone range; then the octave switch and fine tune.
        auto x = render (p, 48000, { on (0, 57), { 0, juce::MidiMessage::pitchWheel (1, 16383) } });
        double f = frequency (x, 48000.0, 9600, 43000);
        check (std::abs (cents (f, midiHz (59)) ) < 1.0, "bend +2 st: A3 -> B3 within 1 cent (got " + fmt (cents (f, midiHz (57)), 2) + " ct above A3)");
        render (p, 4800, { off (0, 57), { 0, juce::MidiMessage::pitchWheel (1, 8192) } });
        setParam (p, id::bendRange, 12.0f);
        x = render (p, 48000, { on (0, 57), { 0, juce::MidiMessage::pitchWheel (1, 0) } });
        f = frequency (x, 48000.0, 9600, 43000);
        check (std::abs (cents (f, midiHz (45))) < 1.0, "bend -full with a 12 st range: A3 -> A2 (got " + fmt (cents (f, midiHz (57)), 2) + " ct)");
        render (p, 4800, { off (0, 57), { 0, juce::MidiMessage::pitchWheel (1, 8192) } });

        setParam (p, id::octave, 3.0f); // +1 octave
        x = render (p, 48000, { on (0, 57) });
        f = frequency (x, 48000.0, 9600, 43000);
        check (std::abs (cents (f, midiHz (69))) < 0.5, "Octave +1: key A3 plays the A4 sample (got " + fmt (f, 2) + " Hz)");
        render (p, 4800, { off (0, 57) });
        setParam (p, id::octave, 2.0f);
        setParam (p, id::fine, 25.0f);
        x = render (p, 48000, { on (0, 57) });
        f = frequency (x, 48000.0, 9600, 43000);
        check (std::abs (cents (f, midiHz (57)) - 25.0) < 0.5, "Fine +25 ct (got " + fmt (cents (f, midiHz (57)), 2) + " ct)");
        render (p, 4800, { off (0, 57) });
        setParam (p, id::fine, 0.0f);

        // Wow & flutter: steady at 0, measurably wobbling (but within +-20 cents) at 100 %.
        for (float wow : { 0.0f, 100.0f })
        {
            setParam (p, id::wow, wow);
            x = render (p, 96000, { on (0, 57) });
            double lo = 1.0e9, hi = -1.0e9;
            for (int w = 0; w < 15; ++w)
            {
                const int a = 4800 + w * 4800;
                const double c = cents (frequency (x, 48000.0, a, a + 4800), midiHz (57));
                lo = std::min (lo, c);
                hi = std::max (hi, c);
            }
            if (wow == 0.0f)
                check (hi - lo < 0.2, "Wow 0 %: pitch steady (spread " + fmt (hi - lo, 3) + " ct)");
            else
                check (hi - lo > 3.0 && hi < 20.0 && lo > -20.0, "Wow 100 %: pitch wobbles 3..40 ct and stays within +-20 ct (" + fmt (lo, 2) + " .. " + fmt (hi, 2) + " ct)");
            render (p, 4800, { off (0, 57) });
        }
    }

    void testTone()
    {
        Processor p (standardLibrary());
        waitLoaded (p);
        neutral (p);
        setParam (p, id::instrument, 4.0f); // Cello: roots A3 (220 Hz) and D#8 (4978 Hz)
        p.prepareToPlay (48000.0, 512);
        const auto level = [&] (int key, float tone)
        {
            setParam (p, id::tone, tone);
            render (p, 9600); // let the tone smoother settle
            auto x = render (p, 24000, { on (0, key) });
            render (p, 4800, { off (0, key) });
            return peak (x, 12000, 24000);
        };
        const double flatLow = level (57, 50.0f), flatHigh = level (111, 50.0f);
        check (std::abs (juce::Decibels::gainToDecibels (flatLow / (0.6 * Processor::voiceGain))) < 0.1, "Tone centre: 220 Hz level unchanged (" + fmt (flatLow, 4) + ")");
        check (std::abs (juce::Decibels::gainToDecibels (flatHigh / (0.6 * Processor::voiceGain))) < 0.5, "Tone centre: 5 kHz within 0.5 dB");
        const double darkHigh = level (111, 0.0f), darkLow = level (57, 0.0f);
        check (juce::Decibels::gainToDecibels (darkHigh / flatHigh) < -12.0, "Tone 0: 5 kHz down > 12 dB (" + fmt (juce::Decibels::gainToDecibels (darkHigh / flatHigh), 1) + " dB)");
        check (std::abs (juce::Decibels::gainToDecibels (darkLow / flatLow)) < 1.0, "Tone 0: 220 Hz within 1 dB");
        const double brightHigh = level (111, 100.0f);
        check (juce::Decibels::gainToDecibels (brightHigh / flatHigh) > 6.0, "Tone 100: 5 kHz up > 6 dB (" + fmt (juce::Decibels::gainToDecibels (brightHigh / flatHigh), 1) + " dB)");
    }

    void testClickFreeNotes()
    {
        Processor p (standardLibrary());
        waitLoaded (p);
        neutral (p);
        setParam (p, id::instrument, 3.0f);
        p.prepareToPlay (48000.0, 512);
        const double amp = 0.4 * Processor::voiceGain;
        const double bound = 2.0 * juce::MathConstants<double>::pi * midiHz (69) * amp / 48000.0 * 1.15;

        // The detector must see a hard cut: a sine that stops dead fails the bound.
        std::vector<float> cut (4800);
        for (int n = 0; n < 2400; ++n)
            cut[(size_t) n] = (float) (amp * std::sin (2.0 * juce::MathConstants<double>::pi * midiHz (69) * n / 48000.0 + 1.0));
        check (maxStep (cut) > bound * 3.0, "sanity: the step detector flags a hard cut (" + fmt (maxStep (cut), 4) + " vs bound " + fmt (bound, 4) + ")");

        // Minimum attack (1 ms) and release (10 ms), note off mid-cycle, at several offsets inside a block.
        for (int offset : { 0, 17, 311 })
        {
            auto x = render (p, 24000, { on (offset, 69), off (offset + 12007, 69) });
            check (maxStep (x) <= bound, "A4 on/off at offset " + std::to_string (offset) + ": no step above " + fmt (bound, 4) + " (max " + fmt (maxStep (x), 4) + ")");
            check (peak (x, 20000) == 0.0, "voice finished after the release");
        }
        check (p.getUsedVoiceCount() == 0, "no voices left");

        // Retrigger the same key while it sounds: the old playback fades (8 ms), the new one starts.
        auto x = render (p, 24000, { on (0, 69), on (9000, 69), off (20000, 69) });
        check (maxStep (x) <= 2.0 * bound, "retrigger: no step above two voices' bound (max " + fmt (maxStep (x), 4) + ")");

        // Tape end: hold Choir's 1.0 s sample for 1.5 s: it ends with a fade, no click, and the voice frees.
        setParam (p, id::instrument, 9.0f);
        render (p, 512);
        const double choirBound = 2.0 * juce::MathConstants<double>::pi * midiHz (57) * 0.5 * Processor::voiceGain / 48000.0 * 1.15;
        x = render (p, 72000, { on (0, 57) });
        check (maxStep (x) <= choirBound, "tape end of a held note: no click (max " + fmt (maxStep (x), 5) + ", bound " + fmt (choirBound, 5) + ")");
        check (peak (x, 49000) == 0.0, "held note stops when its tape runs out (1.0 s sample, nothing after 1.02 s)");
        check (p.getUsedVoiceCount() == 0, "voice freed at the end of the tape while the key is still held");
        render (p, 512, { off (0, 57) });

        // Sustain pedal holds released notes until it lifts.
        setParam (p, id::instrument, 3.0f);
        render (p, 512);
        x = render (p, 24000, { { 0, juce::MidiMessage::controllerEvent (1, 64, 127) }, on (10, 57), off (4800, 57),
                                 { 14400, juce::MidiMessage::controllerEvent (1, 64, 0) } });
        check (peak (x, 9600, 14000) > 0.05, "sustain pedal keeps the note after its note-off");
        check (peak (x, 16000) == 0.0, "pedal up releases it");
    }

    void testInstrumentSwitch()
    {
        Processor p (standardLibrary());
        waitLoaded (p);
        neutral (p);
        setParam (p, id::instrument, 0.0f); // Strings A, amplitude 0.8
        p.prepareToPlay (48000.0, 512);
        render (p, 512);
        check (p.getPlayingInstrument() == 0, "Strings A playing");

        const double ampA = 0.8 * Processor::voiceGain, ampB = 0.4 * Processor::voiceGain;
        const double boundA = 2.0 * juce::MathConstants<double>::pi * midiHz (57) * ampA / 48000.0;

        // Keep (default): hold A3 on Strings A, switch to String Section mid-note (block 20), then play E4.
        auto x = render (p, 48000, { on (0, 57), on (28800, 64) }, 512, [&] (int start) { if (start == 512 * 20) setParam (p, id::instrument, 3.0f); });
        check (p.getPlayingInstrument() == 3, "String Section is now the playing instrument");
        const double before = peak (x, 4800, 10240), after = peak (x, 10752, 28000);
        check (std::abs (after / before - 1.0) < 0.01, "Keep: the held note keeps Strings A's level through the switch (" + fmt (before, 4) + " -> " + fmt (after, 4) + ")");
        check (std::abs (before / ampA - 1.0) < 0.02, "held note at Strings A level");
        const double boundAB = 2.0 * juce::MathConstants<double>::pi * (midiHz (57) * ampA + midiHz (64) * ampB) / 48000.0 * 1.1;
        check (maxStep (x) <= boundAB, "Keep: no step at the switch or the new note (max " + fmt (maxStep (x), 4) + ", bound " + fmt (boundAB, 4) + ")");
        x = render (p, 24000, { off (0, 57) });
        const double newNote = peak (x, 4800, 20000);
        check (std::abs (newNote / ampB - 1.0) < 0.03, "Keep: the note played after the switch uses String Section (" + fmt (newNote, 4) + ", expected " + fmt (ampB, 4) + ")");
        render (p, 24000, { off (0, 64) });
        check (p.getUsedVoiceCount() == 0, "all voices done");

        // Crossfade: the held note moves to the new instrument at the same tape position, without a step.
        setParam (p, id::switchMode, 1.0f);
        setParam (p, id::instrument, 0.0f);
        render (p, 512);
        x = render (p, 48000, { on (0, 57) }, 512, [&] (int start) { if (start == 512 * 30) setParam (p, id::instrument, 3.0f); });
        const double xBefore = peak (x, 4800, 15360), xAfter = peak (x, 20000, 47000);
        check (std::abs (xBefore / ampA - 1.0) < 0.02, "Crossfade: before the switch at Strings A level");
        check (std::abs (xAfter / ampB - 1.0) < 0.02, "Crossfade: after 40 ms the held note is at String Section level (" + fmt (xAfter, 4) + ")");
        check (maxStep (x) <= boundA * 1.25, "Crossfade: no step during the 40 ms crossfade (max " + fmt (maxStep (x), 4) + ", bound " + fmt (boundA * 1.25, 4) + ")");
        check (p.getActiveVoiceCount() == 1 && p.getUsedVoiceCount() == 1, "one voice left after the crossfade");
        x = render (p, 24000, { off (0, 57) });
        check (peak (x, 2000) == 0.0, "note-off releases the crossfaded voice");
        setParam (p, id::switchMode, 0.0f);

        // An instrument whose samples are missing: new notes keep using the previous one.
        setParam (p, id::instrument, 5.0f); // Flute: not in the test library
        render (p, 512);
        check (p.getLibrary().state (5) == SlotState::missing, "Flute is reported missing");
        check (p.getPlayingInstrument() == 3, "String Section keeps playing while Flute is missing");
        const int dropped = p.getDroppedNoteCount();
        x = render (p, 9600, { on (0, 57), off (4800, 57) });
        check (peak (x) > 0.05 && p.getDroppedNoteCount() == dropped, "notes still sound on the previous instrument");
    }

    void testPolyphonyAndStealing()
    {
        // 35 keys, then a 36th: the oldest is stolen with a short fade. Volume -20 dB keeps the sum of
        // 35 voices below the output safety knee, so the two renders differ only by the steal.
        const auto prepare = [] (Processor& proc)
        {
            waitLoaded (proc);
            neutral (proc);
            setParam (proc, id::volume, -20.0f);
            setParam (proc, id::instrument, 3.0f);
            proc.prepareToPlay (48000.0, 512);
        };
        Processor p (standardLibrary());
        prepare (p);
        std::vector<Event> events;
        for (int k = 0; k < 35; ++k)
            events.push_back (on (k * 10, 40 + k));
        auto a = events;
        a.push_back (on (12000, 76));
        auto withSteal = render (p, 18000, a);
        check (p.getActiveVoiceCount() == Processor::maxPolyphony, "35 voices sound (got " + std::to_string (p.getActiveVoiceCount()) + ")");
        check (peak (withSteal) < 0.85, "below the safety knee (peak " + fmt (peak (withSteal), 3) + ")");
        render (p, 48000, { { 0, juce::MidiMessage::allNotesOff (1) } });
        check (p.getUsedVoiceCount() == 0, "all notes off releases everything");

        Processor q (standardLibrary());
        prepare (q);
        auto noSteal = render (q, 18000, events);
        // Difference = the new voice minus the fading part of the stolen one: both must ramp.
        std::vector<float> diff (withSteal.size());
        for (size_t n = 0; n < diff.size(); ++n)
            diff[n] = withSteal[n] - noSteal[n];
        check (peak (diff, 0, 12000) == 0.0, "identical before the steal");
        // Largest per-sample change of: the new voice (sine slope + 1 ms attack ramp) plus the stolen voice
        // (sine slope + 6 ms fade). A hard cut would add a step of up to the voice's whole amplitude.
        const double amp = 0.4 * Processor::voiceGain * juce::Decibels::decibelsToGain (-20.0);
        const double w = 2.0 * juce::MathConstants<double>::pi / 48000.0;
        const double bound = amp * (w * midiHz (76) + 1.0 / 48.0 + w * midiHz (40) + juce::MathConstants<double>::halfPi / (Processor::stealFadeMs * 48.0)) * 1.1;
        check (maxStep (diff) <= bound, "steal: the stolen voice fades and the new one ramps in (max step " + fmt (maxStep (diff), 5) + ", bound " + fmt (bound, 5) + ")");
        check (bound < 0.3 * amp, "sanity: the bound is far below a hard cut (" + fmt (bound, 5) + " vs amplitude " + fmt (amp, 5) + ")");
        check (peak (diff, 12000 + 600) > 0.5 * amp, "the stolen voice really stopped (difference carries it)");

        // 60 note-ons in a burst never exceed 35 sounding voices or the 48-slot pool.
        Processor r (standardLibrary());
        waitLoaded (r);
        neutral (r);
        setParam (r, id::instrument, 3.0f);
        r.prepareToPlay (48000.0, 512);
        std::vector<Event> burst;
        for (int k = 0; k < 60; ++k)
            burst.push_back (on (k, 33 + (k % 50)));
        int maxActive = 0, maxUsed = 0;
        render (r, 9600, burst, 64, [&] (int) { maxActive = std::max (maxActive, r.getActiveVoiceCount()); maxUsed = std::max (maxUsed, r.getUsedVoiceCount()); });
        check (maxActive <= Processor::maxPolyphony && maxUsed <= Processor::voicePoolSize, "burst: <= 35 sounding, <= 48 slots (" + std::to_string (maxActive) + ", " + std::to_string (maxUsed) + ")");

        // Output safety: 35 loud notes at +6 dB never exceed 0 dBFS.
        setParam (r, id::volume, 6.0f);
        std::vector<Event> loud;
        for (int k = 0; k < 35; ++k)
            loud.push_back (on (k, 40 + k, 127));
        auto x = render (r, 24000, loud);
        bool finite = std::all_of (x.begin(), x.end(), [] (float v) { return std::isfinite (v); });
        check (finite && peak (x) <= 1.0, "35 notes at +6 dB: finite and <= 0 dBFS (peak " + fmt (peak (x), 3) + ")");
    }

    void testRealtimeSafety()
    {
        const auto dir = makeLibrary ("realtime", { { 0, { 45, 57, 69 }, 0.8f, 2.0 }, { 3, { 45, 57, 69 }, 0.4f, 2.0 } });
        Processor p (dir);
        check (waitLoaded (p), "loads");
        neutral (p);
        setParam (p, id::wow, 50.0f);
        setParam (p, id::saturation, 40.0f);
        setParam (p, id::switchMode, 1.0f);
        setParam (p, id::instrument, 0.0f);
        p.prepareToPlay (48000.0, 512);
        render (p, 2048);

        clearFileReadThreads();
        std::vector<Event> events;
        for (int k = 0; k < 40; ++k)
            events.push_back (on (k * 37, 40 + k));
        events.push_back ({ 3000, juce::MidiMessage::pitchWheel (1, 12000) });
        events.push_back ({ 3100, juce::MidiMessage::controllerEvent (1, 64, 127) });
        for (int k = 0; k < 40; k += 2)
            events.push_back (off (6000 + k, 40 + k));
        events.push_back ({ 9000, juce::MidiMessage::controllerEvent (1, 64, 0) });
        events.push_back ({ 12000, juce::MidiMessage::allNotesOff (1) });
        events.push_back ({ 14000, juce::MidiMessage::allSoundOff (1) });

        // Instrument change (crossfade mode) applied between blocks; parameters set outside the counted region.
        std::vector<float> out (24000);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        int allocations = 0;
        for (int start = 0; start < 24000; start += 512)
        {
            if (start == 512 * 8) setParam (p, id::instrument, 3.0f);
            if (start == 512 * 16) setParam (p, id::instrument, 0.0f);
            midi.clear();
            for (const auto& e : events)
                if (e.sample >= start && e.sample < start + 512)
                    midi.addEvent (e.message, e.sample - start);
            allocationCount = 0;
            countAllocations = true;
            p.processBlock (buffer, midi);
            countAllocations = false;
            allocations += allocationCount.load();
            std::memcpy (out.data() + start, buffer.getReadPointer (0), sizeof (float) * (size_t) std::min (512, 24000 - start));
        }
        check (allocations == 0, "no heap allocation in processBlock (notes, stealing, bend, pedal, crossfade switch, all notes off): " + std::to_string (allocations));
        check (fileReadThreads().empty(), "no sample file opened while playing (everything was already in memory)");

        // Move the library away: playback of loaded instruments is unchanged (samples are in memory).
        Processor q (dir);
        neutral (q);
        setParam (q, id::instrument, 0.0f);
        q.prepareToPlay (48000.0, 512);
        auto before = render (q, 9600, { on (0, 57), off (4800, 57) });
        const auto moved = dir.getSiblingFile ("realtime-moved");
        moved.deleteRecursively();
        check (dir.moveFileTo (moved), "library folder moved away");
        auto afterMove = render (q, 9600, { on (0, 57), off (4800, 57) });
        check (before == afterMove, "identical output with the library folder gone: no disk access during playback");
        moved.moveFileTo (dir);

        // CPU: 35 voices with wow, saturation and tone, 20 s at 48 kHz in 512-sample blocks.
        setParam (p, id::tone, 80.0f);
        setParam (p, id::wow, 100.0f);
        setParam (p, id::saturation, 60.0f);
        std::vector<Event> chord;
        for (int k = 0; k < 35; ++k)
            chord.push_back (on (0, 40 + k));
        render (p, 512, chord);
        juce::AudioBuffer<float> b (2, 512);
        const int blocks = 20 * 48000 / 512;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < blocks; ++i)
        {
            midi.clear();
            if (i % 80 == 0) // re-strike so all 35 voices keep sounding past the 2 s samples
                for (int k = 0; k < 35; ++k)
                    midi.addEvent (juce::MidiMessage::noteOn (1, 40 + k, (juce::uint8) 100), k);
            p.processBlock (b, midi);
        }
        const double seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        const double load = seconds / 20.0 * 100.0;
        note ("CPU: 35 voices + wow + saturation + tone: " + fmt (load, 2) + " % of one core in real time");
        check (load < 10.0, "CPU budget: under 10 % of real time with 35 voices (" + fmt (load, 2) + " %)");
    }

    void testMissingLibrary()
    {
        const auto dir = tempRoot().getChildFile ("missing-library");
        dir.deleteRecursively();
        Processor p (dir);
        check (waitLoaded (p), "loader settles");
        check (! p.getLibrary().libraryFound(), "library not found");
        bool allMissing = true;
        for (int i = 0; i < catalogue::numInstruments; ++i)
            allMissing = allMissing && p.getLibrary().state (i) == SlotState::missing;
        check (allMissing, "every instrument reported missing");
        p.prepareToPlay (48000.0, 512);
        auto x = render (p, 9600, { on (0, 57), off (4800, 57) });
        check (peak (x) == 0.0, "silent (no crash) without samples");
        check (p.getDroppedNoteCount() == 1, "the note was counted as dropped");

        {
            Editor editor (p);
            editor.refreshNow();
            auto* message = dynamic_cast<ui::MessagePanel*> (editor.findChildWithID ("surface")->findChildWithID ("message"));
            auto* keys = editor.findChildWithID ("surface")->findChildWithID ("keys");
            check (message != nullptr && message->isVisible() && keys != nullptr && ! keys->isVisible(), "editor shows the message instead of the keyboard");
            if (message != nullptr)
            {
                check (message->getTitle() == "Sample library not found", "title: " + message->getTitle().toStdString());
                check (message->getBody().contains (dir.getFullPathName()), "body lists where it looked");
                check (message->getRescanButton().isVisible(), "Rescan button shown");
            }
            auto* status = dynamic_cast<juce::Label*> (editor.findChildWithID ("surface")->findChildWithID ("libraryStatus"));
            check (status != nullptr && status->getText() == "Not found", "header: Library Not found");

            if (const auto* prefix = std::getenv ("DOOBLRMELLOTRON_EDITOR_SNAPSHOT"))
            {
                const juce::File file (juce::String (prefix) + "missing.png");
                juce::FileOutputStream stream (file);
                stream.setPosition (0); stream.truncate();
                if (stream.openedOk() && juce::PNGImageFormat().writeImageToStream (editor.createComponentSnapshot (editor.getLocalBounds(), true, 1.0f), stream))
                    note ("snapshot: " + file.getFullPathName().toStdString());
            }

            // Install the library and press Rescan: it loads and plays.
            makeLibrary ("missing-library", { { 3, { 45, 57, 69 }, 0.4f, 1.0 } });
            if (message != nullptr)
                click (&message->getRescanButton());
            check (waitLoaded (p), "rescan finishes");
            editor.refreshNow();
            check (p.getLibrary().libraryFound() && p.getLibrary().state (3) == SlotState::loaded, "after Rescan the library is found and String Section loads");
            check (keys != nullptr && keys->isVisible() && message != nullptr && ! message->isVisible(), "the keyboard replaces the message");
            x = render (p, 9600, { on (0, 57), off (4800, 57) });
            check (peak (x) > 0.05, "notes play after the rescan");

            // A single missing instrument shows its own message and a dimmed tile.
            p.selectInstrument (9);
            editor.refreshNow();
            check (message != nullptr && message->isVisible() && message->getTitle() == "Choir samples not found", "selected instrument missing: '" + (message ? message->getTitle().toStdString() : std::string()) + "'");
            auto* tile = editor.findChildWithID ("surface")->findChildWithID ("tile9");
            check (tile != nullptr && ui::isDimmed (*tile) && tile->isEnabled(), "its tile is dimmed but still clickable");
        }
    }

    void testState()
    {
        Processor a (standardLibrary());
        waitLoaded (a);
        a.selectInstrument (9);
        setParam (a, id::tone, 30.0f);
        setParam (a, id::switchMode, 1.0f);
        juce::MemoryBlock blob;
        a.getStateInformation (blob);
        check (blob.toString().contains ("stateVersion") || blob.getSize() > 0, "state written");

        Processor b (standardLibrary());
        b.setStateInformation (blob.getData(), (int) blob.getSize());
        check (b.getSelectedInstrument() == 9, "instrument choice restored (Choir)");
        check (std::abs (b.getState().getRawParameterValue (id::tone)->load() - 30.0f) < 0.01f, "tone restored");
        check ((int) b.getState().getRawParameterValue (id::switchMode)->load() == 1, "switch mode restored");
        b.prepareToPlay (48000.0, 512);
        waitLoaded (b);
        render (b, 512);
        check (b.getPlayingInstrument() == 9, "the restored instrument plays");

        Processor c (standardLibrary());
        c.setStateInformation ("garbage", 7);
        check (c.getSelectedInstrument() == catalogue::defaultIndex, "a bad state blob is ignored");
    }

    juce::Component* child (juce::Component& root, const juce::String& cid)
    {
        if (auto* s = root.findChildWithID ("surface"))
            return s->findChildWithID (cid);
        return nullptr;
    }

    void snapshot (juce::Component& c, const juce::String& name)
    {
        const auto* prefix = std::getenv ("DOOBLRMELLOTRON_EDITOR_SNAPSHOT");
        if (prefix == nullptr)
            return;
        const juce::File file (juce::String (prefix) + name + ".png");
        file.deleteFile();
        const auto image = c.createComponentSnapshot (c.getLocalBounds(), true, 1.0f);
        juce::FileOutputStream stream (file);
        if (stream.openedOk() && juce::PNGImageFormat().writeImageToStream (image, stream))
            note ("snapshot: " + file.getFullPathName().toStdString());
        else
            check (false, "could not write snapshot " + file.getFullPathName().toStdString());
    }

    void collectTexts (juce::Component& c, juce::StringArray& out)
    {
        if (auto* l = dynamic_cast<juce::Label*> (&c)) out.add (l->getText());
        if (auto* b = dynamic_cast<juce::Button*> (&c)) { out.add (b->getButtonText()); out.add (b->getTooltip()); }
        if (auto* s = dynamic_cast<juce::Slider*> (&c)) out.add (s->getTooltip());
        if (auto* box = dynamic_cast<juce::ComboBox*> (&c)) for (int i = 0; i < box->getNumItems(); ++i) out.add (box->getItemText (i));
        for (auto* k : c.getChildren()) collectTexts (*k, out);
    }

    void exerciseEditor (Processor& p, const juce::String& snapshotPrefix)
    {
        Editor editor (p);
        editor.refreshNow();
        check (editor.getWidth() == 1080 && editor.getHeight() == 660, "default size 1080x660");
        auto* constrainer = editor.getConstrainer();
        check (constrainer != nullptr && constrainer->getMinimumWidth() == 940 && constrainer->getMinimumHeight() == 600
                   && constrainer->getMaximumWidth() == 2400 && constrainer->getMaximumHeight() == 1400, "resize limits 940x600 .. 2400x1400");

        // Hold a chord so the tape strips show.
        render (p, 512, { on (0, 57), on (0, 61), on (0, 64) });
        render (p, 48000);
        editor.refreshNow();
        auto* keys = dynamic_cast<ui::KeyTapeView*> (child (editor, "keys"));
        check (keys != nullptr && keys->isVisible() && keys->getData().voices.size() == 3, "keyboard shows the 3 held notes");
        if (keys != nullptr && ! keys->getData().voices.empty())
            check (keys->getData().voices[0].progress > 0.0f && keys->getData().voices[0].progress < 1.0f, "tape progress between 0 and 1");

        for (auto [w, h] : { std::pair { 940, 600 }, std::pair { 1080, 660 }, std::pair { 2400, 1400 } })
        {
            editor.setSize (w, h);
            editor.refreshNow();
            auto* surface = editor.findChildWithID ("surface");
            const auto scale = std::min (2.0f, std::max (1.0f, std::min ((float) w / 1080.0f, (float) h / 660.0f)));
            check (std::abs (surface->getTransform().mat00 - scale) < 0.001f && std::abs (surface->getTransform().mat11 - scale) < 0.001f,
                   "surface scales evenly at " + std::to_string (w) + "x" + std::to_string (h));
            bool inside = true;
            for (auto* c : surface->getChildren())
                if (c->isVisible() && ! surface->getLocalBounds().contains (c->getBounds()))
                {
                    inside = false;
                    note ("outside: " + c->getComponentID().toStdString() + " " + c->getBounds().toString().toStdString());
                }
            check (inside, "every visible control inside the window at " + std::to_string (w) + "x" + std::to_string (h));
            for (int i = 0; i < catalogue::numInstruments; ++i)
            {
                auto* t = child (editor, "tile" + juce::String (i));
                check (t != nullptr && t->isVisible() && t->getWidth() >= 80 && t->getHeight() >= 24, "tile " + std::to_string (i) + " visible and usable");
            }
            snapshot (editor, snapshotPrefix + "main-" + juce::String (w) + "x" + juce::String (h));
        }
        editor.setSize (1080, 660);

        // Main page has exactly the minimal controls.
        for (const char* pid : { id::tone, id::attack, id::release, id::volume })
            check (child (editor, pid) != nullptr && child (editor, pid)->isVisible(), std::string ("Main shows ") + pid);
        for (const char* pid : { id::velocity, id::bendRange, id::octave, id::fine, id::wow, id::saturation, id::switchMode })
            check (child (editor, pid) != nullptr && ! child (editor, pid)->isVisible(), std::string ("Main hides ") + pid);

        // Picker: next / previous wrap; tiles select.
        const int start = p.getSelectedInstrument();
        click (child (editor, "nextInstrument"));
        check (p.getSelectedInstrument() == (start + 1) % 10, "next selects the following instrument");
        click (child (editor, "prevInstrument"));
        click (child (editor, "prevInstrument"));
        check (p.getSelectedInstrument() == (start + 9) % 10, "previous goes back (wrapping)");
        click (child (editor, "tile0"));
        editor.refreshNow();
        check (p.getSelectedInstrument() == 0, "a tile selects its instrument");
        check (dynamic_cast<juce::Button*> (child (editor, "tile0"))->getToggleState(), "the selected tile is lit");
        check (dynamic_cast<juce::Label*> (child (editor, "instrumentName"))->getText() == "Strings A", "the name shows the selection");
        click (child (editor, "tile" + juce::String (start)));

        editor.showPage (1);
        editor.refreshNow();
        for (const char* pid : { id::velocity, id::bendRange, id::octave, id::fine, id::wow, id::saturation, id::switchMode })
            check (child (editor, pid) != nullptr && child (editor, pid)->isVisible(), std::string ("Advanced shows ") + pid);
        auto* lib = dynamic_cast<ui::LibraryView*> (child (editor, "library"));
        check (lib != nullptr && lib->isVisible() && lib->getData().rows.size() == 10, "library table lists 10 instruments");
        snapshot (editor, snapshotPrefix + "advanced-1080x660");
        editor.setSize (940, 600);
        editor.refreshNow();
        bool inside = true;
        auto* surface = editor.findChildWithID ("surface");
        for (auto* c : surface->getChildren())
            if (c->isVisible() && ! surface->getLocalBounds().contains (c->getBounds()))
                inside = false;
        check (inside, "Advanced fits at 940x600");

        juce::StringArray texts;
        collectTexts (editor, texts);
        for (const auto& t : texts)
            for (const char* banned : { "Mellotron", "Sonic", "Bloom", "M300", "MK2", "Taiji" })
                check (! t.contains (banned), "UI text has no product / brand word '" + std::string (banned) + "': " + t.toStdString());
        render (p, 48000, { { 0, juce::MidiMessage::allNotesOff (1) } });
    }

    void testEditor()
    {
        Processor p (standardLibrary());
        waitLoaded (p);
        p.prepareToPlay (48000.0, 512);
        render (p, 512);
        exerciseEditor (p, "synth-");
    }

    void testRealLibrary()
    {
        const juce::File dir ("/Library/Audio/Plug-Ins/VST3/dooblr-mellotron Samples");
        if (! dir.isDirectory())
        {
            note ("SKIPPED: no installed library at " + dir.getFullPathName().toStdString());
            return;
        }
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        Processor p; // the plug-in's own search order, exactly as installed
        check (waitLoaded (p, 120000), "real library loads");
        const auto ms = juce::Time::getMillisecondCounterHiRes() - t0;
        auto& lib = p.getLibrary();
        check (lib.libraryFound(), "found via the search order");
        check (! lib.root().getFullPathName().containsIgnoreCase ("Downloads"), "not loaded from Downloads: " + lib.root().getFullPathName().toStdString());
        note ("real library: " + lib.root().getFullPathName().toStdString() + ", " + std::to_string (lib.numLoaded()) + " instruments, "
              + std::to_string (lib.numZonesLoaded()) + " samples, " + fmt ((double) lib.bytesLoaded() / 1048576.0, 1) + " MB in memory, loaded in " + fmt (ms / 1000.0, 2) + " s");
        check (lib.numLoaded() == 10 && lib.numZonesLoaded() == 350, "10 instruments x 35 samples");
        p.prepareToPlay (48000.0, 512);
        setParam (p, id::velocity, 0.0f);
        for (int i = 0; i < catalogue::numInstruments; ++i)
        {
            const auto* inst = lib.instrument (i);
            check (inst != nullptr && inst->lowRoot == 43 && inst->highRoot == 77 && inst->skippedFiles == 0,
                   std::string (catalogue::displayName (i)) + ": G2..F5, nothing skipped");
            if (inst != nullptr)
                check (inst->maxSeconds < 8.5 && inst->minSeconds > 5.0, std::string (catalogue::displayName (i)) + ": tape lengths " + fmt (inst->minSeconds, 2) + " .. " + fmt (inst->maxSeconds, 2) + " s");
            p.selectInstrument (i);
            render (p, 512);
            auto x = render (p, 24000, { on (0, 60), on (0, 64), on (0, 67), off (20000, 60), off (20000, 64), off (20000, 67) });
            check (p.getPlayingInstrument() == i && peak (x) > 0.01 && peak (x) <= 1.0, std::string (catalogue::displayName (i)) + " plays a C major chord (peak " + fmt (peak (x), 3) + ")");
            render (p, 48000);
        }
        p.selectInstrument (catalogue::defaultIndex);
        render (p, 512);
        exerciseEditor (p, "");
    }
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] {
        { "note names from file names",                          testNoteNames },
        { "catalogue, names and library search order",           testCatalogueAndPaths },
        { "loader and key map",                                  testLoaderAndKeyMap },
        { "repitch accuracy, bend, octave, fine, wow",           testRepitch },
        { "tone",                                                testTone },
        { "click-free note on / off, retrigger, tape end, pedal", testClickFreeNotes },
        { "instrument switch with held notes",                   testInstrumentSwitch },
        { "polyphony, voice stealing, output safety",            testPolyphonyAndStealing },
        { "real-time safety, no disk I/O, CPU budget",           testRealtimeSafety },
        { "missing library state and rescan",                    testMissingLibrary },
        { "state save / load",                                   testState },
        { "editor: sizes, controls, picker, snapshots",          testEditor },
        { "real library smoke test (optional)",                  testRealLibrary },
    };

    int failedTests = 0;
    for (const auto& t : tests)
    {
        const int before = failedChecks;
        std::cout << "== " << t.name << "\n";
        t.fn();
        const bool ok = failedChecks == before;
        failedTests += ok ? 0 : 1;
        std::cout << (ok ? "   [PASS] " : "   [FAIL] ") << t.name << "\n";
    }
    std::cout << "\n" << (sizeof (tests) / sizeof (tests[0])) - (size_t) failedTests << " / " << (sizeof (tests) / sizeof (tests[0]))
              << " tests passed, " << passedChecks << " checks passed, " << failedChecks << " failed\n";
    tempRoot().deleteRecursively();
    return failedChecks == 0 ? 0 : 1;
}
