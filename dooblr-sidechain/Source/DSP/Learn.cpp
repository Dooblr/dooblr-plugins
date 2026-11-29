#include "Learn.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

#include "../Parameters.h"
#include "Detector.h"
#include "Overlap.h"

namespace dooblrsidechain::dsp
{
    double divisionMs (int divisionIndex, double bpm) noexcept
    {
        return params::divisionQuarters (divisionIndex) * 60000.0 / std::max (20.0, bpm);
    }

    DuckTiming toTiming (const DuckSettings& s, double sr, double bpm) noexcept
    {
        DuckTiming t;
        t.attackSamples = std::max (1.0, s.attackMs * 0.001 * sr);
        t.holdSamples = std::max (0.0, s.holdMs * 0.001 * sr);
        const double releaseMs = s.sync ? divisionMs (s.releaseDiv, bpm) : (double) s.releaseMs;
        t.releaseSamples = std::max (1.0, releaseMs * 0.001 * sr);
        t.curve = s.curve;
        return t;
    }

    double goalWeight (int goal) noexcept
    {
        return goal <= 0 ? 0.03 : (goal == 1 ? 0.07 : 0.16);
    }

    namespace
    {
        double median (std::vector<double> v)
        {
            if (v.empty())
                return 0.0;
            std::nth_element (v.begin(), v.begin() + (long) v.size() / 2, v.end());
            return v[v.size() / 2];
        }

        struct Model
        {
            const BandEnergy* trig = nullptr;
            const BandEnergy* main = nullptr;
            std::vector<int> hits;          // sample positions
            double sr = 48000.0, bpm = 120.0;
            double baseOverlap = 0.0, baseLoud = 0.0;
            double weight = 0.07;
            std::vector<float> gMean, g2Mean; // scratch per frame

            struct Score { double ratio = 1.0, lossDb = 0.0, cost = 1.0; };

            Score evaluate (const DuckSettings& s)
            {
                const int frames = std::min (trig->frames, main->frames);
                const int hop = main->hop;
                gMean.assign ((size_t) frames, 1.0f);
                g2Mean.assign ((size_t) frames, 1.0f);

                const auto timing = toTiming (s, sr, bpm);
                const float gMin = std::pow (10.0f, -s.depthDb / 20.0f);
                const double shift = s.lookaheadMs * 0.001 * sr; // the gain leads the main by the lookahead
                constexpr int sub = 8;
                const double step = (double) hop / sub;

                DuckEnvelope env;
                size_t next = 0;
                for (int f = 0; f < frames; ++f)
                {
                    double m = 0.0, m2 = 0.0;
                    for (int j = 0; j < sub; ++j)
                    {
                        const double t = (double) f * hop + (j + 1) * step; // main timeline
                        while (next < hits.size() && (double) hits[next] - shift <= t)
                        {
                            env.trigger();
                            ++next;
                        }
                        const float g = duckGain (env.next (timing, step), gMin, s.mix);
                        m += g;
                        m2 += (double) g * g;
                    }
                    gMean[(size_t) f] = (float) (m / sub);
                    g2Mean[(size_t) f] = (float) (m2 / sub);
                }

                std::array<float, numBands> share {};
                for (int b = 0; b < numBands; ++b)
                    share[(size_t) b] = s.lowBand ? lowShare (b, s.crossoverHz) : 1.0f;

                double ov = 0.0, loud = 0.0;
                for (int f = 0; f < frames; ++f)
                {
                    const double gm = gMean[(size_t) f], g2 = g2Mean[(size_t) f];
                    for (int b = 0; b < numBands; ++b)
                    {
                        const double a = share[(size_t) b], rest = 1.0 - a;
                        const double factor = a * a * g2 + 2.0 * a * rest * gm + rest * rest;
                        const double d = main->at (f, b) * factor;
                        ov += audibleOverlap (trig->at (f, b), d);
                        loud += loudnessWeight (b) * d;
                    }
                }
                Score sc;
                sc.ratio = baseOverlap > 0.0 ? ov / baseOverlap : 0.0;
                sc.lossDb = loud > 0.0 && baseLoud > 0.0 ? 10.0 * std::log10 (baseLoud / loud) : 0.0;
                // A tiny preference for less depth breaks ties where deeper no longer helps.
                sc.cost = sc.ratio + weight * sc.lossDb + 0.0005 * s.depthDb;
                return sc;
            }
        };

        std::vector<float> logGrid (float lo, float hi, int n)
        {
            std::vector<float> v;
            if (hi <= lo)
                return { lo };
            for (int i = 0; i < n; ++i)
                v.push_back (lo * std::pow (hi / lo, (float) i / (float) (n - 1)));
            return v;
        }
    }

