#pragma once

#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "../DSP/Envelope.h"
#include "../DSP/Learn.h"

namespace dooblrsidechain::ui
{
    /** Rounded panel with a small uppercase title and an optional legend (title row only). */
    class Panel : public juce::Component
    {
    public:
        explicit Panel (juce::String titleText) : title (std::move (titleText)) {}
        void paint (juce::Graphics&) override;
        /** Area below the title row. */
        juce::Rectangle<float> content() const;

    protected:
        virtual void paintContent (juce::Graphics&, juce::Rectangle<float> area) = 0;
        /** Legend entries drawn right-aligned in the title row. */
        std::vector<std::pair<juce::String, juce::Colour>> legend;
        juce::String note; // short status text, title row, left of the legend
        juce::String title;
    };

    /** One beat after a hit: the trigger and main envelopes (measured), the measured gain and the
        duck curve the current settings give. dB scale 0 .. -48. */
    class DuckView final : public Panel
    {
    public:
        DuckView();

        struct Data
        {
            std::vector<float> trigger, main, gain; // linear, one per display frame
            double frameSeconds = 32.0 / 48000.0;
            double beatSeconds = 0.5, leadSeconds = 0.03;
            dsp::DuckTiming timing;          // in samples at sampleRate
            double sampleRate = 48000.0;
            float gMin = 0.25f, mix = 1.0f;
            bool hasHit = false;
            juce::String status;
        };

        void setData (Data d);
        const Data& getData() const noexcept { return data; }
        /** Theoretical gain in dB at a time after the hit (seconds). */
        static float curveDbAt (const Data& d, double seconds);

    private:
        void paintContent (juce::Graphics&, juce::Rectangle<float>) override;
        Data data;
    };

    /** Gain-reduction meter: bar, peak hold and value. */
    class GainMeter final : public Panel
    {
    public:
        GainMeter();
        void setReduction (float db, float depthDb);
        float getDisplayed() const noexcept { return held; }

    private:
        void paintContent (juce::Graphics&, juce::Rectangle<float>) override;
        float current = 0.0f, held = 0.0f, scaleDb = 24.0f;
        int holdFrames = 0;
    };

    /** Learn status: progress while listening, then the learned result. */
    class LearnView final : public Panel
    {
    public:
        LearnView();
        struct Data
        {
            int state = 0;                 // DooblrSidechainProcessor::LearnState
            float progress = 0.0f;
            double seconds = 0.0;
            std::shared_ptr<const dsp::LearnResult> result;
        };
        void setData (Data d);
        juce::String getSummaryText() const;

    private:
        void paintContent (juce::Graphics&, juce::Rectangle<float>) override;
        Data data;
    };

    /** Advanced: the numbers behind the last learn. */
    class ReportView final : public Panel
    {
    public:
        ReportView();
        void setResult (std::shared_ptr<const dsp::LearnResult> r);

    private:
        void paintContent (juce::Graphics&, juce::Rectangle<float>) override;
        std::shared_ptr<const dsp::LearnResult> result;
    };

    /** Advanced: learn cost against release time, the learned release marked. */
    class ScanView final : public Panel
    {
    public:
        ScanView();
        void setResult (std::shared_ptr<const dsp::LearnResult> r);

    private:
        void paintContent (juce::Graphics&, juce::Rectangle<float>) override;
        std::shared_ptr<const dsp::LearnResult> result;
    };
}
