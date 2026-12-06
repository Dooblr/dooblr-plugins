#include "Views.h"

#include <cmath>

#include "Theme.h"

namespace dooblrsidechain::ui
{
    namespace
    {
        constexpr float titleHeight = 24.0f;
        constexpr float floorDb = -48.0f;

        juce::Font font (float size, bool bold = false)
        {
            return juce::Font (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain));
        }

        float toDb (float linear) { return linear > 1.0e-6f ? 20.0f * std::log10 (linear) : -120.0f; }

        juce::String fmtMs (double ms)
        {
            return ms < 10.0 ? juce::String (ms, 1) + " ms" : juce::String (juce::roundToInt (ms)) + " ms";
        }
    }

    // ---- Panel ----------------------------------------------------------------------------------

    void Panel::paint (juce::Graphics& g)
    {
        const auto b = getLocalBounds().toFloat();
        g.setColour (Palette::panel);
        g.fillRoundedRectangle (b, 6.0f);

        auto row = b.withHeight (titleHeight).reduced (10.0f, 0.0f);
        g.setFont (font (10.5f, true));
        g.setColour (Palette::textMuted);
        g.drawText (title.toUpperCase(), row, juce::Justification::centredLeft, false);
        const auto titleW = juce::GlyphArrangement::getStringWidth (font (10.5f, true), title.toUpperCase()) + 12.0f;
        row.removeFromLeft (titleW);

        g.setFont (font (10.0f));
        for (auto it = legend.rbegin(); it != legend.rend(); ++it)
        {
            const auto w = juce::GlyphArrangement::getStringWidth (font (10.0f), it->first) + 18.0f;
            auto cell = row.removeFromRight (w);
            g.setColour (it->second);
            g.fillRoundedRectangle (cell.removeFromLeft (10.0f).withSizeKeepingCentre (8.0f, 3.0f), 1.5f);
            g.setColour (Palette::textMuted);
            g.drawText (it->first, cell.withTrimmedLeft (3.0f), juce::Justification::centredLeft, false);
        }
        if (note.isNotEmpty())
        {
            g.setColour (Palette::dynamic);
            g.drawText (note, row, juce::Justification::centredLeft, true);
        }
        paintContent (g, content());
    }

    juce::Rectangle<float> Panel::content() const
    {
        return getLocalBounds().toFloat().withTrimmedTop (titleHeight).reduced (10.0f, 0.0f).withTrimmedBottom (10.0f);
    }

    // ---- DuckView ------------------------------------------------------------------------------

    DuckView::DuckView() : Panel ("Duck over one beat")
    {
        legend = { { "trigger", Palette::dynamic }, { "main", Palette::spectrum }, { "gain", Palette::accent } };
        setOpaque (false);
    }

    void DuckView::setData (Data d)
    {
        data = std::move (d);
        note = data.status;
        repaint();
    }

    float DuckView::curveDbAt (const Data& d, double seconds)
    {
        if (seconds < 0.0)
            return 0.0f;
        dsp::DuckEnvelope env;
        env.trigger();
        // Closed-form walk: advance in one step to the requested time.
        const double samples = seconds * d.sampleRate;
        const float e = samples <= 0.0 ? 0.0f : env.next (d.timing, samples);
        return toDb (dsp::duckGain (e, d.gMin, d.mix));
    }

    void DuckView::paintContent (juce::Graphics& g, juce::Rectangle<float> area)
    {
        g.setColour (Palette::background.withAlpha (0.55f));
        g.fillRoundedRectangle (area, 4.0f);
        auto plot = area.reduced (6.0f, 6.0f).withTrimmedLeft (22.0f);
        const auto span = data.beatSeconds + data.leadSeconds;
        const auto xOf = [&] (double t) { return plot.getX() + (float) ((t + data.leadSeconds) / span) * plot.getWidth(); };
        const auto yOf = [&] (float db) { return juce::jmap (juce::jlimit (floorDb, 0.0f, db), 0.0f, floorDb, plot.getY(), plot.getBottom()); };

        // Grid: 16ths of the beat, dB lines every 12 dB.
        for (int k = 0; k <= 4; ++k)
        {
            const auto x = xOf (data.beatSeconds * k / 4.0);
            g.setColour (k == 0 ? Palette::divider.brighter (0.3f) : Palette::grid);
            g.fillRect (juce::Rectangle<float> (x, plot.getY(), 1.0f, plot.getHeight()));
        }
        g.setFont (font (9.5f));
        for (float db = 0.0f; db >= floorDb; db -= 12.0f)
        {
            const auto y = yOf (db);
            g.setColour (Palette::grid);
            g.fillRect (juce::Rectangle<float> (plot.getX(), y, plot.getWidth(), 1.0f));
            g.setColour (Palette::textMuted.withAlpha (0.8f));
            g.drawText (juce::String ((int) db), juce::Rectangle<float> (area.getX(), y - 6.0f, 24.0f, 12.0f), juce::Justification::centredRight, false);
        }

        // Measured envelopes.
        const int frames = (int) data.gain.size();
        if (data.hasHit && frames > 1)
        {
            const auto tOf = [&] (int i) { return i * data.frameSeconds - data.leadSeconds; };
            juce::Path trig;
            trig.startNewSubPath (xOf (tOf (0)), plot.getBottom());
            for (int i = 0; i < frames; ++i)
                trig.lineTo (xOf (tOf (i)), yOf (toDb (data.trigger[(size_t) i])));
            trig.lineTo (xOf (tOf (frames - 1)), plot.getBottom());
            trig.closeSubPath();
            g.setColour (Palette::dynamic.withAlpha (0.22f));
            g.fillPath (trig);

            // The main after the duck, filled under the main's own envelope.
            juce::Path ducked;
            ducked.startNewSubPath (xOf (tOf (0)), plot.getBottom());
            for (int i = 0; i < frames; ++i)
                ducked.lineTo (xOf (tOf (i)), yOf (toDb (data.main[(size_t) i] * data.gain[(size_t) i])));
            ducked.lineTo (xOf (tOf (frames - 1)), plot.getBottom());
            ducked.closeSubPath();
            g.setColour (Palette::spectrum.withAlpha (0.13f));
            g.fillPath (ducked);

            juce::Path mainLine, gainLine;
            for (int i = 0; i < frames; ++i)
            {
                const auto x = xOf (tOf (i));
                const auto my = yOf (toDb (data.main[(size_t) i]));
                const auto gy = yOf (toDb (data.gain[(size_t) i]));
                if (i == 0) { mainLine.startNewSubPath (x, my); gainLine.startNewSubPath (x, gy); }
                else        { mainLine.lineTo (x, my); gainLine.lineTo (x, gy); }
            }
            g.setColour (Palette::spectrum.withAlpha (0.75f));
            g.strokePath (mainLine, juce::PathStrokeType (1.2f));
            g.setColour (Palette::accent.withAlpha (0.45f));
            g.strokePath (gainLine, juce::PathStrokeType (1.0f));
        }

        // The duck curve the current settings give.
        juce::Path curve;
        const int steps = juce::jmax (64, (int) plot.getWidth());
        for (int i = 0; i <= steps; ++i)
        {
            const auto t = -data.leadSeconds + span * i / steps;
            const auto p = juce::Point<float> (xOf (t), yOf (curveDbAt (data, t)));
            if (i == 0) curve.startNewSubPath (p); else curve.lineTo (p);
        }
        g.setColour (Palette::accent);
        g.strokePath (curve, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // Stage markers: end of attack, end of hold, end of release.
        const double a = data.timing.attackSamples / data.sampleRate, h = data.timing.holdSamples / data.sampleRate,
                     r = data.timing.releaseSamples / data.sampleRate;
        for (const auto t : { a, a + h, a + h + r })
        {
            if (t > data.beatSeconds)
                continue;
            const juce::Point<float> p (xOf (t), yOf (curveDbAt (data, t + 1.0e-6)));
            g.setColour (Palette::panel);
            g.fillEllipse (juce::Rectangle<float> (8.0f, 8.0f).withCentre (p));
            g.setColour (Palette::accent);
            g.drawEllipse (juce::Rectangle<float> (8.0f, 8.0f).withCentre (p), 1.5f);
        }
    }

    // ---- GainMeter -----------------------------------------------------------------------------

    GainMeter::GainMeter() : Panel ("Gain reduction") {}

    void GainMeter::setReduction (float db, float depthDb)
    {
        current = db;
        scaleDb = depthDb > 24.0f ? 36.0f : 24.0f;
        if (db >= held)
        {
            held = db;
            holdFrames = 30;
        }
        else if (holdFrames > 0)
            --holdFrames;
        else
            held = std::max (db, held - 0.6f);
        repaint();
    }

    void GainMeter::paintContent (juce::Graphics& g, juce::Rectangle<float> area)
    {
        auto valueRow = area.removeFromBottom (24.0f);
        g.setFont (font (18.0f, true));
        g.setColour (held > 0.05f ? Palette::textPrimary : Palette::textMuted);
        g.drawText (held > 0.05f ? "-" + juce::String (held, 1) + " dB" : juce::String ("0.0 dB"), valueRow, juce::Justification::centred, false);

        auto bar = area.withSizeKeepingCentre (std::min (34.0f, area.getWidth() * 0.35f), area.getHeight() - 4.0f);
        g.setColour (Palette::background);
        g.fillRoundedRectangle (bar, 3.0f);
        const auto yOf = [&] (float db) { return bar.getY() + juce::jlimit (0.0f, 1.0f, db / scaleDb) * bar.getHeight(); };
        g.setColour (Palette::accent.withAlpha (0.85f));
        g.fillRoundedRectangle (bar.withBottom (yOf (current)), 3.0f);
        g.setColour (Palette::textPrimary);
        g.fillRect (juce::Rectangle<float> (bar.getX(), yOf (held) - 1.0f, bar.getWidth(), 2.0f));

        g.setFont (font (9.5f));
        for (float db = 0.0f; db <= scaleDb + 0.01f; db += 6.0f)
        {
            const auto y = yOf (db);
            g.setColour (Palette::grid.brighter (0.2f));
            g.fillRect (juce::Rectangle<float> (bar.getRight() + 2.0f, y, 5.0f, 1.0f));
            g.setColour (Palette::textMuted);
            g.drawText (juce::String ((int) -db), juce::Rectangle<float> (bar.getRight() + 9.0f, y - 6.0f, 30.0f, 12.0f), juce::Justification::centredLeft, false);
        }
    }

    // ---- LearnView -----------------------------------------------------------------------------

    LearnView::LearnView() : Panel ("Learn") {}

    void LearnView::setData (Data d)
    {
        data = std::move (d);
        repaint();
    }

    juce::String LearnView::getSummaryText() const
    {
        const auto& r = data.result;
        switch (data.state)
        {
            case 1: return "Listening " + juce::String (data.progress * data.seconds, 1) + " / " + juce::String (data.seconds, 1) + " s";
            case 2: return "Analysing";
            default: break;
        }
        if (r == nullptr)
            return "Not learned yet";
        if (! r->ok)
            return juce::String (r->message);
        return "Learned from " + juce::String (r->hits) + " hits at " + juce::String (juce::roundToInt (r->bpm)) + " BPM";
    }

    void LearnView::paintContent (juce::Graphics& g, juce::Rectangle<float> area)
    {
        const auto& r = data.result;
        auto line = [&] (const juce::String& text, juce::Colour c, float size = 11.5f, bool bold = false)
        {
            g.setFont (font (size, bold));
            g.setColour (c);
            g.drawFittedText (text, area.removeFromTop (size + 6.0f).toNearestInt(), juce::Justification::centredLeft, 1, 0.75f);
        };

        if (data.state == 1 || data.state == 2)
        {
            auto bar = area.removeFromTop (8.0f);
            g.setColour (Palette::background);
            g.fillRoundedRectangle (bar, 3.0f);
            g.setColour (Palette::accent);
            g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * (data.state == 2 ? 1.0f : data.progress)), 3.0f);
            area.removeFromTop (6.0f);
            line (getSummaryText(), Palette::dynamic, 12.0f, true);
            return;
        }

        if (r == nullptr)
        {
            line (getSummaryText(), Palette::textMuted);
            return;
        }
        if (! r->ok)
        {
            line ("Learn failed", Palette::danger, 12.0f, true);
            line (juce::String (r->message), Palette::textMuted);
            return;
        }
        line (getSummaryText(), Palette::textPrimary, 12.0f, true);
        line ("Kick decay " + fmtMs (r->kickDecayMs) + ", spacing " + fmtMs (r->spacingMs), Palette::textMuted);
        line ("Masking " + juce::String (juce::roundToInt (r->overlapBefore * 100.0)) + "% \xe2\x86\x92 "
                  + juce::String (juce::roundToInt (r->overlapAfter * 100.0)) + "%",
              Palette::good);
        line ("Main level -" + juce::String (r->lossAfterDb, 1) + " dB (was -" + juce::String (r->lossBeforeDb, 1) + ")", Palette::textMuted);
    }

    // ---- ReportView ----------------------------------------------------------------------------

    ReportView::ReportView() : Panel ("Last learn") {}

    void ReportView::setResult (std::shared_ptr<const dsp::LearnResult> r)
    {
        if (r != result)
        {
            result = std::move (r);
            repaint();
        }
    }

    void ReportView::paintContent (juce::Graphics& g, juce::Rectangle<float> area)
    {
        if (result == nullptr || ! result->ok)
        {
            g.setFont (font (11.5f));
            g.setColour (Palette::textMuted);
            g.drawText (result == nullptr ? juce::String ("Not learned yet") : juce::String (result->message), area.removeFromTop (20.0f),
                        juce::Justification::centredLeft, false);
            return;
        }
        const auto& r = *result;
        const auto& s = r.settings;
        const double releaseMs = s.sync ? dsp::divisionMs (s.releaseDiv, r.bpm) : s.releaseMs;
        const std::vector<std::pair<juce::String, juce::String>> rows {
            { "Analysed", juce::String (r.seconds, 1) + " s, " + juce::String (r.hits) + " hits" },
            { "Tempo", juce::String (r.bpm, 1) + " BPM" + (r.bpmFromHost ? " (host)" : " (from hits)") },
            { "Hit spacing", fmtMs (r.spacingMs) },
            { "Kick decay (-20 dB)", fmtMs (r.kickDecayMs) },
            { "Threshold", juce::String (s.thresholdDb, 1) + " dB" },
            { "Attack / hold", fmtMs (s.attackMs) + " / " + fmtMs (s.holdMs) },
            { "Release", fmtMs (releaseMs) + (s.sync ? " (synced)" : "") },
            { "Depth / curve", "-" + juce::String (s.depthDb, 1) + " dB / " + juce::String (s.curve, 2) },
            { "Masking left", juce::String (juce::roundToInt (r.overlapBefore * 100.0)) + "% \xe2\x86\x92 " + juce::String (juce::roundToInt (r.overlapAfter * 100.0)) + "%" },
            { "Main level lost", juce::String (r.lossBeforeDb, 1) + " \xe2\x86\x92 " + juce::String (r.lossAfterDb, 1) + " dB" },
            { "Cost", juce::String (r.costBefore, 3) + " \xe2\x86\x92 " + juce::String (r.costAfter, 3) },
        };
        const auto rowH = juce::jlimit (15.0f, 22.0f, area.getHeight() / (float) rows.size());
        for (const auto& [k, v] : rows)
        {
            auto row = area.removeFromTop (rowH);
            g.setFont (font (11.0f));
            g.setColour (Palette::textMuted);
            g.drawText (k, row.removeFromLeft (row.getWidth() * 0.48f), juce::Justification::centredLeft, true);
            g.setColour (Palette::textPrimary);
            g.drawText (v, row, juce::Justification::centredLeft, true);
        }
    }

    // ---- ScanView ------------------------------------------------------------------------------

    ScanView::ScanView() : Panel ("Release scan")
    {
        legend = { { "cost", Palette::dynamic }, { "learned", Palette::accent } };
    }

    void ScanView::setResult (std::shared_ptr<const dsp::LearnResult> r)
    {
        if (r != result)
        {
            result = std::move (r);
            repaint();
        }
    }

    void ScanView::paintContent (juce::Graphics& g, juce::Rectangle<float> area)
    {
        g.setColour (Palette::background.withAlpha (0.55f));
        g.fillRoundedRectangle (area, 4.0f);
        auto plot = area.reduced (8.0f).withTrimmedBottom (12.0f);
        if (result == nullptr || ! result->ok || result->scanReleaseMs.size() < 2)
            return;
        const auto& ms = result->scanReleaseMs;
        const auto& cost = result->scanCost;
        const auto lo = std::log (ms.front()), hi = std::log (ms.back());
        auto cMin = *std::min_element (cost.begin(), cost.end()), cMax = *std::max_element (cost.begin(), cost.end());
        if (cMax - cMin < 1.0e-4f)
            cMax = cMin + 1.0e-4f;
        const auto xOf = [&] (float v) { return plot.getX() + (std::log (v) - lo) / (hi - lo) * plot.getWidth(); };
        const auto yOf = [&] (float c) { return juce::jmap (c, cMax, cMin, plot.getY(), plot.getBottom() - 4.0f); };

        g.setFont (font (9.5f));
        for (float t : { 20.0f, 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f })
        {
            if (t < ms.front() || t > ms.back())
                continue;
            g.setColour (Palette::grid);
            g.fillRect (juce::Rectangle<float> (xOf (t), plot.getY(), 1.0f, plot.getHeight()));
            g.setColour (Palette::textMuted);
            g.drawText (juce::String ((int) t) + " ms", juce::Rectangle<float> (xOf (t) - 24.0f, plot.getBottom() + 1.0f, 48.0f, 12.0f),
                        juce::Justification::centred, false);
        }
        juce::Path p;
        for (size_t i = 0; i < ms.size(); ++i)
        {
            const juce::Point<float> pt (xOf (ms[i]), yOf (cost[i]));
            if (i == 0) p.startNewSubPath (pt); else p.lineTo (pt);
        }
        g.setColour (Palette::dynamic);
        g.strokePath (p, juce::PathStrokeType (1.8f));

        const auto& s = result->settings;
        const float learned = s.sync ? (float) dsp::divisionMs (s.releaseDiv, result->bpm) : s.releaseMs;
        if (learned >= ms.front() && learned <= ms.back())
        {
            const auto x = xOf (learned);
            g.setColour (Palette::accent);
            g.fillRect (juce::Rectangle<float> (x - 1.0f, plot.getY(), 2.0f, plot.getHeight()));
        }
    }
}
