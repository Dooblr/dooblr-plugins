#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"
#include "UI/Theme.h"
#include "UI/Views.h"

#include <array>
#include <memory>
#include <vector>

namespace dooblr303
{
    /** The editor, in the dooblr suite look: a 60 px header (title, Main / Advanced, presets,
        Output), then on the Main page a SOUND panel and a PLAYBACK panel above the SEQUENCER panel
        (pattern selector, the 16-step strip, transport and step-edit keys, the chromatic keys).
        The Advanced page holds the feel, voice / input and pattern-length controls.
        Base size 1080x660; the whole surface scales evenly (0.8x .. 2x) and absorbs spare space. */
    class Dooblr303Editor final : public juce::AudioProcessorEditor, private juce::Timer
    {
    public:
        explicit Dooblr303Editor (Dooblr303Processor&);
        ~Dooblr303Editor() override;

        void paint (juce::Graphics&) override;
        void resized() override;

        // ---- test access
        void showPage (int index);
        int getPage() const noexcept { return page; }
        ui::StepGrid& getStepGrid() noexcept { return grid; }
        /** Every caption painted directly on the surface (not a child component). */
        juce::StringArray getPaintedText() const;
        float getSurfaceScale() const noexcept { return surfaceScale; }
        void pressKey (int noteIndex);   // a chromatic key (0 = C .. 12 = upper C), as a click
        void refreshFromProcessor();

    private:
        void timerCallback() override;
        void paintSurface (juce::Graphics&);
        void layoutSurface();
        void setTransposeBy (int delta);
        void editSelected (const std::function<void (seq::Step&)>& fn);
        seq::Step selectedStep() const;
        juce::String statusText() const;

        struct Surface final : public juce::Component
        {
            std::function<void (juce::Graphics&)> painter;
            void paint (juce::Graphics& g) override { if (painter) painter (g); }
        };

        Dooblr303Processor& proc;
        ui::DooblrLookAndFeel lnf;
        Surface surface;
        juce::TooltipWindow tooltips { this, 600 };
        float surfaceScale = 1.0f;
        int page = 0;

        // Areas used for painting (surface coordinates)
        juce::Rectangle<int> soundPanel, playbackPanel, sequencerPanel, feelPanel, voicePanel, patternPanel, statusArea;

        // Header
        juce::Label titleLabel, subtitleLabel, outputCaption;
        juce::TextButton mainTab { "Main" }, advancedTab { "Advanced" };
        juce::ComboBox presetBox;
        juce::Slider outputSlider;

        // SOUND
        std::array<juce::Slider, 6> topKnobs;
        std::array<juce::Label, 6> topCaptions;
        juce::Label waveformCaption;
        ui::SegmentedSwitch waveformSwitch;

        // PLAYBACK
        juce::Slider tempoKnob;
        juce::Label tempoCaption, modeCaption, transposeCaption;
        ui::SegmentedSwitch modeSwitch;
        ui::KeyButton transposeDownKey { "Transpose down" }, transposeUpKey { "Transpose up" };
        juce::Label transposeValue;

        // SEQUENCER
        juce::Label patternCaption;
        ui::SegmentedSwitch patternSwitch;
        ui::StepGrid grid;
        ui::KeyButton runKey { "Run / Stop" }, clearKey { "Clear" }, backKey { "Back" }, nextKey { "Write / Next" };
        ui::KeyButton timeKey { "Time" }, downKey { "Down" }, upKey { "Up" }, accentKey { "Accent" }, slideKey { "Slide" };
        std::array<std::unique_ptr<ui::KeyButton>, 13> noteKeys;
        juce::Rectangle<int> keyboardArea, editKeysArea, transportArea;

        // Advanced page
        std::array<juce::Slider, 5> advKnobs;
        std::array<juce::Label, 5> advCaptions;
        juce::Label oversamplingCaption, slideCCCaption, lengthCaption;
        juce::ComboBox oversamplingBox;
        ui::SegmentedSwitch slideCCSwitch;
        juce::Slider lengthSlider;

        std::vector<juce::Component*> mainOnly, advancedOnly;
        std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>> sliderAttachments;
        std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>> comboAttachments;

        int lastPattern = -1, lastStep = -2, lastProgram = -1, lastStatus = -1;
        bool lastRunning = false;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Dooblr303Editor)
    };
}
