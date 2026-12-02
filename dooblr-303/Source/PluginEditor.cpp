#include "PluginEditor.h"
#include "Presets.h"

namespace dooblr303
{
    namespace id = params::id;
    using namespace ui;

    namespace
    {
        constexpr int baseW = 1080, baseH = 660;
        constexpr int headerH = 60, margin = 20, gap = 12, panelRowH = 120;
        constexpr float pi = juce::MathConstants<float>::pi;
        const char* topIds[6] { id::tuning, id::cutoff, id::resonance, id::envMod, id::decay, id::accent };
        const char* topNames[6] { "Tuning", "Cutoff", "Resonance", "Env Mod", "Decay", "Accent" };
        const char* advIds[5] { id::accentThreshold, id::slideTime, id::drive, id::swing, id::gateLength };
        const char* advNames[5] { "Accent Threshold", "Slide Time", "Filter Drive", "Swing", "Gate Length" };
        const char* keyNames[13] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B", "C" };
        bool isBlack (int i) { return i == 1 || i == 3 || i == 6 || i == 8 || i == 10; }
        int auditioning = -1;

        juce::RangedAudioParameter& paramRef (Dooblr303Processor& p, const char* pid) { return *p.apvts.getParameter (pid); }

        juce::StringArray patternLabels()
        {
            juce::StringArray s;
            for (int i = 1; i <= 8; ++i) s.add (juce::String (i));
            return s;
        }
    }

