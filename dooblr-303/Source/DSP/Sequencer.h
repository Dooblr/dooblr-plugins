#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>

namespace dooblr303::seq
{
    constexpr int numSteps = 16;
    constexpr int numPatterns = 8;
    constexpr int baseNote = 36; // step note C at octave 0 plays MIDI 36 (C2)

    enum class Time : std::uint8_t { note = 0, tie = 1, rest = 2 };

    /** One step of the panel's step sequencer: pitch (C..C'), octave Down / Up, Accent, Slide,
        and the Time mode (note, tie, rest). */
    struct Step
    {
        int note = 0;      // 0..12 semitones above C (12 = the upper C key)
        int octave = 0;    // -1 Down, 0, +1 Up
        bool accent = false;
        bool slide = false;
        Time time = Time::note;

        std::uint32_t pack() const noexcept
        {
            return (std::uint32_t) std::clamp (note, 0, 12)
                 | ((std::uint32_t) (std::clamp (octave, -1, 1) + 1) << 4)
                 | ((accent ? 1u : 0u) << 6)
                 | ((slide ? 1u : 0u) << 7)
                 | ((std::uint32_t) time << 8);
        }

        static Step unpack (std::uint32_t v) noexcept
        {
            Step s;
            s.note = std::clamp ((int) (v & 15u), 0, 12);
            s.octave = std::clamp ((int) ((v >> 4) & 3u) - 1, -1, 1);
            s.accent = ((v >> 6) & 1u) != 0;
            s.slide = ((v >> 7) & 1u) != 0;
            const auto t = (v >> 8) & 3u;
            s.time = t == 1 ? Time::tie : (t == 2 ? Time::rest : Time::note);
            return s;
        }

        bool operator== (const Step& o) const noexcept { return pack() == o.pack(); }
        int midiNote (int transpose) const noexcept { return baseNote + note + 12 * octave + transpose; }
    };

    /** Eight 16-step patterns. Every step is one atomic word, so the editor can write while the
        audio thread reads without locks or allocation. */
    class PatternBank
    {
    public:
        PatternBank() { for (int p = 0; p < numPatterns; ++p) clear (p); }

        Step get (int p, int i) const noexcept { return Step::unpack (steps[(size_t) wrapP (p)][(size_t) wrapS (i)].load (std::memory_order_relaxed)); }
        void set (int p, int i, const Step& s) noexcept { steps[(size_t) wrapP (p)][(size_t) wrapS (i)].store (s.pack(), std::memory_order_relaxed); }
        int getLength (int p) const noexcept { return lengths[(size_t) wrapP (p)].load (std::memory_order_relaxed); }
        void setLength (int p, int n) noexcept { lengths[(size_t) wrapP (p)].store (std::clamp (n, 1, numSteps), std::memory_order_relaxed); }

        void clear (int p) noexcept
        {
            Step rest; rest.time = Time::rest;
            for (int i = 0; i < numSteps; ++i) set (p, i, rest);
            setLength (p, numSteps);
        }

        /** "len:hex,hex,..." (16 packed steps). */
        std::string toString (int p) const
        {
            std::string s = std::to_string (getLength (p)) + ":";
            char buf[8];
            for (int i = 0; i < numSteps; ++i)
            {
                std::snprintf (buf, sizeof (buf), "%x", (unsigned) get (p, i).pack());
                s += buf;
                if (i < numSteps - 1) s += ",";
            }
            return s;
        }

        bool fromString (int p, const std::string& text)
        {
            const auto colon = text.find (':');
            if (colon == std::string::npos) return false;
            std::array<Step, numSteps> parsed {};
            size_t pos = colon + 1;
            for (int i = 0; i < numSteps; ++i)
            {
                const auto comma = text.find (',', pos);
                const auto token = text.substr (pos, comma == std::string::npos ? std::string::npos : comma - pos);
                if (token.empty()) return false;
                char* end = nullptr;
                const auto v = std::strtoul (token.c_str(), &end, 16);
                if (end == token.c_str() || v > 0x3ffu) return false;
                parsed[(size_t) i] = Step::unpack ((std::uint32_t) v);
                if (comma == std::string::npos) { if (i != numSteps - 1) return false; }
                else pos = comma + 1;
            }
            const int len = std::atoi (text.substr (0, colon).c_str());
            if (len < 1 || len > numSteps) return false;
            for (int i = 0; i < numSteps; ++i) set (p, i, parsed[(size_t) i]);
            setLength (p, len);
            return true;
        }

