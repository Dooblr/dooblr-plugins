#pragma once

#include <array>
#include <functional>
#include <memory>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"
#include "UI/Theme.h"
#include "UI/Views.h"

namespace dooblrmellotron
{
    /** Main page: the instrument picker (tiles plus previous / next), the keyboard with tape strips
        (or the missing-library message), and Tone / Attack / Release / Volume. Advanced page: the
        other settings and the sample library table. Resizable 940x600 .. 2400x1400 (default
        1080x660); above 1080x660 the surface scales uniformly. */
    class DooblrMellotronEditor final : public juce::AudioProcessorEditor, private juce::Timer
    {
    public:
        explicit DooblrMellotronEditor (DooblrMellotronProcessor&);
        ~DooblrMellotronEditor() override;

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
        void setupCombo (juce::ComboBox&, juce::Label& caption, const char* pid, const juce::String& name, const juce::StringArray& items, const juce::String& tip);
        void step (int delta);
        void updateMessage();
        void updateLibraryView();

        DooblrMellotronProcessor& owner;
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
        juce::Rectangle<int> instrumentPanel, knobPanel, settingsPanel;

        // Header
        juce::Label titleLabel, subtitleLabel, libraryCaption, libraryStatus, voicesCaption, voicesStatus;
        juce::TextButton mainTab { "Main" }, advancedTab { "Advanced" };

        // Main page
        juce::Label instrumentCaption, instrumentName, instrumentInfo, keysCaption;
        juce::TextButton prevButton { "<" }, nextButton { ">" };
        std::array<juce::TextButton, catalogue::numInstruments> tiles;
        ui::KeyTapeView keys;
        ui::MessagePanel message;
        juce::Label toneCaption, attackCaption, releaseCaption, volumeCaption;
        juce::Slider toneKnob, attackKnob, releaseKnob, volumeKnob;

        // Advanced page
        juce::Label settingsTitle;
        juce::Label velocityCaption, bendCaption, octaveCaption, fineCaption, wowCaption, saturationCaption, switchCaption;
        juce::Slider velocitySlider, bendSlider, fineSlider, wowSlider, saturationSlider;
        juce::ComboBox octaveBox, switchBox;
        ui::LibraryView libraryView;
        juce::TextButton rescanButton { "Rescan library" };

        std::vector<juce::Component*> mainOnly, advancedOnly;
        std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>> comboAttachments;
        std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>> sliderAttachments;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DooblrMellotronEditor)
    };
}