    Dooblr303Editor::Dooblr303Editor (Dooblr303Processor& p)
        : juce::AudioProcessorEditor (p), proc (p),
          waveformSwitch (paramRef (p, id::waveform), { "SAW", "SQUARE" }),
          modeSwitch (paramRef (p, id::seqMode), { "MIDI", "SEQ" }),
          patternSwitch (paramRef (p, id::pattern), patternLabels()),
          grid (p),
          slideCCSwitch (paramRef (p, id::slideCC), { "OFF", "CC 65 SLIDES" })
    {
        setLookAndFeel (&lnf);
        surface.setComponentID ("surface");
        surface.painter = [this] (juce::Graphics& g) { paintSurface (g); };
        addAndMakeVisible (surface);
        auto& apvts = proc.apvts;

        auto caption = [this] (juce::Label& l, const juce::String& text, float size, bool bold,
                               juce::Justification just, juce::Colour colour = Palette::textMuted)
        {
            l.setText (text, juce::dontSendNotification);
            l.setFont (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain));
            l.setJustificationType (just);
            l.setColour (juce::Label::textColourId, colour);
            l.setInterceptsMouseClicks (false, false);
            l.setMinimumHorizontalScale (0.7f);
            surface.addAndMakeVisible (l);
        };
        // Value boxes: transparent background and outline, textPrimary text (design 2.9).
        const auto flatValueBox = [] (juce::Slider& s)
        {
            s.setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
            s.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
            s.setColour (juce::Slider::textBoxTextColourId, Palette::textPrimary);
        };
        auto knob = [this, &apvts, flatValueBox] (juce::Slider& s, const char* pid)
        {
            flatValueBox (s);
            s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 16);
            s.setRotaryParameters (pi * 1.25f, pi * 2.75f, true);
            s.setVelocityModeParameters (0.15, 1, 0.0, true, juce::ModifierKeys::shiftModifier); // Shift = fine
            s.getProperties().set ("maxKnobDiameter", 54.0);                                     // 46 px knob (design 2.5)
            s.setComponentID (pid);
            surface.addAndMakeVisible (s);
            sliderAttachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, pid, s));
            if (auto* param = apvts.getParameter (pid))
            {
                s.setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));
                s.setTooltip (param->getName (64));
            }
        };

        // ---- header
        caption (titleLabel, JucePlugin_Name, 24.0f, true, juce::Justification::centredLeft, Palette::textPrimary);
        caption (subtitleLabel, "v" JucePlugin_VersionString, 13.0f, false, juce::Justification::centredLeft);
        subtitleLabel.setComponentID ("version");
        caption (outputCaption, "Output", 13.0f, false, juce::Justification::centredLeft);

        for (auto* tab : { &mainTab, &advancedTab })
        {
            tab->setClickingTogglesState (false);
            tab->setColour (juce::TextButton::buttonOnColourId, Palette::accent.withAlpha (0.45f));
            surface.addAndMakeVisible (*tab);
        }
        mainTab.setComponentID ("tab_main");
        advancedTab.setComponentID ("tab_advanced");
        mainTab.onClick = [this] { showPage (0); };
        advancedTab.onClick = [this] { showPage (1); };

        presetBox.setComponentID ("presets");
        presetBox.setTooltip ("Factory preset: sound and pattern");
        for (int i = 0; i < presets::count(); ++i)
            presetBox.addItem (presets::get (i).name, i + 1);
        presetBox.setSelectedId (proc.getCurrentProgram() + 1, juce::dontSendNotification);
        presetBox.onChange = [this]
        {
            if (presetBox.getSelectedId() > 0)
                proc.setCurrentProgram (presetBox.getSelectedId() - 1);
            grid.repaint();
        };
        surface.addAndMakeVisible (presetBox);

        flatValueBox (outputSlider);
        flatValueBox (lengthSlider);
        outputSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        outputSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 70, 20);
        outputSlider.setComponentID (id::volume);
        surface.addAndMakeVisible (outputSlider);
        sliderAttachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, id::volume, outputSlider));
        if (auto* param = apvts.getParameter (id::volume))
        {
            outputSlider.setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));
            outputSlider.setTooltip ("Output volume");
        }
        outputSlider.setVelocityModeParameters (0.15, 1, 0.0, true, juce::ModifierKeys::shiftModifier);

        // ---- SOUND
        for (int i = 0; i < 6; ++i)
        {
            knob (topKnobs[(size_t) i], topIds[i]);
            caption (topCaptions[(size_t) i], topNames[i], 12.0f, false, juce::Justification::centred);
        }
        caption (waveformCaption, "Waveform", 12.0f, false, juce::Justification::centredLeft);
        waveformSwitch.setComponentID (id::waveform);
        waveformSwitch.setTooltip ("Oscillator waveform");
        surface.addAndMakeVisible (waveformSwitch);

        // ---- PLAYBACK
        knob (tempoKnob, id::tempo);
        caption (tempoCaption, "Tempo", 12.0f, false, juce::Justification::centred);
        caption (modeCaption, "Mode", 12.0f, false, juce::Justification::centredLeft);
        modeSwitch.setComponentID (id::seqMode);
        modeSwitch.setTooltip ("MIDI: play the voice from MIDI. SEQ: the sequencer plays it (MIDI notes still sound).");
        surface.addAndMakeVisible (modeSwitch);
        caption (transposeCaption, "Transpose", 12.0f, false, juce::Justification::centred);
        transposeDownKey.faceText = "-";
        transposeUpKey.faceText = "+";
        transposeDownKey.setComponentID ("key_transpose_down");
        transposeUpKey.setComponentID ("key_transpose_up");
        transposeDownKey.setTooltip ("Transpose down a semitone");
        transposeUpKey.setTooltip ("Transpose up a semitone");
        transposeDownKey.onPress = [this] { setTransposeBy (-1); };
        transposeUpKey.onPress = [this] { setTransposeBy (1); };
        transposeValue.setComponentID ("transpose_value");
        caption (transposeValue, "+0 st", 13.0f, false, juce::Justification::centred, Palette::textPrimary);

        // ---- SEQUENCER
        caption (patternCaption, "Pattern", 12.0f, false, juce::Justification::centredLeft);
        patternSwitch.setComponentID (id::pattern);
        patternSwitch.setTooltip ("Pattern slot 1 to 8");
        surface.addAndMakeVisible (patternSwitch);

        grid.setComponentID ("steps");
        grid.setTooltip ("Click a step to select it. Pitch row: drag or scroll. Other rows: click to change.");
        grid.onSelect = [this] (int) { refreshFromProcessor(); };
        grid.onEdit = [this] { refreshFromProcessor(); };
        surface.addAndMakeVisible (grid);

        clearKey.setComponentID ("key_clear");
        clearKey.setTooltip ("Clear the selected pattern");
        clearKey.onPress = [this]
        {
            proc.patterns.clear (proc.getCurrentPatternIndex());
            refreshFromProcessor();
        };
        runKey.setComponentID ("key_run");
        runKey.setTooltip ("Run or stop the sequencer (the host transport also drives it)");
        runKey.lit = [this] { return proc.isSequencerRunning(); };
        runKey.onPress = [this]
        {
            if (auto* r = proc.apvts.getParameter (id::run))
                r->setValueNotifyingHost (r->getValue() >= 0.5f ? 0.0f : 1.0f);
        };

        for (int i = 0; i < 13; ++i)
        {
            auto key = std::make_unique<KeyButton> (keyNames[i]);
            key->setComponentID ("note_" + juce::String (i));
            key->blackKey = isBlack (i);
            key->setTooltip ("Write " + juce::String (keyNames[i]) + " into the selected step");
            key->lit = [this, i]
            {
                const auto s = selectedStep();
                return s.time == seq::Time::note && s.note == i;
            };
            key->onPress = [this, i] { pressKey (i); };
            key->onRelease = [this]
            {
                if (auditioning >= 0) proc.auditionNote (auditioning, false);
                auditioning = -1;
            };
            surface.addAndMakeVisible (*key);
            noteKeys[(size_t) i] = std::move (key);
        }

        timeKey.setComponentID ("key_time");
        timeKey.setTooltip ("Selected step: note, tie or rest");
        timeKey.onPress = [this]
        {
            editSelected ([] (seq::Step& s)
            {
                s.time = s.time == seq::Time::note ? seq::Time::tie : (s.time == seq::Time::tie ? seq::Time::rest : seq::Time::note);
            });
        };
        downKey.setComponentID ("key_down");
        downKey.setTooltip ("Selected step: an octave down");
        downKey.lit = [this] { return selectedStep().octave < 0; };
        downKey.onPress = [this] { editSelected ([] (seq::Step& s) { s.octave = s.octave < 0 ? 0 : -1; }); };
        upKey.setComponentID ("key_up");
        upKey.setTooltip ("Selected step: an octave up");
        upKey.lit = [this] { return selectedStep().octave > 0; };
        upKey.onPress = [this] { editSelected ([] (seq::Step& s) { s.octave = s.octave > 0 ? 0 : 1; }); };
        accentKey.setComponentID ("key_accent");
        accentKey.setTooltip ("Selected step: accent");
        accentKey.litColour = Palette::dynamic;
        accentKey.lit = [this] { return selectedStep().accent; };
        accentKey.onPress = [this] { editSelected ([] (seq::Step& s) { s.accent = ! s.accent; }); };
        slideKey.setComponentID ("key_slide");
        slideKey.setTooltip ("Selected step: slide into the next note");
        slideKey.litColour = bandColour (0);
        slideKey.lit = [this] { return selectedStep().slide; };
        slideKey.onPress = [this] { editSelected ([] (seq::Step& s) { s.slide = ! s.slide; }); };
        backKey.setComponentID ("key_back");
        backKey.setTooltip ("Select the previous step");
        backKey.onPress = [this]
        {
            const int len = proc.patterns.getLength (proc.getCurrentPatternIndex());
            grid.setSelected ((grid.getSelected() + len - 1) % len);
        };
        nextKey.setComponentID ("key_next");
        nextKey.setTooltip ("Select the next step");
        nextKey.onPress = [this]
        {
            const int len = proc.patterns.getLength (proc.getCurrentPatternIndex());
            grid.setSelected ((grid.getSelected() + 1) % len);
        };
        for (auto* k : { &clearKey, &runKey, &transposeDownKey, &transposeUpKey, &timeKey, &downKey, &upKey, &accentKey, &slideKey, &backKey, &nextKey })
            surface.addAndMakeVisible (*k);

        // ---- advanced page
        for (int i = 0; i < 5; ++i)
        {
            knob (advKnobs[(size_t) i], advIds[i]);
            caption (advCaptions[(size_t) i], advNames[i], 12.0f, false, juce::Justification::centred);
        }
        caption (oversamplingCaption, "Oversampling", 12.0f, false, juce::Justification::centredLeft);
        oversamplingBox.setComponentID (id::oversampling);
        oversamplingBox.setTooltip ("Oversampling");
        oversamplingBox.addItemList (params::oversamplingNames(), 1);
        surface.addAndMakeVisible (oversamplingBox);
        comboAttachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, id::oversampling, oversamplingBox));
        caption (slideCCCaption, "MIDI slide pedal", 12.0f, false, juce::Justification::centredLeft);
        slideCCSwitch.setComponentID (id::slideCC);
        slideCCSwitch.setTooltip ("MIDI CC 65 slides the held notes when on");
        surface.addAndMakeVisible (slideCCSwitch);
        caption (lengthCaption, "Pattern 1 length", 12.0f, false, juce::Justification::centredLeft);
        lengthSlider.setComponentID ("pattern_length");
        lengthSlider.setTooltip ("Number of steps in the selected pattern");
        lengthSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        lengthSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 70, 20);
        lengthSlider.setRange (1.0, 16.0, 1.0);
        lengthSlider.setTextValueSuffix (" steps");
        lengthSlider.setDoubleClickReturnValue (true, 16.0);
        lengthSlider.onValueChange = [this]
        {
            proc.patterns.setLength (proc.getCurrentPatternIndex(), (int) lengthSlider.getValue());
            grid.repaint();
        };
        surface.addAndMakeVisible (lengthSlider);

        mainOnly = { &tempoKnob, &tempoCaption, &modeCaption, &modeSwitch, &transposeCaption, &transposeDownKey, &transposeUpKey, &transposeValue,
                     &waveformCaption, &waveformSwitch, &patternCaption, &patternSwitch,
                     &grid, &clearKey, &runKey, &timeKey, &downKey, &upKey, &accentKey, &slideKey, &backKey, &nextKey };
        for (auto& k : topKnobs) mainOnly.push_back (&k);
        for (auto& c : topCaptions) mainOnly.push_back (&c);
        for (auto& k : noteKeys) mainOnly.push_back (k.get());
        advancedOnly = { &oversamplingCaption, &oversamplingBox, &slideCCCaption, &slideCCSwitch, &lengthCaption, &lengthSlider };
        for (auto& k : advKnobs) advancedOnly.push_back (&k);
        for (auto& c : advCaptions) advancedOnly.push_back (&c);

        showPage (0);
        refreshFromProcessor();

        setResizable (true, true);
        setResizeLimits (940, 600, 2400, 1400);
        if (auto* c = getConstrainer()) c->setFixedAspectRatio (0.0);
        setSize (baseW, baseH);
        startTimerHz (30);
    }

    Dooblr303Editor::~Dooblr303Editor()
    {
        stopTimer();
        if (auditioning >= 0) proc.auditionNote (auditioning, false);
        auditioning = -1;
        setLookAndFeel (nullptr);
    }

    void Dooblr303Editor::showPage (int index)
    {
        page = juce::jlimit (0, 1, index);
        for (auto* c : mainOnly) c->setVisible (page == 0);
        for (auto* c : advancedOnly) c->setVisible (page == 1);
        mainTab.setToggleState (page == 0, juce::dontSendNotification);
        advancedTab.setToggleState (page == 1, juce::dontSendNotification);
        surface.repaint();
    }

    seq::Step Dooblr303Editor::selectedStep() const
    {
        return proc.patterns.get (proc.getCurrentPatternIndex(), grid.getSelected());
    }

    void Dooblr303Editor::editSelected (const std::function<void (seq::Step&)>& fn)
    {
        auto s = selectedStep();
        fn (s);
        proc.patterns.set (proc.getCurrentPatternIndex(), grid.getSelected(), s);
        refreshFromProcessor();
    }

    void Dooblr303Editor::pressKey (int noteIndex)
    {
        editSelected ([noteIndex] (seq::Step& s) { s.note = juce::jlimit (0, 12, noteIndex); s.time = seq::Time::note; });
        if (auditioning >= 0) proc.auditionNote (auditioning, false);
        auditioning = juce::jlimit (0, 127, selectedStep().midiNote ((int) std::lround (proc.apvts.getRawParameterValue (id::transpose)->load())));
        proc.auditionNote (auditioning, true);
    }

    void Dooblr303Editor::setTransposeBy (int delta)
    {
        if (auto* t = proc.apvts.getParameter (id::transpose))
        {
            const float now = t->convertFrom0to1 (t->getValue());
            t->setValueNotifyingHost (t->convertTo0to1 (juce::jlimit (-12.0f, 12.0f, now + (float) delta)));
        }
        refreshFromProcessor();
    }

    juce::String Dooblr303Editor::statusText() const
    {
        const bool seqOn = proc.apvts.getRawParameterValue (id::seqMode)->load() >= 0.5f;
        const bool running = proc.isSequencerRunning();
        return ! seqOn ? "MIDI input"
             : (! running ? "Sequencer stopped"
             : (proc.isHostDriving() ? "Sequencer  host sync"
             : "Sequencer  " + juce::String (proc.apvts.getRawParameterValue (id::tempo)->load(), 1) + " BPM"));
    }

    void Dooblr303Editor::refreshFromProcessor()
    {
        const int pat = proc.getCurrentPatternIndex();
        const auto s = selectedStep();
        timeKey.faceText = "Time: " + juce::String (s.time == seq::Time::note ? "Note" : (s.time == seq::Time::tie ? "Tie" : "Rest"));
        runKey.faceText = proc.isSequencerRunning() ? "Stop" : "Run";
        const int tr = (int) std::lround (proc.apvts.getRawParameterValue (id::transpose)->load());
        transposeValue.setText ((tr > 0 ? "+" : "") + juce::String (tr) + " st", juce::dontSendNotification);
        lengthCaption.setText ("Pattern " + juce::String (pat + 1) + " length", juce::dontSendNotification);
        lengthSlider.setValue (proc.patterns.getLength (pat), juce::dontSendNotification);
        presetBox.setSelectedId (proc.getCurrentProgram() + 1, juce::dontSendNotification);
        // The tempo is ignored while the host drives the clock: dim it (still live) and say why.
        tempoKnob.setAlpha (proc.isHostDriving() ? 0.55f : 1.0f);
        tempoKnob.setTooltip (proc.isHostDriving() ? "Tempo: ignored while the host transport drives the sequencer" : "Tempo");
        grid.repaint();
        for (auto* k : { &runKey, &timeKey, &downKey, &upKey, &accentKey, &slideKey })
            k->repaint();
        for (auto& k : noteKeys) k->repaint();
        surface.repaint (statusArea.expanded (4));
    }

    void Dooblr303Editor::timerCallback()
    {
        const int pat = proc.getCurrentPatternIndex();
        const int step = proc.isSequencerRunning() ? proc.getPlayingStep() : -1;
        const bool running = proc.isSequencerRunning();
        if (pat != lastPattern || proc.getCurrentProgram() != lastProgram || running != lastRunning)
        {
            lastPattern = pat;
            lastProgram = proc.getCurrentProgram();
            lastRunning = running;
            refreshFromProcessor();
        }
        if (step != lastStep)
        {
            lastStep = step;
            grid.repaint();
        }
        tempoKnob.setAlpha (proc.isHostDriving() ? 0.55f : 1.0f);
        const bool seqOn = proc.apvts.getRawParameterValue (id::seqMode)->load() >= 0.5f;
        const int statusHash = (seqOn ? 1 : 0) + (running ? 2 : 0) + (proc.isHostDriving() ? 4 : 0)
                             + 8 * (int) std::lround (proc.apvts.getRawParameterValue (id::tempo)->load() * 10.0f);
        if (statusHash != lastStatus)
        {
            lastStatus = statusHash;
            surface.repaint (statusArea.expanded (4));
        }
    }

    juce::StringArray Dooblr303Editor::getPaintedText() const
    {
        juce::StringArray t { "SOUND", "PLAYBACK", "SEQUENCER", "FEEL", "VOICE AND INPUT", "PATTERN",
                              "MIDI input", "Sequencer stopped", "Sequencer  host sync", "Sequencer  125.0 BPM" };
        for (int r = 0; r < StepGrid::numRows; ++r) t.add (StepGrid::rowName (r));
        for (int i = 1; i <= 16; ++i) t.add (juce::String (i));
        for (const char* s : { "UP", "DOWN", "NOTE", "TIE", "REST" }) t.add (s);
        return t;
    }

    // ------------------------------------------------------------------ layout

    void Dooblr303Editor::resized()
    {
        surfaceScale = juce::jlimit (0.8f, 2.0f, std::min ((float) getWidth() / (float) baseW, (float) getHeight() / (float) baseH));
        surface.setTransform ({});
        surface.setBounds (0, 0, juce::roundToInt ((float) getWidth() / surfaceScale), juce::roundToInt ((float) getHeight() / surfaceScale));
        surface.setTransform (juce::AffineTransform::scale (surfaceScale));
        layoutSurface();
    }

    void Dooblr303Editor::layoutSurface()
    {
        const int W = surface.getWidth(), H = surface.getHeight();

        // ---- header: title column | tabs | presets | ... | Output
        auto header = juce::Rectangle<int> (0, 0, W, headerH).reduced (32, 0);
        auto titleCol = header.removeFromLeft (172);
        titleLabel.setBounds (titleCol.withHeight (headerH * 3 / 5).withY (4));
        subtitleLabel.setBounds (titleCol.withY (4 + headerH * 3 / 5).withHeight (headerH * 2 / 5 - 8));
        header.removeFromLeft (12);
        auto tabs = header.removeFromLeft (172).withSizeKeepingCentre (172, 26);
        mainTab.setBounds (tabs.removeFromLeft (82));
        tabs.removeFromLeft (8);
        advancedTab.setBounds (tabs.removeFromLeft (82));
        header.removeFromLeft (16);
        presetBox.setBounds (header.removeFromLeft (juce::jlimit (170, 230, header.getWidth() / 3)).withSizeKeepingCentre (juce::jlimit (170, 230, header.getWidth() / 3), 26));
        auto output = header.removeFromRight (52 + juce::jlimit (150, 220, header.getWidth() - 52 - 40));
        outputCaption.setBounds (output.removeFromLeft (52).withSizeKeepingCentre (52, 20));
        outputSlider.setBounds (output.withSizeKeepingCentre (output.getWidth(), 20));

        // ---- body
        const auto body = juce::Rectangle<int> (margin, headerH + gap, W - 2 * margin, H - headerH - gap - 16);
        const int innerPad = 14, titleH = 26;
        const auto content = [&] (juce::Rectangle<int> panel)
        {
            return panel.reduced (innerPad, 0).withTrimmedTop (titleH).withTrimmedBottom (10);
        };
        const auto placeKnob = [] (juce::Label& cap, juce::Slider& s, juce::Rectangle<int> cell)
        {
            cap.setBounds (cell.removeFromTop (16));
            s.setBounds (cell);
        };

        // Main page: SOUND | PLAYBACK, then SEQUENCER
        const int rowW = body.getWidth() - gap;
        const int soundW = juce::jlimit (640, 800, rowW * 62 / 100);
        soundPanel = { body.getX(), body.getY(), soundW, panelRowH };
        playbackPanel = { soundPanel.getRight() + gap, body.getY(), rowW - soundW, panelRowH };
        sequencerPanel = { body.getX(), soundPanel.getBottom() + gap, body.getWidth(), body.getBottom() - soundPanel.getBottom() - gap };

        {
            auto c = content (soundPanel);
            auto wave = c.removeFromLeft (140);
            waveformCaption.setBounds (wave.removeFromTop (16));
            waveformSwitch.setBounds (wave.withSizeKeepingCentre (wave.getWidth(), 34).translated (0, -6));
            c.removeFromLeft (10);
            const int kw = c.getWidth() / 6;
            for (int i = 0; i < 6; ++i)
                placeKnob (topCaptions[(size_t) i], topKnobs[(size_t) i], c.removeFromLeft (kw));
        }
        {
            auto c = content (playbackPanel);
            const int third = c.getWidth() / 3;
            auto modeCol = c.removeFromLeft (third).reduced (4, 0);
            modeCaption.setBounds (modeCol.removeFromTop (16));
            modeSwitch.setBounds (modeCol.withSizeKeepingCentre (modeCol.getWidth(), 34).translated (0, -6));
            placeKnob (tempoCaption, tempoKnob, c.removeFromLeft (third));
            auto tr = c.reduced (4, 0);
            transposeCaption.setBounds (tr.removeFromTop (16));
            auto row = tr.withSizeKeepingCentre (tr.getWidth(), 30).translated (0, -6);
            transposeDownKey.setBounds (row.removeFromLeft (34));
            transposeUpKey.setBounds (row.removeFromRight (34));
            transposeValue.setBounds (row);
        }

        // SEQUENCER panel
        {
            auto p = sequencerPanel.reduced (innerPad, 0);
            auto top = p.removeFromTop (40).withTrimmedTop (6);
            patternCaption.setBounds (top.removeFromLeft (46).withSizeKeepingCentre (46, 28).translated (96, 0));
            patternSwitch.setBounds (juce::Rectangle<int> (284, 28).withPosition (patternCaption.getRight() + 6, top.getY() + 3));
            statusArea = top.removeFromRight (220).withSizeKeepingCentre (220, 24);

            p.removeFromBottom (12);
            keyboardArea = p.removeFromBottom (64);
            p.removeFromBottom (8);
            auto keysRow = p.removeFromBottom (34);
            p.removeFromBottom (8);
            grid.setBounds (p);

            // transport and step-edit keys
            transportArea = keysRow;
            auto left = keysRow;
            runKey.setBounds (left.removeFromLeft (90));
            left.removeFromLeft (6);
            clearKey.setBounds (left.removeFromLeft (80));
            left.removeFromLeft (14);
            backKey.setBounds (left.removeFromLeft (70));
            left.removeFromLeft (6);
            nextKey.setBounds (left.removeFromLeft (104));
            auto right = keysRow.removeFromRight (104 + 6 + 64 + 6 + 64 + 6 + 76 + 6 + 70);
            editKeysArea = right;
            timeKey.setBounds (right.removeFromLeft (104));
            right.removeFromLeft (6);
            downKey.setBounds (right.removeFromLeft (64));
            right.removeFromLeft (6);
            upKey.setBounds (right.removeFromLeft (64));
            right.removeFromLeft (6);
            accentKey.setBounds (right.removeFromLeft (76));
            right.removeFromLeft (6);
            slideKey.setBounds (right.removeFromLeft (70));

            // chromatic keys: black keys on the upper row, white keys below
            auto kb = keyboardArea;
            const int whiteW = kb.getWidth() / 8;
            const int rowH = (kb.getHeight() - 4) / 2;
            const int blackY = kb.getY(), whiteY = kb.getY() + rowH + 4;
            int white = 0;
            for (int i = 0; i < 13; ++i)
            {
                if (isBlack (i))
                    noteKeys[(size_t) i]->setBounds (juce::Rectangle<int> (whiteW * 3 / 4, rowH)
                                                         .withCentre ({ kb.getX() + whiteW * white, blackY + rowH / 2 }));
                else
                {
                    noteKeys[(size_t) i]->setBounds (kb.getX() + whiteW * white + 1, whiteY, whiteW - 2, rowH);
                    ++white;
                }
            }
        }

        // ---- Advanced page: FEEL | VOICE AND INPUT, then PATTERN
        {
            const int feelW = juce::jlimit (560, 720, rowW * 60 / 100);
            feelPanel = { body.getX(), body.getY(), feelW, panelRowH };
            voicePanel = { feelPanel.getRight() + gap, body.getY(), rowW - feelW, panelRowH };
            patternPanel = { body.getX(), feelPanel.getBottom() + gap, body.getWidth(), 96 };

            auto c = content (feelPanel);
            const int aw = c.getWidth() / 5;
            for (int i = 0; i < 5; ++i)
                placeKnob (advCaptions[(size_t) i], advKnobs[(size_t) i], c.removeFromLeft (aw));

            auto v = content (voicePanel);
            auto os = v.removeFromLeft (v.getWidth() / 2).reduced (4, 0);
            oversamplingCaption.setBounds (os.removeFromTop (16));
            oversamplingBox.setBounds (os.withSizeKeepingCentre (juce::jmin (os.getWidth(), 150), 28).translated (0, -6).withX (os.getX()));
            auto cc = v.reduced (4, 0);
            slideCCCaption.setBounds (cc.removeFromTop (16));
            slideCCSwitch.setBounds (cc.withSizeKeepingCentre (juce::jmin (cc.getWidth(), 210), 34).translated (0, -6).withX (cc.getX()));

            auto pc = content (patternPanel).withTrimmedTop (0);
            lengthCaption.setBounds (pc.removeFromTop (16));
            lengthSlider.setBounds (pc.removeFromTop (30).withWidth (juce::jmin (pc.getWidth(), 440)));
        }
    }

    // ------------------------------------------------------------------ painting

    void Dooblr303Editor::paint (juce::Graphics& g) { g.fillAll (Palette::background); }

    void Dooblr303Editor::paintSurface (juce::Graphics& g)
    {
        const auto b = surface.getLocalBounds().toFloat();
        g.fillAll (Palette::background);

        // Header: panel strip, brand bar, 1 px separator
        g.setColour (Palette::panel);
        g.fillRect (0, 0, surface.getWidth(), headerH);
        g.setColour (Palette::accent);
        g.fillRect (juce::Rectangle<int> (20, 14, 3, headerH - 28));
        g.setColour (Palette::divider);
        g.fillRect (0, headerH - 1, surface.getWidth(), 1);

        const auto panelWithTitle = [&g] (juce::Rectangle<int> r, const juce::String& title)
        {
            g.setColour (Palette::panel);
            g.fillRoundedRectangle (r.toFloat(), 6.0f);
            g.setColour (Palette::textMuted);
            g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
            g.drawText (title, r.getX() + 14, r.getY() + 8, r.getWidth() - 28, 14, juce::Justification::centredLeft);
        };

        if (page == 1)
        {
            panelWithTitle (feelPanel, "FEEL");
            panelWithTitle (voicePanel, "VOICE AND INPUT");
            panelWithTitle (patternPanel, "PATTERN");
            return;
        }

        panelWithTitle (soundPanel, "SOUND");
        panelWithTitle (playbackPanel, "PLAYBACK");
        panelWithTitle (sequencerPanel, "SEQUENCER");

        // Sequencer status (what drives the voice right now), with a state dot
        {
            const bool seqOn = proc.apvts.getRawParameterValue (id::seqMode)->load() >= 0.5f;
            const bool running = proc.isSequencerRunning();
            auto r = statusArea;
            g.setColour (seqOn && running ? Palette::accent : Palette::textMuted.withAlpha (0.6f));
            g.fillEllipse (juce::Rectangle<float> (8.0f, 8.0f).withCentre ({ (float) r.getRight() - 4.0f, (float) r.getCentreY() }));
            g.setColour (Palette::textPrimary);
            g.setFont (juce::FontOptions (13.0f));
            g.drawFittedText (statusText(), r.withTrimmedRight (16), juce::Justification::centredRight, 1, 0.7f);
        }
        juce::ignoreUnused (b);
    }
}
