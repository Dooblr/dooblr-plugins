#include "Theme.h"

namespace dooblr303::ui
{
    juce::Font panelFont (float height, bool bold)
    {
        return juce::Font (juce::FontOptions ("Helvetica Neue", height, bold ? juce::Font::bold : juce::Font::plain));
    }

    void drawLed (juce::Graphics& g, juce::Point<float> c, float r, bool on)
    {
        if (on)
        {
            g.setColour (Palette::ledOn.withAlpha (0.28f));
            g.fillEllipse (juce::Rectangle<float> (r * 4.4f, r * 4.4f).withCentre (c));
        }
        g.setColour (on ? Palette::ledOn : Palette::ledOff);
        g.fillEllipse (juce::Rectangle<float> (r * 2.0f, r * 2.0f).withCentre (c));
        g.setColour (juce::Colours::white.withAlpha (on ? 0.6f : 0.15f));
        g.fillEllipse (juce::Rectangle<float> (r * 0.7f, r * 0.7f).withCentre (c.translated (-r * 0.3f, -r * 0.3f)));
    }

    void drawPanelKey (juce::Graphics& g, juce::Rectangle<float> r, bool down, bool highlighted, bool dimmed)
    {
        g.setColour (juce::Colours::black.withAlpha (0.45f));
        g.fillRoundedRectangle (r.translated (0.0f, down ? 0.5f : 1.5f), 2.5f);
        auto face = r.translated (0.0f, down ? 1.0f : 0.0f);
        juce::ColourGradient grad (Palette::keyFace.brighter (highlighted ? 0.12f : 0.05f), face.getX(), face.getY(),
                                   Palette::keyShadow, face.getX(), face.getBottom(), false);
        grad.addColour (0.55, Palette::keyFace);
        g.setGradientFill (grad);
        g.fillRoundedRectangle (face, 2.5f);
        g.setColour (Palette::ink.withAlpha (0.55f));
        g.drawRoundedRectangle (face, 2.5f, 1.0f);
        if (dimmed)
        {
            g.setColour (Palette::frame.withAlpha (0.35f));
            g.fillRoundedRectangle (face, 2.5f);
        }
    }

