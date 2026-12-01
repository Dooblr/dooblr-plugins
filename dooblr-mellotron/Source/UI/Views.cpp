#include "Views.h"

#include <algorithm>

namespace dooblrmellotron::ui
{
    // ---------------------------------------------------------------- KeyTapeView

    bool KeyTapeView::isBlack (int note) noexcept
    {
        const int pc = ((note % 12) + 12) % 12;
        return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
    }

    void KeyTapeView::setData (Data d)
    {
        data = std::move (d);
        repaint();
    }

    juce::Rectangle<float> KeyTapeView::keyBounds (int note) const
    {
        const auto area = getLocalBounds().toFloat().reduced (8.0f, 8.0f);
        if (data.notes.isEmpty())
            return {};
        int whites = 0;
        for (int n = data.notes.getStart(); n < data.notes.getEnd(); ++n)
            whites += isBlack (n) ? 0 : 1;
        const float whiteW = area.getWidth() / (float) std::max (1, whites);
        int whiteIndex = 0;
        for (int n = data.notes.getStart(); n < note; ++n)
            whiteIndex += isBlack (n) ? 0 : 1;
        const float x = area.getX() + (float) whiteIndex * whiteW;
        if (isBlack (note))
            return { x - whiteW * 0.32f, area.getY(), whiteW * 0.64f, area.getHeight() };
        return { x, area.getY(), whiteW, area.getHeight() };
    }

    void KeyTapeView::paint (juce::Graphics& g)
    {
        const auto bounds = getLocalBounds().toFloat();
        g.setColour (Palette::panel);
        g.fillRoundedRectangle (bounds, 6.0f);
        if (data.notes.isEmpty())
            return;

        const auto area = bounds.reduced (8.0f, 8.0f);
        const float keyH = juce::jlimit (36.0f, 120.0f, area.getHeight() * 0.30f);
        const float keyTop = area.getBottom() - keyH;
        const float tapeTop = area.getY() + 4.0f, tapeBottom = keyTop - 8.0f;

        // Tape strips: for each sounding voice, the full tape length as a faint frame above its key and
        // the tape left on it filled in the instrument's colour.
        g.setColour (Palette::divider);
        g.drawHorizontalLine ((int) tapeBottom, area.getX(), area.getRight());
        for (const auto& v : data.voices)
        {
            if (v.note < data.notes.getStart() || v.note >= data.notes.getEnd())
                continue;
            const auto k = keyBounds (v.note);
            const float w = std::max (3.0f, (isBlack (v.note) ? k.getWidth() : k.getWidth() * 0.64f) * 0.8f);
            const auto frame = juce::Rectangle<float> (k.getCentreX() - w * 0.5f, tapeTop, w, tapeBottom - tapeTop);
            g.setColour (Palette::grid.brighter (0.15f));
            g.fillRoundedRectangle (frame, 2.0f);
            const float left = juce::jlimit (0.0f, 1.0f, 1.0f - v.progress);
            const auto strip = frame.withTop (tapeBottom - frame.getHeight() * left);
            g.setColour (bandColour (std::max (0, v.instrument)).withAlpha (0.25f + 0.65f * juce::jlimit (0.0f, 1.0f, v.level)));
            g.fillRoundedRectangle (strip, 2.0f);
        }

        // Keyboard: white keys, then black keys on top.
        const auto litFor = [this] (int note)
        {
            float lit = 0.0f;
            for (const auto& v : data.voices)
                if (v.note == note)
                    lit = std::max (lit, v.held ? 1.0f : 0.5f * v.level);
            return lit;
        };
        const auto sampled = [this] (int note) { return std::find (data.sampledNotes.begin(), data.sampledNotes.end(), note) != data.sampledNotes.end(); };

        for (int pass = 0; pass < 2; ++pass)
        {
            for (int n = data.notes.getStart(); n < data.notes.getEnd(); ++n)
            {
                const bool black = isBlack (n);
                if (black != (pass == 1))
                    continue;
                auto k = keyBounds (n).withTop (keyTop);
                if (black)
                    k = k.withHeight (keyH * 0.62f);
                k = k.reduced (black ? 0.0f : 1.0f, 0.0f);
                const auto base = black ? Palette::background : Palette::textPrimary.withAlpha (0.85f);
                g.setColour (base.interpolatedWith (Palette::accent, litFor (n) * 0.85f));
                g.fillRoundedRectangle (k, 2.0f);
                if (sampled (n))
                {
                    g.setColour (black ? Palette::textMuted : Palette::panelRaised);
                    g.fillEllipse (juce::Rectangle<float> (4.0f, 4.0f).withCentre ({ k.getCentreX(), k.getBottom() - 7.0f }));
                }
            }
        }
    }

    // ---------------------------------------------------------------- MessagePanel