    LearnResult learn (const LearnInput& in)
    {
        LearnResult r;
        r.settings = in.current;
        r.seconds = in.numSamples / in.sampleRate;
        const double sr = in.sampleRate;

        if (in.trigger == nullptr || in.main == nullptr || in.numSamples < (int) (1.0 * sr))
        {
            r.message = "Not enough audio to learn from";
            return r;
        }

        // ---- 1. Levels and the trigger threshold --------------------------------------------
        double trigPeak = 0.0, mainPeak = 0.0;
        {
            TriggerDetector probe;
            probe.setLowPassHz (in.current.triggerLpHz);
            probe.prepare (sr);
            probe.setThresholdDb (0.0f);
            std::vector<float> levels ((size_t) in.numSamples);
            for (int i = 0; i < in.numSamples; ++i)
            {
                probe.process (in.trigger[i]);
                levels[(size_t) i] = probe.level();
                mainPeak = std::max (mainPeak, (double) std::abs (in.main[i]));
            }
            // A robust peak: the 99.5th percentile of the follower, so one stray spike does not set it.
            auto sorted = levels;
            const auto k = (size_t) std::min ((double) sorted.size() - 1, 0.995 * (double) sorted.size());
            std::nth_element (sorted.begin(), sorted.begin() + (long) k, sorted.end());
            trigPeak = sorted[k];
        }

        if (! in.useRecordedHits && trigPeak < 1.0e-4)
        {
            r.message = "No trigger signal: pick a sidechain source";
            return r;
        }
        if (mainPeak < 1.0e-5)
        {
            r.message = "The main input is silent";
            return r;
        }

        // ---- 2. Hits ---------------------------------------------------------------------------
        std::vector<int> hits;
        float thresholdDb = in.current.thresholdDb;
        if (in.useRecordedHits)
        {
            hits = in.recordedHits;
        }
        else
        {
            thresholdDb = std::clamp ((float) (20.0 * std::log10 (std::max (1.0e-6, trigPeak))) - 15.0f, -60.0f, -3.0f);
            TriggerDetector det;
            det.setLowPassHz (in.current.triggerLpHz);
            det.prepare (sr);
            det.setThresholdDb (thresholdDb);
            for (int i = 0; i < in.numSamples; ++i)
                if (det.process (in.trigger[i]))
                    hits.push_back (i);
        }
        r.hits = (int) hits.size();
        if (hits.size() < 3)
        {
            r.message = "Too few hits to learn from (need 3 or more)";
            return r;
        }

        std::vector<double> spacing;
        for (size_t i = 1; i < hits.size(); ++i)
            spacing.push_back ((hits[i] - hits[i - 1]) * 1000.0 / sr);
        r.spacingMs = median (spacing);

        if (in.hostBpm > 0.0)
        {
            r.bpm = in.hostBpm;
            r.bpmFromHost = true;
        }
        else
        {
            double bpm = 60000.0 / std::max (1.0, r.spacingMs);
            while (bpm < 80.0) bpm *= 2.0;
            while (bpm > 180.0) bpm *= 0.5;
            r.bpm = bpm;
        }

        // ---- 3. Band energies and the trigger's decay ------------------------------------------
        const auto trig = analyseBands (in.trigger, in.numSamples, sr);
        const auto main = analyseBands (in.main, in.numSamples, sr);
        {
            // Hit-synchronous average of the trigger's low end (bands below 230 Hz).
            const int window = (int) (std::min (r.spacingMs, 1500.0) * 0.001 * sr / trig.hop);
            std::vector<double> avg ((size_t) std::max (1, window), 0.0);
            int used = 0;
            for (auto h : hits)
            {
                const int f0 = h / trig.hop;
                if (f0 + window > trig.frames)
                    continue;
                for (int f = 0; f < window; ++f)
                    for (int b = 0; b < 5; ++b)
                        avg[(size_t) f] += trig.at (f0 + f, b);
                ++used;
            }
            if (used > 0 && window > 1)
            {
                const auto peakIt = std::max_element (avg.begin(), avg.end());
                const double floorE = *peakIt * 0.01; // -20 dB
                auto f = (size_t) std::distance (avg.begin(), peakIt);
                while (f + 1 < avg.size() && avg[f] > floorE)
                    ++f;
                r.kickDecayMs = (double) f * trig.hop * 1000.0 / sr;
            }
        }

        // The main's strongest low band sets the shortest click-free attack (a gain change much
        // faster than a cycle of the bass is heard as a click).
        float attackMin = 0.3f;
        {
            int best = 0;
            double bestE = -1.0;
            for (int b = 0; b < 6; ++b)
            {
                double e = 0.0;
                for (int f = 0; f < main.frames; ++f)
                    e += main.at (f, b);
                if (e > bestE)
                {
                    bestE = e;
                    best = b;
                }
            }
            attackMin = std::clamp (100.0f / bandCentre (best), 0.3f, 4.0f); // 0.1 of a period, in ms
        }

        // ---- 4. Optimisation ------------------------------------------------------------------
        Model model;
        model.trig = &trig;
        model.main = &main;
        model.hits = hits;
        model.sr = sr;
        model.bpm = r.bpm;
        model.weight = goalWeight (in.goal);
        model.baseOverlap = overlap (trig, main);
        model.baseLoud = weightedEnergy (main);
        if (model.baseOverlap <= 0.0)
        {
            r.message = "The trigger and the main do not overlap";
            return r;
        }

        DuckSettings s = in.current;
        s.thresholdDb = thresholdDb;
        const auto before = model.evaluate (in.current);
        r.overlapBefore = before.ratio;
        r.lossBeforeDb = before.lossDb;
        r.costBefore = before.cost;

        // The release must finish before the next hit (minus attack and hold).
        const auto ceilingMs = [&] (const DuckSettings& d)
        {
            return (float) std::clamp (0.92 * r.spacingMs - d.attackMs - d.holdMs, 15.0, 1000.0);
        };

        std::vector<float> attacks, holds, depths, curves;
        for (float a : { 0.3f, 0.5f, 1.0f, 1.5f, 2.0f, 3.0f, 5.0f, 8.0f, 12.0f, 20.0f })
            if (a >= attackMin - 1.0e-4f)
                attacks.push_back (a);
        if (attacks.empty() || attacks.front() > attackMin + 1.0e-4f)
            attacks.insert (attacks.begin(), attackMin);
        holds = { 0.0f, 5.0f, 10.0f, 20.0f, 35.0f, 60.0f, 100.0f };
        for (float d = 0.0f; d <= 30.01f; d += 1.0f)
            depths.push_back (d);
        for (float c = 0.0f; c <= 1.001f; c += 0.125f)
            curves.push_back (c);

        const auto releaseCandidates = [&] (const DuckSettings& d)
        {
            std::vector<std::pair<float, int>> out; // ms, division (-1 free)
            const auto ceiling = ceilingMs (d);
            if (d.sync)
            {
                for (int div = 0; div < params::divisionNames().size(); ++div)
                {
                    const auto ms = (float) divisionMs (div, r.bpm);
                    if (ms <= ceiling + 1.0f)
                        out.emplace_back (ms, div);
                }
                if (out.empty())
                    out.emplace_back ((float) divisionMs (0, r.bpm), 0);
            }
            else
            {
                for (auto ms : logGrid (15.0f, ceiling, 28))
                    out.emplace_back (ms, -1);
            }
            return out;
        };

        if (s.attackMs < attackMin)
            s.attackMs = attackMin;
        auto best = model.evaluate (s);
        const auto tryValue = [&] (auto apply)
        {
            DuckSettings c = s;
            apply (c);
            const auto score = model.evaluate (c);
            if (score.cost < best.cost - 1.0e-9)
            {
                best = score;
                s = c;
            }
        };

        // Joint coarse pass over release x depth (the two that matter most), then coordinate passes.
        {
            const auto rel = releaseCandidates (s);
            for (const auto& [ms, div] : rel)
                for (auto d : depths)
                    tryValue ([&, relMs = ms, relDiv = div] (DuckSettings& c) { c.releaseMs = relMs; if (relDiv >= 0) c.releaseDiv = relDiv; c.depthDb = d; });
        }
        for (int pass = 0; pass < 4; ++pass)
        {
            for (auto c : curves)  tryValue ([&] (DuckSettings& x) { x.curve = c; });
            for (auto h : holds)   tryValue ([&] (DuckSettings& x) { x.holdMs = h; });
            for (auto a : attacks) tryValue ([&] (DuckSettings& x) { x.attackMs = a; });
            for (const auto& [ms, div] : releaseCandidates (s))
                tryValue ([&, relMs = ms, relDiv = div] (DuckSettings& x) { x.releaseMs = relMs; if (relDiv >= 0) x.releaseDiv = relDiv; });
            for (auto d : depths)  tryValue ([&] (DuckSettings& x) { x.depthDb = d; });
        }

        // Make sure the release still clears the next hit after the attack / hold changes.
        if (! s.sync)
            s.releaseMs = std::min (s.releaseMs, ceilingMs (s));
        best = model.evaluate (s);

        // The scan shown on the Advanced page: cost against release with everything else learned.
        for (auto ms : logGrid (15.0f, std::max (20.0f, ceilingMs (s)), 40))
        {
            DuckSettings c = s;
            c.sync = false;
            c.releaseMs = ms;
            r.scanReleaseMs.push_back (ms);
            r.scanCost.push_back ((float) model.evaluate (c).cost);
        }

        r.settings = s;
        r.overlapAfter = best.ratio;
        r.lossAfterDb = best.lossDb;
        r.costAfter = best.cost;
        r.ok = true;
        r.message = "Learned";
        return r;
    }
}
