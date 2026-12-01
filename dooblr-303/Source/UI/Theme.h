#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace dooblr303::ui
{
    /** Silver panel palette modelled on the brushed-aluminium front panel. */
    namespace Palette
    {
        inline const juce::Colour panelTop    { 0xffd3d5d7 };
        inline const juce::Colour panelBottom { 0xffb9bbbe };
        inline const juce::Colour panelLine   { 0xff8e9094 };
        inline const juce::Colour ink         { 0xff1b1c1e };
        inline const juce::Colour inkMuted    { 0xff55585c };
        inline const juce::Colour frame       { 0xff3b3c3f }; // dark frame around the key section
        inline const juce::Colour keyFace     { 0xffdcdddf };
        inline const juce::Colour keyShadow   { 0xff8c8e92 };
        inline const juce::Colour blackStrip  { 0xff2a2b2d };
        inline const juce::Colour ledOn       { 0xffff3b22 };
        inline const juce::Colour ledOff      { 0xff74241b };
        inline const juce::Colour orange      { 0xffe0571f }; // pattern / step numbering
        inline const juce::Colour knobSkirt   { 0xff2b2c2e };
        inline const juce::Colour selection   { 0xffe0571f };
    }

    juce::Font panelFont (float height, bool bold = false);
    void drawLed (juce::Graphics&, juce::Point<float> centre, float radius, bool on);
    void drawPanelKey (juce::Graphics&, juce::Rectangle<float> r, bool down, bool highlighted, bool dimmed = false);

    /** Knurled black skirt with tick marks and a chrome cap with a pointer, as on the panel. */
    class PanelLookAndFeel final : public juce::LookAndFeel_V4
    {
    public:
        PanelLookAndFeel();
        void drawRotarySlider (juce::Graphics&, int x, int y, int width, int height, float pos,
                               float startAngle, float endAngle, juce::Slider&) override;
        void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool highlighted, bool down) override;
        void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool highlighted, bool down) override;
        juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override;
        juce::Label* createSliderTextBox (juce::Slider&) override;
        void drawLinearSlider (juce::Graphics&, int x, int y, int width, int height, float sliderPos, float minSliderPos,
                               float maxSliderPos, juce::Slider::SliderStyle, juce::Slider&) override;
        juce::Font getComboBoxFont (juce::ComboBox&) override { return panelFont (13.0f); }
        juce::Font getPopupMenuFont() override { return panelFont (14.0f); }
    };
}
