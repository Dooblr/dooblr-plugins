#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "../DSP/Sequencer.h"

#include <functional>

namespace dooblr303 { class Dooblr303Processor; }

namespace dooblr303::ui
{
    /** A panel push key with a caption and a red LED above it (the key section's buttons).
        onPress fires on mouse down, onRelease on mouse up (keys audition notes while held). */
    class PanelKey final : public juce::Component
    {
    public:
        explicit PanelKey (juce::String caption, bool darkCaption = true);

        std::function<void()> onPress, onRelease;
        std::function<bool()> ledOn;      // nullptr: no LED
        std::function<bool()> dimmed;     // greyed but still live
        juce::String caption, faceText;
        bool darkCaption = true;          // caption in white on the dark strip
        juce::Colour captionColour { 0xffffffff };

        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        bool isDown() const noexcept { return down; }

    private:
        bool down = false;
    };

    /** The 16-step pattern strip. Columns are steps; rows: step number + play LED, pitch,
        octave (Down / Up), accent, slide, time (note / tie / rest).
        Click a column to select it. Pitch row: drag up / down or use the wheel. Octave, accent,
        slide and time rows: click to toggle / cycle. Steps beyond the pattern length are dimmed. */
    class StepGrid final : public juce::Component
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
        float labelWidth() const { return 70.0f; }

        Dooblr303Processor& processor;
        int selected = 0;
        int dragStep = -1;
        float dragAccumulator = 0.0f;
        int lastDragY = 0;
    };
}
