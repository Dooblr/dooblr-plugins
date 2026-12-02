#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace dooblr303::ui
{
    /** The suite palette (design system section 2.1), unchanged from dooblr-kick / dooblr-q. */
    namespace Palette
    {
        inline const juce::Colour background  { 0xff16181c };
        inline const juce::Colour panel       { 0xff1d2026 };
        inline const juce::Colour panelRaised { 0xff252931 };
        inline const juce::Colour divider     { 0xff2c3038 };
        inline const juce::Colour grid        { 0xff262a31 };
        inline const juce::Colour textPrimary { 0xffe6e8eb };
        inline const juce::Colour textMuted   { 0xff8a919c };
        inline const juce::Colour accent      { 0xff5fb3a1 };
        inline const juce::Colour dynamic     { 0xffd9a35b };
        inline const juce::Colour spectrum    { 0xff9fb4c8 };
        inline const juce::Colour frozen      { 0xffe58fc0 };
    }

    /** Colour used to identify a band / layer (section 2.2). */
    juce::Colour bandColour (int bandIndex);

    /** Flat, understated look for knobs, buttons, combo boxes and sliders (section 2.9). */
    class DooblrLookAndFeel final : public juce::LookAndFeel_V4
    {
    public:
        DooblrLookAndFeel();

        void drawRotarySlider (juce::Graphics&, int x, int y, int width, int height, float sliderPosProportional,
                               float rotaryStartAngle, float rotaryEndAngle, juce::Slider&) override;

        void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool highlighted, bool down) override;

        /** Horizontal sliders (the header Output slider, the Pattern Length slider): a thin groove
            filled in accent @ 0.7 and a round thumb. Other linear styles use the default look. */
        void drawLinearSlider (juce::Graphics&, int x, int y, int width, int height, float sliderPos, float minSliderPos,
                               float maxSliderPos, juce::Slider::SliderStyle, juce::Slider&) override;

        /** Value boxes squeeze long readouts rather than truncating them. */
        juce::Label* createSliderTextBox (juce::Slider&) override;
    };
}