        /** Readable pattern text used for the factory patterns: 16 space-separated tokens.
            Note: C C# D .. B, or C' for the upper C; modifiers ^ (Up) v (Down) a (Accent) s (Slide).
            "." is a rest, "_" a tie (may carry s). */
        bool fromNotation (int p, const std::string& text)
        {
            std::array<Step, numSteps> parsed {};
            int count = 0;
            size_t pos = 0;
            while (pos < text.size())
            {
                while (pos < text.size() && text[pos] == ' ') ++pos;
                if (pos >= text.size()) break;
                auto end = text.find (' ', pos);
                if (end == std::string::npos) end = text.size();
                const auto tok = text.substr (pos, end - pos);
                pos = end;
                if (count >= numSteps) return false;
                Step s;
                size_t c = 0;
                if (tok[0] == '.') { s.time = Time::rest; c = 1; }
                else if (tok[0] == '_') { s.time = Time::tie; c = 1; }
                else
                {
                    static const char* names = "C D EF G A B";
                    const char* f = std::strchr (names, tok[0]);
                    if (f == nullptr || tok[0] == ' ') return false;
                    s.note = (int) (f - names);
                    c = 1;
                    if (c < tok.size() && tok[c] == '#') { ++s.note; ++c; }
                    if (c < tok.size() && tok[c] == '\'') { if (s.note != 0) return false; s.note = 12; ++c; }
                }
                for (; c < tok.size(); ++c)
                {
                    switch (tok[c])
                    {
                        case '^': s.octave = 1; break;
                        case 'v': s.octave = -1; break;
                        case 'a': s.accent = true; break;
                        case 's': s.slide = true; break;
                        default: return false;
                    }
                }
                parsed[(size_t) count++] = s;
            }
            if (count != numSteps) return false;
            for (int i = 0; i < numSteps; ++i) set (p, i, parsed[(size_t) i]);
            setLength (p, numSteps);
            return true;
        }

    private:
        static int wrapP (int p) noexcept { return std::clamp (p, 0, numPatterns - 1); }
        static int wrapS (int i) noexcept { return ((i % numSteps) + numSteps) % numSteps; }

        std::array<std::array<std::atomic<std::uint32_t>, numSteps>, numPatterns> steps {};
        std::array<std::atomic<int>, numPatterns> lengths {};
    };

    struct Event
    {
        enum class Kind { noteOn, gateOff };
        int sample = 0;
        Kind kind = Kind::gateOff;
        int note = 0;
        bool accent = false, slide = false;
        int step = -1;
    };

    struct BlockSettings
    {
        int pattern = 0;
        int transpose = 0;
        double swing = 0.5;      // 0.5 straight .. 0.75: the off-beat 16th starts at swing of the 8th
        double gateLength = 0.5; // fraction of the step the gate stays high on unslid notes
    };

    /** 16th-note step sequencer driven by a quarter-note position (host ppq or the free-running
        clock). Step starts and gate-offs land on the first sample at or after their exact time.
        The position is tracked as (anchor ppq + whole samples since the anchor) and only re-anchored
        when the tempo changes or the host jumps, so consecutive blocks agree to the sample. */
    class Sequencer
    {
    public:
        static constexpr int maxEvents = 128;

        void prepare (double sampleRate) noexcept { fs = sampleRate; reset(); }
        void reset() noexcept { wasRunning = false; noteActive = false; currentStep.store (-1); }
        int getCurrentStep() const noexcept { return currentStep.load (std::memory_order_relaxed); }

