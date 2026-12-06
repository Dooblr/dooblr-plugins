#include "PluginEditor.h"

#include "Presets.h"

namespace dooblrsidechain
{
    namespace id = params::id;
    namespace Palette = ui::Palette;
    using LearnState = DooblrSidechainProcessor::LearnState;
    using TriggerStatus = DooblrSidechainProcessor::TriggerStatus;

    namespace
    {
        constexpr int margin = 12, gap = 8, headerHeight = 58;

        void styleLabel (juce::Label& label, const juce::String& text, float size, juce::Colour colour,
                         juce::Justification just, bool bold = false)
        {
            label.setText (text, juce::dontSendNotification);
            label.setFont (juce::Font (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain)));
            label.setColour (juce::Label::textColourId, colour);
            label.setJustificationType (just);
            label.setInterceptsMouseClicks (false, false);
            label.setMinimumHorizontalScale (0.7f);
        }

        float value (juce::AudioProcessorValueTreeState& state, const char* pid)
        {
            return state.getRawParameterValue (pid)->load();
        }

        void setPlain (juce::AudioProcessorValueTreeState& state, const char* pid, float plain)
        {
            if (auto* p = state.getParameter (pid))
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost (p->convertTo0to1 (plain));
                p->endChangeGesture();
            }
        }
    }

    DooblrSidechainEditor::DooblrSidechainEditor (DooblrSidechainProcessor& p)
        : juce::AudioProcessorEditor (p), owner (p), state (p.getState())
    {
        setLookAndFeel (&lookAndFeel);
        surface.setComponentID ("surface");
        surface.painter = [this] (juce::Graphics& g) { paintSurface (g); };
        addAndMakeVisible (surface);

        // ---- header ----
        styleLabel (titleLabel, JucePlugin_Name, 22.0f, Palette::textPrimary, juce::Justification::centredLeft, true);
        styleLabel (subtitleLabel, "v" JucePlugin_VersionString "  learning sidechain ducker", 11.0f, Palette::textMuted, juce::Justification::centredLeft);
        subtitleLabel.setComponentID ("version");
        styleLabel (presetCaption, "PRESET", 10.0f, Palette::textMuted, juce::Justification::bottomLeft, true);
        styleLabel (triggerCaption, "TRIGGER", 10.0f, Palette::textMuted, juce::Justification::bottomLeft, true);
        styleLabel (triggerStatus, {}, 12.0f, Palette::textPrimary, juce::Justification::centredLeft, true);
        triggerStatus.setComponentID ("triggerStatus");
        for (auto* l : { &titleLabel, &subtitleLabel, &presetCaption, &triggerCaption, &triggerStatus })
            surface.addAndMakeVisible (l);

        for (auto* tab : { &mainTab, &advancedTab })
        {
            tab->setClickingTogglesState (false);
            tab->setColour (juce::TextButton::buttonOnColourId, Palette::accent.withAlpha (0.45f));
            surface.addAndMakeVisible (tab);
        }
        mainTab.setComponentID ("pageMain");
        advancedTab.setComponentID ("pageAdvanced");
        mainTab.onClick = [this] { showPage (0); };
        advancedTab.onClick = [this] { showPage (1); };

        presetBox.setComponentID ("preset");
        for (int i = 0; i < owner.getNumPrograms(); ++i)
            presetBox.addItem (owner.getProgramName (i), i + 1);
        presetBox.setSelectedId (owner.getCurrentProgram() + 1, juce::dontSendNotification);
        presetBox.setTooltip ("Factory presets (Learn and the Advanced page fine-tune from there)");
        presetBox.onChange = [this] { owner.setCurrentProgram (presetBox.getSelectedId() - 1); };
        surface.addAndMakeVisible (presetBox);

        // ---- main page ----
        duck.setComponentID ("duck");
        meter.setComponentID ("meter");
        learnView.setComponentID ("learnView");
        learnButton.setComponentID ("learn");
        learnButton.setTooltip ("Learn: listen to a few bars of the trigger and the main, then set attack, hold, release, depth, curve and threshold");
        learnButton.setColour (juce::TextButton::buttonColourId, Palette::accent.withAlpha (0.30f));
        learnButton.setColour (juce::TextButton::textColourOffId, Palette::textPrimary);
        learnButton.onClick = [this]
        {
            if (owner.getLearnState() == LearnState::capturing)
                owner.cancelLearn();
            else
                owner.startLearn();
            timerCallback();
        };

        setupKnob (depthKnob, depthCaption, id::depth, "DEPTH", "Depth: gain reduction at full duck");
        setupKnob (releaseKnob, releaseCaption, id::release, "RELEASE", "Release: time to recover after the hold (dimmed while Sync is on)");
        setupKnob (curveKnob, curveCaption, id::curve, "CURVE", "Curve of the release: linear, exponential (fast, long tail) or S-curve (stays down, smooth return)");
        styleLabel (syncCaption, "SYNC", 10.0f, Palette::textMuted, juce::Justification::centred, true);
        styleLabel (bandCaption, "BAND", 10.0f, Palette::textMuted, juce::Justification::centred, true);
        setupToggle (syncToggle, id::sync, "Sync: release length follows the host tempo");
        setupCombo (releaseDivBox, nullptr, id::releaseDiv, {}, params::divisionNames(), "Release note value when Sync is on");

        for (auto* b : { &fullButton, &lowButton })
        {
            b->setClickingTogglesState (false);
            b->setColour (juce::TextButton::buttonOnColourId, Palette::accent.withAlpha (0.45f));
        }
        fullButton.setComponentID ("bandFull");
        lowButton.setComponentID ("bandLow");
        fullButton.setTooltip ("Full: duck the whole signal");
        lowButton.setTooltip ("Low: duck only below the crossover (Advanced), so the top of the part stays loud");
        fullButton.setConnectedEdges (juce::Button::ConnectedOnRight);
        lowButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
        fullButton.onClick = [this] { setPlain (state, id::band, 0.0f); timerCallback(); };
        lowButton.onClick = [this] { setPlain (state, id::band, 1.0f); timerCallback(); };

        for (juce::Component* c : { (juce::Component*) &duck, (juce::Component*) &meter, (juce::Component*) &learnView,
                                    (juce::Component*) &learnButton, (juce::Component*) &depthKnob, (juce::Component*) &releaseKnob,
                                    (juce::Component*) &curveKnob, (juce::Component*) &depthCaption, (juce::Component*) &releaseCaption,
                                    (juce::Component*) &curveCaption, (juce::Component*) &syncCaption, (juce::Component*) &bandCaption,
                                    (juce::Component*) &syncToggle, (juce::Component*) &releaseDivBox, (juce::Component*) &fullButton,
                                    (juce::Component*) &lowButton })
        {
            surface.addChildComponent (c);
            mainOnly.push_back (c);
        }

        // ---- advanced page ----
        styleLabel (settingsTitle, "SETTINGS", 11.0f, Palette::textMuted, juce::Justification::centredLeft, true);
        surface.addChildComponent (settingsTitle);
        advancedOnly.push_back (&settingsTitle);
        setupBar (attackSlider, attackCaption, id::attack, "Attack", "Attack: how fast the duck comes in after a hit");
        setupBar (holdSlider, holdCaption, id::hold, "Hold", "Hold: time at full depth before the release");
        setupBar (thresholdSlider, thresholdCaption, id::threshold, "Threshold", "Trigger threshold on the filtered sidechain (Learn sets it)");
        setupBar (triggerLpSlider, triggerLpCaption, id::triggerLp, "Trigger filter", "Low-pass on the sidechain before detection, so hats and snares do not trigger");
        setupBar (crossoverSlider, crossoverCaption, id::crossover, "Crossover", "Low band: ducking applies below this frequency");
        setupBar (mixSlider, mixCaption, id::mix, "Mix", "Mix: how much of the duck is applied");
        setupBar (outputSlider, outputCaption, id::output, "Output", "Output level");
        setupCombo (sourceBox, &sourceCaption, id::source, "Trigger", params::sourceNames(), "Trigger: the sidechain input, or the host beat when no sidechain is routed");
        setupCombo (beatRateBox, &beatRateCaption, id::beatRate, "Beat rate", params::beatRateNames(), "Host beat trigger: how often it ducks (transport must play)");
        setupCombo (lookaheadBox, &lookaheadCaption, id::lookahead, "Lookahead", params::lookaheadNames(), "Lookahead: starts the duck before the hit; adds the same latency");
        setupCombo (learnBarsBox, &learnBarsCaption, id::learnBars, "Learn length", params::learnBarsNames(), "How many bars Learn listens to (at the host tempo)");
        setupCombo (learnGoalBox, &learnGoalCaption, id::learnGoal, "Learn goal", params::learnGoalNames(), "Clean: clear the kick more. Loud: keep the main louder. Balanced in between");
        report.setComponentID ("report");
        scan.setComponentID ("scan");
        for (juce::Component* c : { (juce::Component*) &report, (juce::Component*) &scan })
        {
            surface.addChildComponent (c);
            advancedOnly.push_back (c);
        }

        showPage (0);
        setResizable (true, true);
        setResizeLimits (940, 600, 2400, 1400);
        setSize (1080, 660);
        timerCallback();
        startTimerHz (30);
    }

    DooblrSidechainEditor::~DooblrSidechainEditor()
    {
        stopTimer();
        setLookAndFeel (nullptr);
    }

    void DooblrSidechainEditor::setupKnob (juce::Slider& s, juce::Label& caption, const char* pid, const juce::String& name, const juce::String& tip)
    {
        s.setComponentID (pid);
        s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 90, 20);
        s.setTooltip (tip);
        sliderAttachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (state, pid, s));
        if (auto* param = state.getParameter (pid))
            s.setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));
        styleLabel (caption, name, 10.0f, Palette::textMuted, juce::Justification::centred, true);
    }

    void DooblrSidechainEditor::setupBar (juce::Slider& s, juce::Label& caption, const char* pid, const juce::String& name, const juce::String& tip)
    {
        s.setComponentID (pid);
        s.setSliderStyle (juce::Slider::LinearHorizontal);
        s.setTextBoxStyle (juce::Slider::TextBoxRight, false, 78, 20);
        s.setColour (juce::Slider::trackColourId, Palette::accent);
        s.setColour (juce::Slider::textBoxOutlineColourId, Palette::divider);
        s.setColour (juce::Slider::textBoxBackgroundColourId, Palette::panelRaised);
        s.setTooltip (tip);
        sliderAttachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (state, pid, s));
        if (auto* param = state.getParameter (pid))
            s.setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));
        styleLabel (caption, name, 11.5f, Palette::textMuted, juce::Justification::centredLeft);
        for (juce::Component* c : { (juce::Component*) &s, (juce::Component*) &caption })
        {
            surface.addChildComponent (c);
            advancedOnly.push_back (c);
        }
    }

    void DooblrSidechainEditor::setupCombo (juce::ComboBox& box, juce::Label* caption, const char* pid, const juce::String& name,
                                            const juce::StringArray& items, const juce::String& tip)
    {
        box.setComponentID (pid);
        box.addItemList (items, 1);
        box.setTooltip (tip);
        comboAttachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (state, pid, box));
        if (caption != nullptr)
        {
            styleLabel (*caption, name, 11.5f, Palette::textMuted, juce::Justification::centredLeft);
            for (juce::Component* c : { (juce::Component*) &box, (juce::Component*) caption })
            {
                surface.addChildComponent (c);
                advancedOnly.push_back (c);
            }
        }
    }

    void DooblrSidechainEditor::setupToggle (juce::ToggleButton& button, const char* pid, const juce::String& tip)
    {
        button.setComponentID (pid);
        button.setTooltip (tip);
        buttonAttachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (state, pid, button));
    }

    void DooblrSidechainEditor::showPage (int newPage)
    {
        page = juce::jlimit (0, 1, newPage);
        const bool main = page == 0;
        mainTab.setToggleState (main, juce::dontSendNotification);
        advancedTab.setToggleState (! main, juce::dontSendNotification);
        for (auto* c : mainOnly)
            c->setVisible (main);
        for (auto* c : advancedOnly)
            c->setVisible (! main);
        resized();
        repaint();
    }

    void DooblrSidechainEditor::updateDuckView()
    {
        ui::DuckView::Data d;
        const double sr = owner.getSampleRate() > 0.0 ? owner.getSampleRate() : 48000.0;
        const auto settings = owner.readSettings();
        const double tempo = owner.getTempo();
        d.sampleRate = sr;
        d.timing = dsp::toTiming (settings, sr, tempo);
        d.gMin = std::pow (10.0f, -settings.depthDb / 20.0f);
        d.mix = settings.mix;
        d.beatSeconds = 60.0 / tempo;
        d.leadSeconds = d.beatSeconds * 0.06;
        d.frameSeconds = DooblrSidechainProcessor::displayDecimation / sr;

        // The newest hit with a whole beat recorded after it.
        const auto count = owner.getDisplayCount();
        const int beatFrames = (int) std::ceil ((d.beatSeconds + d.leadSeconds) / d.frameSeconds);
        const int leadFrames = (int) std::round (d.leadSeconds / d.frameSeconds);
        juce::int64 onsets[DooblrSidechainProcessor::onsetSlots];
        const int numOnsets = owner.readOnsets (onsets, DooblrSidechainProcessor::onsetSlots);
        for (int i = 0; i < numOnsets; ++i)
        {
            const auto start = onsets[i] - leadFrames;
            if (start < 0 || count - onsets[i] < beatFrames - leadFrames)
                continue;
            if (count - start > DooblrSidechainProcessor::displayFrames - 64 || beatFrames > DooblrSidechainProcessor::displayFrames / 2)
                break;
            d.trigger.resize ((size_t) beatFrames);
            d.main.resize ((size_t) beatFrames);
            d.gain.resize ((size_t) beatFrames);
            owner.readDisplay (start, beatFrames, d.trigger.data(), d.main.data(), d.gain.data());
            d.hasHit = true;
            break;
        }

        switch (owner.getTriggerStatus())
        {
            case TriggerStatus::noSidechain: d.status = "No sidechain"; break;
            case TriggerStatus::silent:      d.status = "Sidechain silent"; break;
            case TriggerStatus::beatStopped: d.status = "Transport stopped"; break;
            default:                         d.status = d.hasHit ? juce::String() : juce::String ("Waiting for hits"); break;
        }
        duck.setData (std::move (d));
    }

    void DooblrSidechainEditor::timerCallback()
    {
        const auto status = owner.getTriggerStatus();
        juce::String statusText;
        juce::Colour statusColour = Palette::good;
        switch (status)
        {
            case TriggerStatus::sidechain:   statusText = "Sidechain"; break;
            case TriggerStatus::noSidechain: statusText = "No sidechain"; statusColour = Palette::danger; break;
            case TriggerStatus::silent:      statusText = "Sidechain silent"; statusColour = Palette::dynamic; break;
            case TriggerStatus::beat:        statusText = "Host beat"; break;
            case TriggerStatus::beatStopped: statusText = "Host beat (stopped)"; statusColour = Palette::dynamic; break;
        }
        triggerStatus.setText (statusText, juce::dontSendNotification);
        triggerStatus.setColour (juce::Label::textColourId, statusColour);

        if (presetBox.getSelectedId() != owner.getCurrentProgram() + 1)
            presetBox.setSelectedId (owner.getCurrentProgram() + 1, juce::dontSendNotification);

        const bool sync = value (state, id::sync) > 0.5f;
        const bool lowBand = value (state, id::band) > 0.5f;
        const bool beat = juce::roundToInt (value (state, id::source)) == 1;
        ui::setDimmed (releaseKnob, sync);
        ui::setDimmed (releaseDivBox, ! sync);
        fullButton.setToggleState (! lowBand, juce::dontSendNotification);
        lowButton.setToggleState (lowBand, juce::dontSendNotification);
        ui::setDimmed (crossoverSlider, ! lowBand);
        ui::setDimmed (crossoverCaption, ! lowBand);
        ui::setDimmed (beatRateBox, ! beat);
        ui::setDimmed (beatRateCaption, ! beat);
        for (juce::Component* c : { (juce::Component*) &thresholdSlider, (juce::Component*) &thresholdCaption,
                                    (juce::Component*) &triggerLpSlider, (juce::Component*) &triggerLpCaption })
            ui::setDimmed (*c, beat);

        const auto learnState = owner.getLearnState();
        learnButton.setButtonText (learnState == LearnState::capturing ? "Cancel" : (learnState == LearnState::analysing ? "Analysing" : "Learn"));
        learnButton.setEnabled (learnState != LearnState::analysing);

        const auto last = owner.getLastLearn();
        if (page == 0)
        {
            updateDuckView();
            meter.setReduction (owner.getGainReductionDb(), value (state, id::depth));
            ui::LearnView::Data ld;
            ld.state = (int) learnState;
            ld.progress = owner.getLearnProgress();
            ld.seconds = owner.getLearnSeconds();
            ld.result = last;
            learnView.setData (std::move (ld));
        }
        else
        {
            report.setResult (last);
            scan.setResult (last);
        }
    }

    void DooblrSidechainEditor::paint (juce::Graphics& g)
    {
        g.fillAll (Palette::background);
    }

    void DooblrSidechainEditor::paintSurface (juce::Graphics& g)
    {
        auto header = surface.getLocalBounds().removeFromTop (headerHeight);
        g.setColour (Palette::panel);
        g.fillRect (header);
        g.setColour (Palette::accent);
        g.fillRect (juce::Rectangle<int> (margin + 2, 12, 3, headerHeight - 24));
        g.setColour (Palette::divider);
        g.drawHorizontalLine (headerHeight - 1, 0.0f, (float) surface.getWidth());
        g.setColour (Palette::panel);
        if (page == 0)
            g.fillRoundedRectangle (knobPanel.toFloat(), 6.0f);
        else
            g.fillRoundedRectangle (settingsPanel.toFloat(), 6.0f);
    }

    void DooblrSidechainEditor::resized()
    {
        // Base size 1080x660; larger windows scale the whole surface (1x .. 2x).
        surfaceScale = juce::jlimit (1.0f, 2.0f, std::min ((float) getWidth() / 1080.0f, (float) getHeight() / 660.0f));
        surface.setTransform ({});
        surface.setBounds (0, 0, juce::roundToInt ((float) getWidth() / surfaceScale), juce::roundToInt ((float) getHeight() / surfaceScale));
        surface.setTransform (juce::AffineTransform::scale (surfaceScale));

        auto area = surface.getLocalBounds();
        auto header = area.removeFromTop (headerHeight).reduced (margin, 0);

        auto brand = header.removeFromLeft (std::max (200, header.getWidth() / 5)).withTrimmedLeft (12);
        titleLabel.setBounds (brand.withHeight (28).withY (6));
        subtitleLabel.setBounds (brand.withY (35).withHeight (16));
        header.removeFromLeft (gap);
        auto tabs = header.removeFromLeft (156).withSizeKeepingCentre (156, 26);
        mainTab.setBounds (tabs.removeFromLeft (72));
        tabs.removeFromLeft (8);
        advancedTab.setBounds (tabs.removeFromLeft (76));

        const auto controlRow = [&] (juce::Rectangle<int> r) { return r.withY (24).withHeight (26); };
        const auto captionRow = [&] (juce::Rectangle<int> r) { return r.withY (6).withHeight (17); };
        auto right = header;
        auto preset = right.removeFromRight (220);
        presetCaption.setBounds (captionRow (preset));
        presetBox.setBounds (controlRow (preset));
        right.removeFromRight (gap * 2);
        auto trig = right.removeFromRight (150);
        triggerCaption.setBounds (captionRow (trig));
        triggerStatus.setBounds (controlRow (trig));

        auto body = area.reduced (margin).withTrimmedTop (gap - margin + 4).withTrimmedBottom (8);
        const auto W = surface.getWidth();

        if (page == 0)
        {
            auto sideCol = body.removeFromRight (juce::jlimit (240, 360, W * 24 / 100));
            body.removeFromRight (gap);

            knobPanel = body.removeFromBottom (juce::jlimit (150, 200, body.getHeight() * 30 / 100));
            body.removeFromBottom (gap);
            duck.setBounds (body);

            // Knob row: Depth, Release, Sync (+ note), Curve, Band.
            auto k = knobPanel.reduced (10, 8);
            const int colW = k.getWidth() / 5;
            const auto knobColumn = [&] (juce::Label& caption, juce::Slider& knob)
            {
                auto c = k.removeFromLeft (colW);
                caption.setBounds (c.removeFromTop (18));
                knob.setBounds (c.withSizeKeepingCentre (std::min (c.getWidth(), 120), c.getHeight()));
            };
            knobColumn (depthCaption, depthKnob);
            knobColumn (releaseCaption, releaseKnob);
            {
                auto c = k.removeFromLeft (colW);
                syncCaption.setBounds (c.removeFromTop (18));
                auto inner = c.withSizeKeepingCentre (std::min (c.getWidth() - 12, 120), 64);
                syncToggle.setBounds (inner.removeFromTop (28));
                inner.removeFromTop (8);
                releaseDivBox.setBounds (inner.removeFromTop (26));
            }
            knobColumn (curveCaption, curveKnob);
            {
                auto c = k;
                bandCaption.setBounds (c.removeFromTop (18));
                auto inner = c.withSizeKeepingCentre (std::min (c.getWidth() - 12, 130), 28);
                fullButton.setBounds (inner.removeFromLeft (inner.getWidth() / 2));
                lowButton.setBounds (inner);
            }

            auto learnArea = sideCol.removeFromBottom (sideCol.getHeight() * 52 / 100);
            sideCol.removeFromBottom (gap);
            meter.setBounds (sideCol);
            learnButton.setBounds (learnArea.removeFromTop (34));
            learnArea.removeFromTop (gap);
            learnView.setBounds (learnArea);
        }
        else
        {
            settingsPanel = body.removeFromLeft (juce::jlimit (340, 560, W * 36 / 100));
            body.removeFromLeft (gap);
            report.setBounds (body.removeFromTop (body.getHeight() * 52 / 100));
            body.removeFromTop (gap);
            scan.setBounds (body);

            auto s = settingsPanel.reduced (10, 0).withTrimmedBottom (8);
            settingsTitle.setBounds (s.removeFromTop (24));
            const auto rowH = juce::jlimit (26, 44, s.getHeight() / 12);
            const auto captionW = juce::jlimit (100, 180, s.getWidth() * 34 / 100);
            const auto row = [&] (juce::Label& caption, juce::Component& control)
            {
                auto r = s.removeFromTop (rowH);
                caption.setBounds (r.removeFromLeft (captionW));
                control.setBounds (r.withSizeKeepingCentre (r.getWidth(), std::min (24, r.getHeight() - 4)));
            };
            row (attackCaption, attackSlider);
            row (holdCaption, holdSlider);
            row (thresholdCaption, thresholdSlider);
            row (triggerLpCaption, triggerLpSlider);
            row (sourceCaption, sourceBox);
            row (beatRateCaption, beatRateBox);
            row (crossoverCaption, crossoverSlider);
            row (mixCaption, mixSlider);
            row (outputCaption, outputSlider);
            row (lookaheadCaption, lookaheadBox);
            row (learnBarsCaption, learnBarsBox);
            row (learnGoalCaption, learnGoalBox);
        }
    }
}
