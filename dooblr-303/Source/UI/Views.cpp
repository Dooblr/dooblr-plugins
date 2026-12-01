#include "Views.h"
#include "Theme.h"
#include "../PluginProcessor.h"

namespace dooblr303::ui
{
    PanelKey::PanelKey (juce::String c, bool dark) : caption (std::move (c)), darkCaption (dark)
    {
        setRepaintsOnMouseActivity (true);
    }

    void PanelKey::paint (juce::Graphics& g)
    {
        auto r = getLocalBounds().toFloat();
        const bool isDim = dimmed != nullptr && dimmed();
        const float captionH = caption.isEmpty() ? 0.0f : std::min (16.0f, r.getHeight() * 0.2f);
        if (captionH > 0.0f)
        {
            auto cr = r.removeFromTop (captionH);
            g.setColour (darkCaption ? captionColour : Palette::ink);
            g.setFont (panelFont (std::min (12.0f, captionH * 0.85f), true));
            g.drawFittedText (caption, cr.toNearestInt(), juce::Justification::centred, 1, 0.6f);
        }
        if (ledOn != nullptr)
        {
            const float ledH = std::min (14.0f, r.getHeight() * 0.22f);
            auto lr = r.removeFromTop (ledH);
            drawLed (g, lr.getCentre(), std::min (3.6f, ledH * 0.3f), ledOn());
        }
        auto face = r.reduced (std::max (2.0f, r.getWidth() * 0.12f), 2.0f);
        drawPanelKey (g, face, down, isMouseOver(), isDim);
        if (faceText.isNotEmpty())
        {
            g.setColour (Palette::ink.withAlpha (isDim ? 0.45f : 0.85f));
            g.setFont (panelFont (std::min (13.0f, face.getHeight() * 0.32f), true));
            g.drawFittedText (faceText, face.reduced (2.0f).toNearestInt(), juce::Justification::centred, 2, 0.6f);
        }
    }

    void PanelKey::mouseDown (const juce::MouseEvent&)
    {
        down = true;
        repaint();
        if (onPress) onPress();
    }

    void PanelKey::mouseUp (const juce::MouseEvent&)
    {
        down = false;
        repaint();
        if (onRelease) onRelease();
    }

    // ------------------------------------------------------------------ StepGrid

    StepGrid::StepGrid (Dooblr303Processor& p) : processor (p) {}

    const char* StepGrid::rowName (int row) noexcept
    {
        static const char* names[numRows] { "STEP", "PITCH", "OCTAVE", "ACCENT", "SLIDE", "TIME" };
        return names[juce::jlimit (0, numRows - 1, row)];
    }

    juce::String StepGrid::noteName (int note)
    {
        static const char* n[13] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B", "C'" };
        return n[juce::jlimit (0, 12, note)];
    }

    void StepGrid::setSelected (int step)
    {
        selected = juce::jlimit (0, seq::numSteps - 1, step);
        repaint();
        if (onSelect) onSelect (selected);
    }

    juce::Rectangle<float> StepGrid::cell (int step, int row) const
    {
        auto r = getLocalBounds().toFloat().reduced (6.0f);
        r.removeFromLeft (labelWidth());
        const float w = r.getWidth() / (float) seq::numSteps;
        const float h = r.getHeight() / (float) numRows;
        return { r.getX() + w * (float) step, r.getY() + h * (float) row, w, h };
    }

    int StepGrid::columnAt (float x) const
    {
        auto r = getLocalBounds().toFloat().reduced (6.0f);
        r.removeFromLeft (labelWidth());
        if (x < r.getX() || x >= r.getRight()) return -1;
        return juce::jlimit (0, seq::numSteps - 1, (int) ((x - r.getX()) / (r.getWidth() / (float) seq::numSteps)));
    }

    int StepGrid::rowAt (float y) const
    {
        auto r = getLocalBounds().toFloat().reduced (6.0f);
        if (y < r.getY() || y >= r.getBottom()) return -1;
        return juce::jlimit (0, numRows - 1, (int) ((y - r.getY()) / (r.getHeight() / (float) numRows)));
    }

