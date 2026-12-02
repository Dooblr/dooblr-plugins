#include "Views.h"
#include "Theme.h"
#include "../PluginProcessor.h"

namespace dooblr303::ui
{
    // ------------------------------------------------------------------ KeyButton

    KeyButton::KeyButton (juce::String c) : caption (std::move (c))
    {
        setRepaintsOnMouseActivity (true);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setTitle (caption);
    }

    void KeyButton::paint (juce::Graphics& g)
    {
        const auto r = getLocalBounds().toFloat().reduced (1.0f);
        const bool isLit = lit != nullptr && lit();
        const bool isDim = dimmed != nullptr && dimmed();
        const bool hot = isMouseOver() && ! down;
        const auto base = blackKey ? Palette::background : Palette::panelRaised;

        g.setColour (isLit ? litColour.withAlpha (hot || down ? 1.0f : 0.9f)
                           : (down ? Palette::divider : (hot ? base.brighter (0.15f) : base)));
        g.fillRoundedRectangle (r, 4.0f);
        g.setColour (isLit ? litColour : (blackKey ? Palette::divider.brighter (0.4f) : Palette::divider));
        g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 1.0f);

        const auto text = faceText.isNotEmpty() ? faceText : caption;
        if (text.isEmpty())
            return;

        const float alpha = isDim ? 0.45f : 1.0f;
        g.setColour ((isLit ? Palette::background : (hot || down ? Palette::textPrimary : Palette::textPrimary.withAlpha (0.85f)))
                         .withMultipliedAlpha (alpha));
        g.setFont (juce::FontOptions (juce::jlimit (11.0f, 14.0f, r.getHeight() * 0.42f), juce::Font::bold));
        g.drawFittedText (text, r.reduced (3.0f, 1.0f).toNearestInt(), juce::Justification::centred, 1, 0.7f);
    }

    void KeyButton::mouseDown (const juce::MouseEvent&)
    {
        down = true;
        repaint();
        if (onPress) onPress();
    }

    void KeyButton::mouseUp (const juce::MouseEvent&)
    {
        down = false;
        repaint();
        if (onRelease) onRelease();
    }

    // ------------------------------------------------------------------ SegmentedSwitch

    SegmentedSwitch::SegmentedSwitch (juce::RangedAudioParameter& parameter, juce::StringArray l, juce::Colour c)
        : labels (std::move (l)), colour (c)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setWantsKeyboardFocus (true);
        setTitle (parameter.getName (64));
        setDescription (labels.joinIntoString (" / "));
        setTooltip (parameter.getName (64));
        attachment = std::make_unique<juce::ParameterAttachment> (parameter, [this] (float v)
        {
            selected = juce::jlimit (0, juce::jmax (0, labels.size() - 1), juce::roundToInt (v));
            repaint();
        });
        attachment->sendInitialUpdate();
    }

    void SegmentedSwitch::select (int index)
    {
        index = juce::jlimit (0, juce::jmax (0, labels.size() - 1), index);
        if (index == selected)
            return;
        selected = index;
        attachment->setValueAsCompleteGesture ((float) index);
        repaint();
    }

    juce::Rectangle<float> SegmentedSwitch::segmentBounds (int index) const
    {
        auto track = getLocalBounds().toFloat().reduced (0.5f).reduced (3.0f);
        const float w = track.getWidth() / (float) juce::jmax (1, labels.size());
        return { track.getX() + w * (float) index, track.getY(), w, track.getHeight() };
    }

    int SegmentedSwitch::segmentAt (juce::Point<float> p) const
    {
        for (int i = 0; i < labels.size(); ++i)
            if (segmentBounds (i).expanded (0.0f, 4.0f).contains (p))
                return i;
        return -1;
    }

    void SegmentedSwitch::paint (juce::Graphics& g)
    {
        const auto track = getLocalBounds().toFloat().reduced (0.5f);
        const float radius = juce::jmin (8.0f, 0.3f * track.getHeight());
        g.setColour (Palette::background);
        g.fillRoundedRectangle (track, radius);
        g.setColour (hasKeyboardFocus (true) ? colour.withAlpha (0.9f) : Palette::grid.brighter (0.35f));
        g.drawRoundedRectangle (track, radius, 1.0f);

        g.setFont (juce::FontOptions (juce::jlimit (11.0f, 15.0f, 0.4f * track.getHeight()), juce::Font::bold));
        for (int i = 0; i < labels.size(); ++i)
        {
            const auto seg = segmentBounds (i);
            const bool active = i == selected;
            const bool hot = i == hover && (pressed < 0 || pressed == i);
            if (active)
            {
                g.setColour (colour.withAlpha (hot ? 1.0f : 0.92f));
                g.fillRoundedRectangle (seg, juce::jmax (1.0f, radius - 2.0f));
            }
            else if (hot)
            {
                g.setColour (colour.withAlpha (pressed == i ? 0.30f : 0.16f));
                g.fillRoundedRectangle (seg, juce::jmax (1.0f, radius - 2.0f));
            }
            g.setColour (active ? Palette::background : (hot ? Palette::textPrimary : Palette::textMuted.withAlpha (0.7f)));
            g.drawFittedText (labels[i], seg.reduced (2.0f, 0.0f).toNearestInt(), juce::Justification::centred, 1, 0.7f);
        }
    }

    void SegmentedSwitch::mouseMove (const juce::MouseEvent& e)
    {
        const int h = segmentAt (e.position);
        if (h != hover) { hover = h; repaint(); }
    }

    void SegmentedSwitch::mouseExit (const juce::MouseEvent&)
    {
        if (pressed >= 0) return;
        hover = -1;
        repaint();
    }

    void SegmentedSwitch::mouseDown (const juce::MouseEvent& e)
    {
        pressed = segmentAt (e.position);
        hover = pressed;
        repaint();
    }

    void SegmentedSwitch::mouseUp (const juce::MouseEvent& e)
    {
        const int was = pressed;
        pressed = -1;
        hover = segmentAt (e.position);
        if (was >= 0 && was == hover)
            select (was);
        repaint();
    }

    bool SegmentedSwitch::keyPressed (const juce::KeyPress& k)
    {
        if (k == juce::KeyPress::leftKey)  { select (selected - 1); return true; }
        if (k == juce::KeyPress::rightKey) { select (selected + 1); return true; }
        if ((k == juce::KeyPress::spaceKey || k == juce::KeyPress::returnKey) && labels.size() == 2)
        {
            select (1 - selected);
            return true;
        }
        return false;
    }

    // ------------------------------------------------------------------ StepGrid

    StepGrid::StepGrid (Dooblr303Processor& p) : processor (p)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setTitle ("Step sequencer");
    }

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
        auto r = getLocalBounds().toFloat().reduced (2.0f);
        r.removeFromLeft (labelWidth());
        const float w = r.getWidth() / (float) seq::numSteps;
        const float h = r.getHeight() / (float) numRows;
        return { r.getX() + w * (float) step, r.getY() + h * (float) row, w, h };
    }

    int StepGrid::columnAt (float x) const
    {
        auto r = getLocalBounds().toFloat().reduced (2.0f);
        r.removeFromLeft (labelWidth());
        if (x < r.getX() || x >= r.getRight()) return -1;
        return juce::jlimit (0, seq::numSteps - 1, (int) ((x - r.getX()) / (r.getWidth() / (float) seq::numSteps)));
    }

    int StepGrid::rowAt (float y) const
    {
        auto r = getLocalBounds().toFloat().reduced (2.0f);
        if (y < r.getY() || y >= r.getBottom()) return -1;
        return juce::jlimit (0, numRows - 1, (int) ((y - r.getY()) / (r.getHeight() / (float) numRows)));
    }

    void StepGrid::paint (juce::Graphics& g)
    {
        const int pat = processor.getCurrentPatternIndex();
        const int length = processor.patterns.getLength (pat);
        const int playing = processor.isSequencerRunning() ? processor.getPlayingStep() : -1;
        const auto all = getLocalBounds().toFloat().reduced (2.0f);

        // Row labels (uppercase, 10 pt, muted)
        auto labels = all.withWidth (labelWidth());
        const float rowH = labels.getHeight() / (float) numRows;
        g.setFont (juce::FontOptions (juce::jmin (10.5f, rowH * 0.5f)));
        g.setColour (Palette::textMuted);
        for (int row = 0; row < numRows; ++row)
            g.drawText (rowName (row), labels.withY (labels.getY() + rowH * (float) row).withHeight (rowH).reduced (4.0f, 0.0f),
                        juce::Justification::centredLeft);

        for (int i = 0; i < seq::numSteps; ++i)
        {
            const auto s = processor.patterns.get (pat, i);
            const bool active = i < length;
            const float alpha = active ? 1.0f : 0.35f;
            const auto col = cell (i, 0).getUnion (cell (i, numRows - 1)).reduced (2.0f, 0.0f);

            // Column body (below the step number)
            g.setColour (Palette::panelRaised.withAlpha (alpha));
            g.fillRoundedRectangle (col.withTrimmedTop (cell (i, 0).getHeight()), 4.0f);

            // Step number; the playing step lights up
            auto head = cell (i, 0).reduced (2.0f, 2.0f);
            if (i == playing)
            {
                g.setColour (Palette::accent.withAlpha (0.9f));
                g.fillRoundedRectangle (head, 3.0f);
            }
            g.setColour (i == playing ? Palette::background : Palette::textMuted.withAlpha (alpha));
            g.setFont (juce::FontOptions (juce::jmin (12.0f, head.getHeight() * 0.7f), juce::Font::bold));
            g.drawText (juce::String (i + 1), head, juce::Justification::centred);

            const bool rest = s.time == seq::Time::rest, tie = s.time == seq::Time::tie;
            g.setColour (Palette::textPrimary.withAlpha (alpha * (rest || tie ? 0.35f : 1.0f)));
            g.setFont (juce::FontOptions (juce::jmin (14.0f, cell (i, 1).getHeight() * 0.6f), juce::Font::bold));
            g.drawText (noteName (s.note), cell (i, 1), juce::Justification::centred);

            g.setFont (juce::FontOptions (juce::jmin (10.5f, cell (i, 2).getHeight() * 0.5f), juce::Font::bold));
            g.setColour ((s.octave != 0 ? Palette::textPrimary : Palette::textMuted).withAlpha (alpha * (s.octave != 0 ? 1.0f : 0.6f)));
            g.drawText (s.octave > 0 ? "UP" : (s.octave < 0 ? "DOWN" : "-"), cell (i, 2), juce::Justification::centred);

            // Accent and slide flags: a filled dot when set, an empty ring when not
            const auto flag = [&] (int row, bool on, juce::Colour colour)
            {
                const auto c = cell (i, row).getCentre();
                const float rad = juce::jmin (5.0f, cell (i, row).getHeight() * 0.22f);
                if (on && active)
                {
                    g.setColour (colour);
                    g.fillEllipse (juce::Rectangle<float> (rad * 2.0f, rad * 2.0f).withCentre (c));
                }
                else
                {
                    g.setColour (Palette::divider.withAlpha (alpha));
                    g.drawEllipse (juce::Rectangle<float> (rad * 2.0f, rad * 2.0f).withCentre (c), 1.0f);
                }
            };
            flag (3, s.accent, Palette::dynamic);
            flag (4, s.slide, bandColour (0));

            g.setFont (juce::FontOptions (juce::jmin (10.5f, cell (i, 5).getHeight() * 0.5f), juce::Font::bold));
            g.setColour ((rest ? Palette::textMuted : (tie ? Palette::spectrum : Palette::textPrimary)).withAlpha (alpha * (rest ? 0.7f : 1.0f)));
            g.drawText (rest ? "REST" : (tie ? "TIE" : "NOTE"), cell (i, 5), juce::Justification::centred);

            if (i == selected)
            {
                g.setColour (Palette::accent);
                g.drawRoundedRectangle (col.reduced (0.5f), 4.0f, 1.5f);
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