    PanelLookAndFeel::PanelLookAndFeel()
    {
        setColour (juce::Slider::textBoxTextColourId, Palette::ink);
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        setColour (juce::Label::textColourId, Palette::ink);
        setColour (juce::ComboBox::backgroundColourId, Palette::keyFace);
        setColour (juce::ComboBox::textColourId, Palette::ink);
        setColour (juce::ComboBox::outlineColourId, Palette::panelLine);
        setColour (juce::ComboBox::arrowColourId, Palette::ink);
        setColour (juce::PopupMenu::backgroundColourId, Palette::panelTop);
        setColour (juce::PopupMenu::textColourId, Palette::ink);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, Palette::frame);
        setColour (juce::PopupMenu::highlightedTextColourId, juce::Colours::white);
        setColour (juce::TextButton::textColourOffId, Palette::ink);
        setColour (juce::TextButton::textColourOnId, Palette::ink);
        setColour (juce::ToggleButton::textColourId, Palette::ink);
    }

    void PanelLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float pos,
                                             float startAngle, float endAngle, juce::Slider& slider)
    {
        const auto bounds = juce::Rectangle<int> (x, y, width, height).toFloat();
        const float size = std::min (bounds.getWidth(), bounds.getHeight());
        const auto c = bounds.getCentre();
        const float rOuter = size * 0.5f;
        const bool selector = (bool) slider.getProperties().getWithDefault ("selector", false);
        const float angle = startAngle + pos * (endAngle - startAngle);

        // Tick marks around the knob
        const int ticks = selector ? (int) slider.getProperties().getWithDefault ("positions", 8) : 11;
        g.setColour (Palette::ink);
        for (int i = 0; i < ticks; ++i)
        {
            const float a = startAngle + (endAngle - startAngle) * (float) i / (float) (ticks - 1);
            const auto p1 = c.getPointOnCircumference (rOuter * 0.86f, a);
            const auto p2 = c.getPointOnCircumference (rOuter * 0.99f, a);
            g.drawLine ({ p1, p2 }, i == 0 || i == ticks - 1 ? 1.6f : 1.1f);
        }

        // Knurled skirt
        const float rSkirt = rOuter * 0.8f;
        g.setColour (juce::Colours::black.withAlpha (0.35f));
        g.fillEllipse (juce::Rectangle<float> (rSkirt * 2.0f, rSkirt * 2.0f).withCentre (c.translated (0.0f, 2.0f)));
        g.setColour (Palette::knobSkirt);
        g.fillEllipse (juce::Rectangle<float> (rSkirt * 2.0f, rSkirt * 2.0f).withCentre (c));
        g.setColour (juce::Colours::white.withAlpha (0.10f));
        for (int i = 0; i < 36; ++i)
        {
            const float a = angle + juce::MathConstants<float>::twoPi * (float) i / 36.0f;
            g.drawLine ({ c.getPointOnCircumference (rSkirt * 0.82f, a), c.getPointOnCircumference (rSkirt * 0.98f, a) }, 1.0f);
        }

        // Chrome cap
        const float rCap = rSkirt * (selector ? 0.86f : 0.72f);
        const auto cap = juce::Rectangle<float> (rCap * 2.0f, rCap * 2.0f).withCentre (c);
        juce::ColourGradient chrome (juce::Colour (0xfff4f5f6), cap.getX(), cap.getY(), juce::Colour (0xff8d9094), cap.getRight(), cap.getBottom(), false);
        chrome.addColour (0.45, juce::Colour (0xffd5d7da));
        chrome.addColour (0.6, juce::Colour (0xffa9acb0));
        g.setGradientFill (chrome);
        g.fillEllipse (cap);
        g.setColour (Palette::ink.withAlpha (0.5f));
        g.drawEllipse (cap, 1.0f);

        if (selector)
        {
            // Bar-shaped selector cap (the Pattern / Mode switches)
            juce::Path bar;
            bar.addRoundedRectangle (-rCap * 0.32f, -rCap * 0.98f, rCap * 0.64f, rCap * 1.96f, rCap * 0.2f);
            g.setColour (juce::Colour (0xff9da0a4));
            g.fillPath (bar, juce::AffineTransform::rotation (angle).translated (c));
            g.setColour (Palette::ink.withAlpha (0.6f));
            g.strokePath (bar, juce::PathStrokeType (1.0f), juce::AffineTransform::rotation (angle).translated (c));
            g.setColour (Palette::ink);
            g.fillEllipse (juce::Rectangle<float> (rCap * 0.22f, rCap * 0.22f).withCentre (c.getPointOnCircumference (rCap * 0.72f, angle)));
        }
        else
        {
            // Pointer notch on the cap
            g.setColour (Palette::ink);
            g.drawLine ({ c.getPointOnCircumference (rCap * 0.25f, angle), c.getPointOnCircumference (rCap * 0.95f, angle) }, std::max (2.0f, rCap * 0.14f));
        }
    }

    void PanelLookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& b, bool highlighted, bool)
    {
        // Slide switch (Waveform, Slide CC): two labelled positions
        auto r = b.getLocalBounds().toFloat().reduced (1.0f);
        const auto names = juce::StringArray::fromTokens (b.getButtonText(), "|", "");
        const bool on = b.getToggleState();
        auto track = r.removeFromLeft (std::min (r.getWidth() * 0.45f, r.getHeight() * 2.2f)).reduced (0.0f, r.getHeight() * 0.18f);
        g.setColour (Palette::frame);
        g.fillRoundedRectangle (track, 3.0f);
        auto thumb = track.reduced (2.0f).withWidth (track.getWidth() * 0.5f - 2.0f);
        if (on) thumb.setX (track.getCentreX());
        drawPanelKey (g, thumb, false, highlighted);
        g.setColour (Palette::ink);
        g.setFont (panelFont (std::min (13.0f, r.getHeight() * 0.42f), true));
        if (names.size() >= 2)
        {
            auto t = r.reduced (6.0f, 0.0f);
            g.setColour (on ? Palette::inkMuted : Palette::ink);
            g.drawText (names[0], t.removeFromTop (t.getHeight() * 0.5f), juce::Justification::centredLeft);
            g.setColour (on ? Palette::ink : Palette::inkMuted);
            g.drawText (names[1], t, juce::Justification::centredLeft);
        }
        else
            g.drawText (b.getButtonText(), r.reduced (6.0f, 0.0f), juce::Justification::centredLeft);
    }

    void PanelLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool highlighted, bool down)
    {
        const bool on = b.getToggleState();
        auto r = b.getLocalBounds().toFloat().reduced (1.0f);
        if (on)
        {
            g.setColour (Palette::frame);
            g.fillRoundedRectangle (r, 3.0f);
        }
        else
            drawPanelKey (g, r, down, highlighted);
    }

    juce::Font PanelLookAndFeel::getTextButtonFont (juce::TextButton&, int h) { return panelFont (std::min (14.0f, (float) h * 0.5f), true); }

    juce::Label* PanelLookAndFeel::createSliderTextBox (juce::Slider& s)
    {
        auto* l = juce::LookAndFeel_V4::createSliderTextBox (s);
        l->setFont (panelFont (12.0f));
        l->setJustificationType (juce::Justification::centred);
        l->setColour (juce::Label::textColourId, Palette::inkMuted);
        l->setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
        l->setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
        l->setMinimumHorizontalScale (0.6f);
        return l;
    }

    void PanelLookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height, float sliderPos, float,
                                             float, juce::Slider::SliderStyle, juce::Slider&)
    {
        auto r = juce::Rectangle<int> (x, y, width, height).toFloat();
        auto track = r.withSizeKeepingCentre (r.getWidth(), 5.0f);
        g.setColour (Palette::frame);
        g.fillRoundedRectangle (track, 2.5f);
        g.setColour (Palette::orange);
        g.fillRoundedRectangle (track.withRight (sliderPos), 2.5f);
        drawPanelKey (g, juce::Rectangle<float> (12.0f, std::min (22.0f, r.getHeight())).withCentre ({ sliderPos, r.getCentreY() }), false, false);
    }
}
