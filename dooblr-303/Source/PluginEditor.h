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
    /** The front panel: knob row, Tempo / Pattern / Mode / Volume, the 16-step strip and the key
        section; plus an Advanced page. Base size 1080x660; the whole surface scales evenly. */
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
        /** Every caption painted directly on the panel (not a child component). */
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

        struct Surface final : public juce::Component
        {
            std::function<void (juce::Graphics&)> painter;
            void paint (juce::Graphics& g) override { if (painter) painter (g); }
        };

        Dooblr303Processor& proc;
        ui::PanelLookAndFeel lnf;
        Surface surface;
        float surfaceScale = 1.0f;
        int page = 0;

        // Areas used for painting (surface coordinates)
        juce::Rectangle<int> topBand, middleBand, keySection, advancedArea, brandArea, patternKnobArea, modeKnobArea,
                             tempoArea, volumeArea, keyboardArea;

        // Top row
        std::array<juce::Slider, 6> topKnobs;
        std::array<juce::Label, 6> topCaptions;
        juce::Label waveformCaption;
        juce::ToggleButton waveformSwitch { "SAW|SQUARE" };
        juce::TextButton mainTab { "Main" }, advancedTab { "Advanced" };
        juce::ComboBox presetBox;

        // Middle band
        juce::Slider tempoKnob, patternKnob, modeKnob, volumeKnob;
        juce::Label tempoCaption, patternCaption, modeCaption, volumeCaption;

        // Step strip and key section
        ui::StepGrid grid;
        ui::PanelKey clearKey { "PATTERN CLEAR" }, runKey { "RUN / STOP" };
        ui::PanelKey transposeDownKey { "TRANSPOSE" }, transposeUpKey { "TRANSPOSE" };
        juce::Label transposeValue;
        std::array<std::unique_ptr<ui::PanelKey>, 13> noteKeys;
        ui::PanelKey timeKey { "TIME MODE" }, downKey { "DOWN" }, upKey { "UP" }, accentKey { "ACCENT" }, slideKey { "SLIDE" };
        ui::PanelKey backKey { "BACK" }, nextKey { "WRITE / NEXT" };

        // Advanced page
        juce::Label advancedTitle;
        std::array<juce::Slider, 5> advKnobs;
        std::array<juce::Label, 5> advCaptions;
        juce::Label oversamplingCaption, slideCCCaption, lengthCaption;
        juce::ComboBox oversamplingBox;
        juce::ToggleButton slideCCSwitch { "OFF|CC 65 SLIDES" };
        juce::Slider lengthSlider;

        std::vector<juce::Component*> mainOnly, advancedOnly;
        std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>> sliderAttachments;
        std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>> buttonAttachments;
        std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>> comboAttachments;

        int lastPattern = -1, lastStep = -2, lastProgram = -1, lastStatus = -1;
        bool lastRunning = false;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Dooblr303Editor)
    };
}
