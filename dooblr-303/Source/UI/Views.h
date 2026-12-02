#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "Theme.h"
#include "../DSP/Sequencer.h"

#include <functional>
#include <memory>

namespace dooblr303 { class Dooblr303Processor; }

namespace dooblr303::ui
{
    /** A flat suite button (panelRaised, 1 px divider outline). When `lit` returns true the face
        fills with `litColour` and the text turns to the background colour (an on state, such as the
        selected step's pitch or Accent flag). onPress fires on mouse down and onRelease on mouse up
        (the note keys audition while held). */
    class KeyButton final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        explicit KeyButton (juce::String caption);

        std::function<void()> onPress, onRelease;
        std::function<bool()> lit;        // nullptr: never lit
        std::function<bool()> dimmed;     // greyed but still live
        juce::String caption, faceText;   // faceText (when set) is drawn instead of the caption
        juce::Colour litColour { Palette::accent };
        bool blackKey = false;            // chromatic keys that sit between the white ones

        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        bool isDown() const noexcept { return down; }

    private:
        bool down = false;
    };

    /** An N-way switch bound to one choice / bool parameter (a mode the user must never miss).
        Click a segment, or use Left / Right. One selection = one host gesture. */
    class SegmentedSwitch final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        SegmentedSwitch (juce::RangedAudioParameter&, juce::StringArray labels, juce::Colour colour = Palette::accent);

        int getSelected() const noexcept { return selected; }
        void select (int index);
        const juce::StringArray& getLabels() const noexcept { return labels; }
        juce::Rectangle<float> segmentBounds (int index) const;

        void paint (juce::Graphics&) override;
        void mouseMove (const juce::MouseEvent&) override;
        void mouseExit (const juce::MouseEvent&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        bool keyPressed (const juce::KeyPress&) override;

    private:
        int segmentAt (juce::Point<float>) const;

        juce::StringArray labels;
        juce::Colour colour;
        int selected = 0, hover = -1, pressed = -1;
        std::unique_ptr<juce::ParameterAttachment> attachment;
    };

    /** The 16-step pattern strip. Columns are steps; rows: step number (the playing step lights),
        pitch, octave (Down / Up), accent, slide, time (note / tie / rest).
        Click a column to select it. Pitch row: drag up / down or use the wheel. Octave, accent,
        slide and time rows: click to toggle / cycle. Steps beyond the pattern length are dimmed. */
    class StepGrid final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        explicit StepGrid (Dooblr303Processor&);

        std::function<void (int)> onSelect;
        std::function<void()> onEdit;
        int getSelected() const noexcept { return selected; }
        void setSelected (int step);

        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

        static constexpr int numRows = 6;
        static const char* rowName (int row) noexcept;
        static juce::String noteName (int note);

        /** Applies the action of a click on (step, row) as the mouse would. */
        void clickCell (int step, int row);
        void nudgePitch (int step, int delta);

    private:
        juce::Rectangle<float> cell (int step, int row) const;
        int columnAt (float x) const;
        int rowAt (float y) const;
        float labelWidth() const { return 64.0f; }

        Dooblr303Processor& processor;
        int selected = 0;
        int dragStep = -1;
        float dragAccumulator = 0.0f;
        int lastDragY = 0;
    };
}