        /** Returns the number of events written (sorted by sample). When running is false, a held
            gate is closed at sample 0 and the clock is reset. */
        int process (const PatternBank& bank, const BlockSettings& set, bool running, double ppqAtStart, double bpm,
                     int numSamples, Event* out, int maxOut) noexcept
        {
            int count = 0;
            if (! running || bpm <= 0.0)
            {
                if (noteActive && maxOut > 0)
                {
                    out[count++] = Event { 0, Event::Kind::gateOff, 0, false, false, -1 };
                }
                noteActive = false;
                wasRunning = false;
                currentStep.store (-1, std::memory_order_relaxed);
                return count;
            }

            const double spqNow = 60.0 * fs / bpm;
            const double expectedPpq = anchorPpq + (double) samplesSinceAnchor / anchorSpq;
            if (! wasRunning || std::abs (bpm - anchorBpm) > 1.0e-9 || std::abs (ppqAtStart - expectedPpq) * spqNow > 0.5)
            {
                anchorPpq = ppqAtStart;
                anchorBpm = bpm;
                anchorSpq = spqNow;
                samplesSinceAnchor = 0;
            }
            wasRunning = true;

            const double ppqStart = anchorPpq + (double) samplesSinceAnchor / anchorSpq;
            const double ppqEnd = ppqStart + (double) numSamples / anchorSpq;
            const long long kLo = (long long) std::floor (ppqStart * 4.0) - 2;
            const long long kHi = (long long) std::floor (ppqEnd * 4.0) + 1;
            const double swingOffset = (std::clamp (set.swing, 0.5, 0.75) - 0.5) * 2.0; // in 16ths
            const double gateLen = std::clamp (set.gateLength, 0.05, 0.95);
            const int length = bank.getLength (set.pattern);

            struct Candidate { int sample; int type; long long k; };
            Candidate cand[2 * maxEvents];
            int nc = 0;
            for (long long k = kLo; k <= kHi && nc < 2 * maxEvents - 2; ++k)
            {
                const double b0 = boundary (k, swingOffset), b1 = boundary (k + 1, swingOffset);
                const int sStart = sampleOf (b0);
                const int sOff = sampleOf (b0 + gateLen * (b1 - b0));
                if (sStart >= 0 && sStart < numSamples) cand[nc++] = { sStart, 1, k };
                if (sOff >= 0 && sOff < numSamples)     cand[nc++] = { sOff, 0, k };
            }
            std::sort (cand, cand + nc, [] (const Candidate& a, const Candidate& b)
                       { return a.sample != b.sample ? a.sample < b.sample : a.type < b.type; });

            for (int c = 0; c < nc && count < maxOut; ++c)
            {
                const auto k = cand[c].k;
                const int i = wrap (k, length);
                const Step s = bank.get (set.pattern, i);
                if (cand[c].type == 1)
                {
                    currentStep.store (i, std::memory_order_relaxed);
                    if (s.time == Time::rest)
                    {
                        if (noteActive) out[count++] = Event { cand[c].sample, Event::Kind::gateOff, 0, false, false, i };
                        noteActive = false;
                    }
                    else if (s.time == Time::note)
                    {
                        const Step prev = bank.get (set.pattern, wrap (k - 1, length));
                        const bool slide = noteActive && prev.slide && prev.time != Time::rest;
                        out[count++] = Event { cand[c].sample, Event::Kind::noteOn, s.midiNote (set.transpose), s.accent, slide, i };
                        noteActive = true;
                    }
                    // tie: the gate (if any) simply stays high
                }
                else
                {
                    if (! noteActive || s.time == Time::rest) continue;
                    const Step next = bank.get (set.pattern, wrap (k + 1, length));
                    const bool hold = s.slide || next.time == Time::tie;
                    if (! hold)
                    {
                        out[count++] = Event { cand[c].sample, Event::Kind::gateOff, 0, false, false, i };
                        noteActive = false;
                    }
                }
            }

            samplesSinceAnchor += numSamples;
            return count;
        }

        /** Start of 16th k in quarter notes (odd 16ths are delayed by swing). */
        static double boundary (long long k, double swingOffset) noexcept
        {
            return ((double) k + ((k & 1) != 0 ? swingOffset : 0.0)) / 4.0;
        }

    private:
        int sampleOf (double ppq) const noexcept
        {
            const double x = (ppq - anchorPpq) * anchorSpq - (double) samplesSinceAnchor;
            const double c = std::ceil (x - 1.0e-6);
            return c < -1.0e6 ? -1000000 : (c > 1.0e9 ? 1000000000 : (int) c);
        }

        static int wrap (long long k, int length) noexcept
        {
            const auto m = (long long) std::max (1, length);
            return (int) (((k % m) + m) % m);
        }

        double fs = 48000.0;
        bool wasRunning = false, noteActive = false;
        double anchorPpq = 0.0, anchorBpm = 120.0, anchorSpq = 24000.0;
        long long samplesSinceAnchor = 0;
        std::atomic<int> currentStep { -1 };
    };
}