    MessagePanel::MessagePanel()
    {
        title.setFont (juce::Font (juce::FontOptions (17.0f, juce::Font::bold)));
        title.setJustificationType (juce::Justification::centredLeft);
        body.setFont (juce::Font (juce::FontOptions (12.5f)));
        body.setColour (juce::Label::textColourId, Palette::textPrimary);
        body.setJustificationType (juce::Justification::topLeft);
        title.setComponentID ("messageTitle");
        body.setComponentID ("messageBody");
        rescan.setComponentID ("rescan");
        rescan.setColour (juce::TextButton::buttonColourId, Palette::accent.withAlpha (0.30f));
        rescan.setColour (juce::TextButton::textColourOffId, Palette::textPrimary);
        rescan.setTooltip ("Look for the sample library again (after copying or moving it)");
        rescan.onClick = [this] { if (onRescan) onRescan(); };
        addAndMakeVisible (title);
        addAndMakeVisible (body);
        addChildComponent (rescan);
    }

    void MessagePanel::setMessage (const juce::String& t, const juce::String& b, juce::Colour titleColour, bool showRescan)
    {
        title.setText (t, juce::dontSendNotification);
        title.setColour (juce::Label::textColourId, titleColour);
        body.setText (b, juce::dontSendNotification);
        rescan.setVisible (showRescan);
    }

    void MessagePanel::resized()
    {
        auto r = getLocalBounds().reduced (18, 14);
        title.setBounds (r.removeFromTop (28));
        r.removeFromTop (6);
        if (rescan.isVisible())
            rescan.setBounds (r.removeFromBottom (30).removeFromLeft (120));
        body.setBounds (r);
    }

    void MessagePanel::paint (juce::Graphics& g)
    {
        g.setColour (Palette::panel);
        g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);
    }

    // ---------------------------------------------------------------- LibraryView

    void LibraryView::setData (Data d)
    {
        data = std::move (d);
        repaint();
    }

    void LibraryView::paint (juce::Graphics& g)
    {
        auto r = getLocalBounds();
        g.setColour (Palette::panel);
        g.fillRoundedRectangle (r.toFloat(), 6.0f);
        r = r.reduced (12, 8);

        g.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::bold)));
        g.setColour (Palette::textMuted);
        g.drawText ("SAMPLE LIBRARY", r.removeFromTop (22), juce::Justification::centredLeft);
        g.setFont (juce::Font (juce::FontOptions (11.5f)));
        g.setColour (Palette::textPrimary);
        g.drawFittedText (data.location, r.removeFromTop (34), juce::Justification::topLeft, 2, 0.8f);
        r.removeFromTop (4);

        const int w = r.getWidth();
        const int cName = w * 30 / 100, cState = w * 20 / 100, cNotes = w * 14 / 100, cLen = w * 22 / 100;
        const auto header = r.removeFromTop (20);
        g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
        g.setColour (Palette::textMuted);
        auto h = header;
        g.drawText ("INSTRUMENT", h.removeFromLeft (cName), juce::Justification::centredLeft);
        g.drawText ("STATE", h.removeFromLeft (cState), juce::Justification::centredLeft);
        g.drawText ("NOTES", h.removeFromLeft (cNotes), juce::Justification::centredLeft);
        g.drawText ("TAPE LENGTH", h.removeFromLeft (cLen), juce::Justification::centredLeft);
        g.drawText ("MEMORY", h, juce::Justification::centredRight);

        const int rowH = juce::jlimit (16, 30, (r.getHeight() - 24) / std::max (1, (int) data.rows.size()));
        g.setFont (juce::Font (juce::FontOptions (12.0f)));
        for (const auto& row : data.rows)
        {
            auto line = r.removeFromTop (rowH);
            if (row.selected)
            {
                g.setColour (Palette::accent.withAlpha (0.15f));
                g.fillRoundedRectangle (line.toFloat(), 3.0f);
            }
            g.setColour (Palette::textPrimary);
            g.drawText (row.name, line.removeFromLeft (cName).withTrimmedLeft (4), juce::Justification::centredLeft);
            g.setColour (row.stateColour);
            g.drawText (row.state, line.removeFromLeft (cState), juce::Justification::centredLeft);
            g.setColour (Palette::textPrimary);
            g.drawText (row.notes > 0 ? juce::String (row.notes) : juce::String ("-"), line.removeFromLeft (cNotes), juce::Justification::centredLeft);
            g.drawText (row.notes > 0 ? juce::String (row.minSeconds, 1) + " - " + juce::String (row.maxSeconds, 1) + " s" : juce::String ("-"),
                        line.removeFromLeft (cLen), juce::Justification::centredLeft);
            g.drawText (row.notes > 0 ? juce::String (row.megabytes, 1) + " MB" : juce::String ("-"), line.withTrimmedRight (4), juce::Justification::centredRight);
        }
        r.removeFromTop (4);
        g.setColour (Palette::textMuted);
        g.drawText (data.totals, r.removeFromTop (20), juce::Justification::centredLeft);
    }
}