    void StepGrid::paint (juce::Graphics& g)
    {
        const int pat = processor.getCurrentPatternIndex();
        const int length = processor.patterns.getLength (pat);
        const int playing = processor.isSequencerRunning() ? processor.getPlayingStep() : -1;
        auto all = getLocalBounds().toFloat();

        g.setColour (Palette::frame);
        g.fillRoundedRectangle (all, 5.0f);

        // Row labels
        auto labels = all.reduced (6.0f).removeFromLeft (labelWidth());
        const float rowH = labels.getHeight() / (float) numRows;
        g.setFont (panelFont (std::min (11.5f, rowH * 0.6f), true));
        for (int row = 0; row < numRows; ++row)
        {
            g.setColour (row == 0 ? Palette::orange : juce::Colours::white.withAlpha (0.85f));
            g.drawText (row == 0 ? "PATTERN " + juce::String (pat + 1) : juce::String (rowName (row)),
                        labels.withY (labels.getY() + rowH * (float) row).withHeight (rowH).reduced (4.0f, 0.0f),
                        juce::Justification::centredLeft);
        }

        for (int i = 0; i < seq::numSteps; ++i)
        {
            const auto s = processor.patterns.get (pat, i);
            const bool active = i < length;
            const float alpha = active ? 1.0f : 0.35f;
            const auto col = cell (i, 0).getUnion (cell (i, numRows - 1)).reduced (1.5f, 0.0f);

            // Column background
            g.setColour (Palette::keyFace.withAlpha (0.92f * alpha));
            g.fillRoundedRectangle (col.withTrimmedTop (cell (i, 0).getHeight()), 2.0f);

            // Header: step number + play LED
            auto head = cell (i, 0);
            g.setColour (Palette::orange.withAlpha (alpha));
            g.setFont (panelFont (std::min (12.0f, head.getHeight() * 0.62f), true));
            g.drawText (juce::String (i + 1), head.withTrimmedRight (head.getWidth() * 0.45f), juce::Justification::centredRight);
            drawLed (g, { head.getRight() - head.getWidth() * 0.25f, head.getCentreY() }, std::min (3.4f, head.getHeight() * 0.2f), i == playing);

            const bool rest = s.time == seq::Time::rest, tie = s.time == seq::Time::tie;
            g.setColour (Palette::ink.withAlpha (alpha * (rest || tie ? 0.35f : 1.0f)));
            g.setFont (panelFont (std::min (14.0f, cell (i, 1).getHeight() * 0.72f), true));
            g.drawText (noteName (s.note), cell (i, 1), juce::Justification::centred);

            g.setColour (Palette::ink.withAlpha (alpha));
            g.setFont (panelFont (std::min (11.0f, cell (i, 2).getHeight() * 0.62f), true));
            g.drawText (s.octave > 0 ? "UP" : (s.octave < 0 ? "DOWN" : "-"), cell (i, 2), juce::Justification::centred);

            drawLed (g, cell (i, 3).getCentre(), std::min (3.8f, cell (i, 3).getHeight() * 0.24f), s.accent && active);
            drawLed (g, cell (i, 4).getCentre(), std::min (3.8f, cell (i, 4).getHeight() * 0.24f), s.slide && active);

            g.setColour (Palette::ink.withAlpha (alpha));
            g.drawText (rest ? "REST" : (tie ? "TIE" : "NOTE"), cell (i, 5), juce::Justification::centred);

            if (i == selected)
            {
                g.setColour (Palette::selection);
                g.drawRoundedRectangle (col.reduced (0.5f), 3.0f, 2.0f);
            }
        }
    }

    void StepGrid::clickCell (int step, int row)
    {
        if (step < 0) return;
        const int pat = processor.getCurrentPatternIndex();
        auto s = processor.patterns.get (pat, step);
        switch (row)
        {
            case 2: s.octave = s.octave == 0 ? 1 : (s.octave > 0 ? -1 : 0); break;
            case 3: s.accent = ! s.accent; break;
            case 4: s.slide = ! s.slide; break;
            case 5: s.time = s.time == seq::Time::note ? seq::Time::tie : (s.time == seq::Time::tie ? seq::Time::rest : seq::Time::note); break;
            default: break;
        }
        processor.patterns.set (pat, step, s);
        setSelected (step);
        if (row >= 2 && onEdit) onEdit();
    }

    void StepGrid::nudgePitch (int step, int delta)
    {
        const int pat = processor.getCurrentPatternIndex();
        auto s = processor.patterns.get (pat, step);
        s.note = juce::jlimit (0, 12, s.note + delta);
        if (s.time == seq::Time::rest) s.time = seq::Time::note;
        processor.patterns.set (pat, step, s);
        repaint();
        if (onEdit) onEdit();
    }

    void StepGrid::mouseDown (const juce::MouseEvent& e)
    {
        const int step = columnAt (e.position.x), row = rowAt (e.position.y);
        dragStep = (row == 1) ? step : -1;
        dragAccumulator = 0.0f;
        lastDragY = e.getPosition().y;
        if (step >= 0) clickCell (step, row);
    }

    void StepGrid::mouseDrag (const juce::MouseEvent& e)
    {
        if (dragStep < 0) return;
        dragAccumulator += (float) (lastDragY - e.getPosition().y);
        lastDragY = e.getPosition().y;
        while (dragAccumulator >= 8.0f) { nudgePitch (dragStep, 1); dragAccumulator -= 8.0f; }
        while (dragAccumulator <= -8.0f) { nudgePitch (dragStep, -1); dragAccumulator += 8.0f; }
    }

    void StepGrid::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
    {
        const int step = columnAt (e.position.x);
        if (step < 0 || rowAt (e.position.y) != 1 || w.deltaY == 0.0f) return;
        nudgePitch (step, w.deltaY > 0.0f ? 1 : -1);
    }
}
