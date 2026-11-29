#pragma once

#include <functional>
#include <memory>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"
#include "UI/Theme.h"
#include "UI/Views.h"

namespace dooblrsidechain
{
    /** Main page: the duck over one beat, gain reduction, Learn, and Depth / Release / Sync /
        Curve / Band. Advanced page: every other setting, the learn report and the release scan.
        Resizable 940x600 .. 2400x1400 (default 1080x660); above 1080x660 the surface scales. */
    class DooblrSidechainEditor final : public juce::AudioProcessorEditor, private juce::Timer
    {
    public:
        explicit DooblrSidechainEditor (DooblrSidechainProcessor&);
        ~DooblrSidechainEditor() override;

        void paint (juce::Graphics&) override;
        void resized() override;

        /** 0 Main, 1 Advanced. */
        void showPage (int page);
        int getPage() const noexcept { return page; }
        /** Pulls the latest state now (tests; the timer does this 30 times a second). */
        void refreshNow() { timerCallback(); }

    private:
        void timerCallback() override;
        void setupKnob (juce::Slider&, juce::Label& caption, const char* pid, const juce::String& name, const juce::String& tip);
        void setupBar (juce::Slider&, juce::Label& caption, const char* pid, const juce::String& name, const juce::String& tip);
        void setupCombo (juce::ComboBox&, juce::Label* caption, const char* pid, const juce::String& name, const juce::StringArray& items, const juce::String& tip);
        void setupToggle (juce::ToggleButton&, const char* pid, const juce::String& tip);
        void updateDuckView();

        DooblrSidechainProcessor& owner;
        juce::AudioProcessorValueTreeState& state;
        ui::DooblrLookAndFeel lookAndFeel;
        juce::TooltipWindow tooltips { this, 600 };

        struct Surface final : juce::Component
        {
            std::function<void (juce::Graphics&)> painter;
            void paint (juce::Graphics& g) override { if (painter) painter (g); }
        };
        Surface surface;
        float surfaceScale = 1.0f;
        void paintSurface (juce::Graphics&);

        int page = 0;
        juce::Rectangle<int> knobPanel, settingsPanel;

        // Header
        juce::Label titleLabel, subtitleLabel, presetCaption, triggerCaption, triggerStatus;
        juce::TextButton mainTab { "Main" }, advancedTab { "Advanced" };
        juce::ComboBox presetBox;

        // Main page
        ui::DuckView duck;
        ui::GainMeter meter;
        ui::LearnView learnView;
        juce::TextButton learnButton { "Learn" };
        juce::Label depthCaption, releaseCaption, syncCaption, curveCaption, bandCaption;
        juce::Slider depthKnob, releaseKnob, curveKnob;
        juce::ToggleButton syncToggle { "Sync" };
        juce::ComboBox releaseDivBox;
        juce::TextButton fullButton { "Full" }, lowButton { "Low" };

        // Advanced page
        juce::Label settingsTitle;
        juce::Label attackCaption, holdCaption, thresholdCaption, triggerLpCaption, crossoverCaption, mixCaption, outputCaption;
        juce::Slider attackSlider, holdSlider, thresholdSlider, triggerLpSlider, crossoverSlider, mixSlider, outputSlider;
        juce::Label sourceCaption, beatRateCaption, lookaheadCaption, learnBarsCaption, learnGoalCaption;
        juce::ComboBox sourceBox, beatRateBox, lookaheadBox, learnBarsBox, learnGoalBox;
        ui::ReportView report;
        ui::ScanView scan;

        std::vector<juce::Component*> mainOnly, advancedOnly;
        std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>> comboAttachments;
        std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>> buttonAttachments;
        std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>> sliderAttachments;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DooblrSidechainEditor)
    };
}
