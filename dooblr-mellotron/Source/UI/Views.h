#pragma once

#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Theme.h"

namespace dooblrmellotron::ui
{
    /** Keyboard of the playable range with one tape strip above each sounding key. A strip's filled
        height is the tape left on that key (it empties as the note plays, like the real tape
        frames); held keys are lit; sampled keys carry a dot. No text on the plot. */
    class KeyTapeView final : public juce::Component
    {
    public:
        struct Voice { int note = -1, instrument = -1; float progress = 0.0f, level = 0.0f; bool held = false; };
        struct Data
        {
            juce::Range<int> notes;          // incoming MIDI notes shown (end exclusive)
            std::vector<int> sampledNotes;   // incoming notes that hit a sample root exactly
            std::vector<Voice> voices;
        };

        void setData (Data);
        const Data& getData() const noexcept { return data; }
        void paint (juce::Graphics&) override;

        /** x centre and width of a note's key (tests and layout). */
        juce::Rectangle<float> keyBounds (int note) const;

    private:
        static bool isBlack (int note) noexcept;
        Data data;
    };

    /** Shown instead of the keyboard when the sample library (or the selected instrument) is missing. */
    class MessagePanel final : public juce::Component
    {
    public:
        MessagePanel();
        void setMessage (const juce::String& title, const juce::String& body, juce::Colour titleColour, bool showRescan);
        void resized() override;
        void paint (juce::Graphics&) override;
        std::function<void()> onRescan;
        juce::String getTitle() const { return title.getText(); }
        juce::String getBody() const { return body.getText(); }
        juce::TextButton& getRescanButton() noexcept { return rescan; }

    private:
        juce::Label title, body;
        juce::TextButton rescan { "Rescan" };
    };

    /** Advanced page: one row per instrument with its load state, notes, tape lengths and memory. */
    class LibraryView final : public juce::Component
    {
    public:
        struct Row { juce::String name, state; juce::Colour stateColour; int notes = 0; double minSeconds = 0, maxSeconds = 0; double megabytes = 0; bool selected = false; };
        struct Data { juce::String location; std::vector<Row> rows; juce::String totals; };
        void setData (Data);
        const Data& getData() const noexcept { return data; }
        void paint (juce::Graphics&) override;

    private:
        Data data;
    };
}
