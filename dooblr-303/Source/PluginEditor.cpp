#include "PluginEditor.h"
#include "Presets.h"

namespace dooblr303
{
    namespace id = params::id;
    using namespace ui;

    namespace
    {
        constexpr int baseW = 1080, baseH = 660;
        constexpr float pi = juce::MathConstants<float>::pi;
        const char* topIds[6] { id::tuning, id::cutoff, id::resonance, id::envMod, id::decay, id::accent };
        const char* topNames[6] { "TUNING", "CUT OFF FREQ", "RESONANCE", "ENV MOD", "DECAY", "ACCENT" };
        const char* advIds[5] { id::accentThreshold, id::slideTime, id::drive, id::swing, id::gateLength };
        const char* advNames[5] { "ACCENT THRESHOLD", "SLIDE TIME", "FILTER DRIVE", "SWING", "GATE LENGTH" };
        const char* keyNames[13] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B", "C" };
        bool isBlack (int i) { return i == 1 || i == 3 || i == 6 || i == 8 || i == 10; }
        int auditioning = -1;
    }

    Dooblr303Editor::Dooblr303Editor (Dooblr303Processor& p)
        : juce::AudioProcessorEditor (p), proc (p), grid (p)
    {
        setLookAndFeel (&lnf);
        surface.painter = [this] (juce::Graphics& g) { paintSurface (g); };
        addAndMakeVisible (surface);
        auto& apvts = proc.apvts;

        auto caption = [this] (juce::Label& l, const juce::String& text, bool onDark)
        {
            l.setText (text, juce::dontSendNotification);
            l.setFont (panelFont (12.5f, true));
            l.setJustificationType (juce::Justification::centred);
            l.setColour (juce::Label::textColourId, onDark ? juce::Colours::white : Palette::ink);
            l.setInterceptsMouseClicks (false, false);
            l.setMinimumHorizontalScale (0.6f);
            surface.addAndMakeVisible (l);
        };
        auto knob = [this, &apvts] (juce::Slider& s, const char* pid, bool textBox)
        {
            s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            s.setTextBoxStyle (textBox ? juce::Slider::TextBoxBelow : juce::Slider::NoTextBox, false, 90, 16);
            s.setRotaryParameters (pi * 1.25f, pi * 2.75f, true);
            s.setComponentID (pid);
            surface.addAndMakeVisible (s);
            sliderAttachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, pid, s));
            if (auto* param = apvts.getParameter (pid))
                s.setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));
        };

        // ---- top row
        for (int i = 0; i < 6; ++i)
        {
            knob (topKnobs[(size_t) i], topIds[i], true);
            caption (topCaptions[(size_t) i], topNames[i], false);
        }
        caption (waveformCaption, "WAVEFORM", false);
        waveformSwitch.setComponentID (id::waveform);
        surface.addAndMakeVisible (waveformSwitch);
        buttonAttachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, id::waveform, waveformSwitch));

        for (auto* tab : { &mainTab, &advancedTab })
        {
            tab->setColour (juce::TextButton::textColourOnId, juce::Colours::white);
            surface.addAndMakeVisible (*tab);
        }
        mainTab.setComponentID ("tab_main");
        advancedTab.setComponentID ("tab_advanced");
        mainTab.onClick = [this] { showPage (0); };
        advancedTab.onClick = [this] { showPage (1); };

        presetBox.setComponentID ("presets");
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

        // ---- middle band
        knob (tempoKnob, id::tempo, true);
        knob (patternKnob, id::pattern, false);
        knob (modeKnob, id::seqMode, false);
        knob (volumeKnob, id::volume, true);
        patternKnob.getProperties().set ("selector", true);
        patternKnob.getProperties().set ("positions", 8);
        modeKnob.getProperties().set ("selector", true);
        modeKnob.getProperties().set ("positions", 2);
        modeKnob.setRotaryParameters (pi * (2.0f - 1.0f / 3.0f), pi * (2.0f + 1.0f / 3.0f), true);
        caption (tempoCaption, "TEMPO", false);
        caption (patternCaption, "PATTERN", false);
        caption (modeCaption, "MODE", false);
        caption (volumeCaption, "VOLUME", false);

        // ---- step strip
        grid.setComponentID ("steps");
        grid.onSelect = [this] (int) { refreshFromProcessor(); };
        grid.onEdit = [this] { refreshFromProcessor(); };
        surface.addAndMakeVisible (grid);

        // ---- key section
        clearKey.setComponentID ("key_clear");
        clearKey.onPress = [this]
        {
            proc.patterns.clear (proc.getCurrentPatternIndex());
            refreshFromProcessor();
        };
        runKey.setComponentID ("key_run");
        runKey.ledOn = [this] { return proc.isSequencerRunning(); };
        runKey.onPress = [this]
        {
            if (auto* r = proc.apvts.getParameter (id::run))
                r->setValueNotifyingHost (r->getValue() >= 0.5f ? 0.0f : 1.0f);
        };

        transposeDownKey.caption = {};
        transposeUpKey.caption = {};
        transposeDownKey.faceText = "-";
        transposeUpKey.faceText = "+";
        transposeDownKey.setComponentID ("key_transpose_down");
        transposeUpKey.setComponentID ("key_transpose_up");
        transposeDownKey.onPress = [this] { setTransposeBy (-1); };
        transposeUpKey.onPress = [this] { setTransposeBy (1); };
        transposeValue.setComponentID ("transpose_value");
        caption (transposeValue, "TRANSPOSE", true);

        for (int i = 0; i < 13; ++i)
        {
            auto key = std::make_unique<PanelKey> (keyNames[i]);
            key->setComponentID ("note_" + juce::String (i));
            key->ledOn = [this, i]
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
        timeKey.onPress = [this]
        {
            editSelected ([] (seq::Step& s)
            {
                s.time = s.time == seq::Time::note ? seq::Time::tie : (s.time == seq::Time::tie ? seq::Time::rest : seq::Time::note);
            });
        };
        downKey.setComponentID ("key_down");
        downKey.ledOn = [this] { return selectedStep().octave < 0; };
        downKey.onPress = [this] { editSelected ([] (seq::Step& s) { s.octave = s.octave < 0 ? 0 : -1; }); };
        upKey.setComponentID ("key_up");
        upKey.ledOn = [this] { return selectedStep().octave > 0; };
        upKey.onPress = [this] { editSelected ([] (seq::Step& s) { s.octave = s.octave > 0 ? 0 : 1; }); };
        accentKey.setComponentID ("key_accent");
        accentKey.ledOn = [this] { return selectedStep().accent; };
        accentKey.onPress = [this] { editSelected ([] (seq::Step& s) { s.accent = ! s.accent; }); };
        slideKey.setComponentID ("key_slide");
        slideKey.ledOn = [this] { return selectedStep().slide; };
        slideKey.onPress = [this] { editSelected ([] (seq::Step& s) { s.slide = ! s.slide; }); };
        backKey.setComponentID ("key_back");
        backKey.onPress = [this]
        {
            const int len = proc.patterns.getLength (proc.getCurrentPatternIndex());
            grid.setSelected ((grid.getSelected() + len - 1) % len);
        };
        nextKey.setComponentID ("key_next");
        nextKey.onPress = [this]
        {
            const int len = proc.patterns.getLength (proc.getCurrentPatternIndex());
            grid.setSelected ((grid.getSelected() + 1) % len);
        };
        for (auto* k : { &clearKey, &runKey, &transposeDownKey, &transposeUpKey, &timeKey, &downKey, &upKey, &accentKey, &slideKey, &backKey, &nextKey })
            surface.addAndMakeVisible (*k);

        // ---- advanced page
        caption (advancedTitle, "ADVANCED", false);
        advancedTitle.setFont (panelFont (16.0f, true));
        for (int i = 0; i < 5; ++i)
        {
            knob (advKnobs[(size_t) i], advIds[i], true);
            caption (advCaptions[(size_t) i], advNames[i], false);
        }
        caption (oversamplingCaption, "OVERSAMPLING", false);
        oversamplingBox.setComponentID (id::oversampling);
        oversamplingBox.addItemList (params::oversamplingNames(), 1);
        surface.addAndMakeVisible (oversamplingBox);
        comboAttachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, id::oversampling, oversamplingBox));
        caption (slideCCCaption, "MIDI SLIDE PEDAL", false);
        slideCCSwitch.setComponentID (id::slideCC);
        surface.addAndMakeVisible (slideCCSwitch);
        buttonAttachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, id::slideCC, slideCCSwitch));
        caption (lengthCaption, "PATTERN LENGTH", false);
        lengthSlider.setComponentID ("pattern_length");
        lengthSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        lengthSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 70, 20);
        lengthSlider.setRange (1.0, 16.0, 1.0);
        lengthSlider.setTextValueSuffix (" steps");
        lengthSlider.onValueChange = [this]
        {
            proc.patterns.setLength (proc.getCurrentPatternIndex(), (int) lengthSlider.getValue());
            grid.repaint();
        };
        surface.addAndMakeVisible (lengthSlider);

        mainOnly = { &tempoKnob, &patternKnob, &modeKnob, &volumeKnob, &tempoCaption, &patternCaption, &modeCaption, &volumeCaption,
                     &grid, &clearKey, &runKey, &transposeDownKey, &transposeUpKey, &transposeValue, &timeKey, &downKey, &upKey,
                     &accentKey, &slideKey, &backKey, &nextKey };
        for (auto& k : noteKeys) mainOnly.push_back (k.get());
        advancedOnly = { &advancedTitle, &oversamplingCaption, &oversamplingBox, &slideCCCaption, &slideCCSwitch, &lengthCaption, &lengthSlider };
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

    void Dooblr303Editor::refreshFromProcessor()
    {
        const int pat = proc.getCurrentPatternIndex();
        const auto s = selectedStep();
        timeKey.faceText = s.time == seq::Time::note ? "NOTE" : (s.time == seq::Time::tie ? "TIE" : "REST");
        const int tr = (int) std::lround (proc.apvts.getRawParameterValue (id::transpose)->load());
        transposeValue.setText ("TRANSPOSE " + juce::String (tr > 0 ? "+" : "") + juce::String (tr), juce::dontSendNotification);
        lengthCaption.setText ("PATTERN " + juce::String (pat + 1) + " LENGTH", juce::dontSendNotification);
        lengthSlider.setValue (proc.patterns.getLength (pat), juce::dontSendNotification);
        presetBox.setSelectedId (proc.getCurrentProgram() + 1, juce::dontSendNotification);
        tempoKnob.setAlpha (proc.isHostDriving() ? 0.55f : 1.0f);
        grid.repaint();
        for (auto* k : { &runKey, &timeKey, &downKey, &upKey, &accentKey, &slideKey })
            k->repaint();
        for (auto& k : noteKeys) k->repaint();
        surface.repaint (patternKnobArea);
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
        runKey.repaint();
        const bool seqOn = proc.apvts.getRawParameterValue (id::seqMode)->load() >= 0.5f;
        const int statusHash = (seqOn ? 1 : 0) + (running ? 2 : 0) + (proc.isHostDriving() ? 4 : 0)
                             + 8 * (int) std::lround (proc.apvts.getRawParameterValue (id::tempo)->load() * 10.0f);
        if (statusHash != lastStatus)
        {
            lastStatus = statusHash;
            surface.repaint (brandArea);
            surface.repaint (modeKnobArea.expanded (40));
        }
    }

    juce::StringArray Dooblr303Editor::getPaintedText() const
    {
        juce::StringArray t { "dooblr", "dooblr-303", "acid bass synthesizer", "MIDI INPUT", "SEQUENCER STOPPED", "SEQUENCER  HOST SYNC", "SEQUENCER  125.0 BPM", "SLOW", "FAST", "MIN", "MAX", "MIDI", "SEQ" };
        for (int i = 1; i <= 8; ++i) t.add (juce::String (i));
        for (int r = 0; r < StepGrid::numRows; ++r) t.add (StepGrid::rowName (r));
        t.add ("PATTERN 1");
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
        topBand = { 0, 0, W, 124 };
        middleBand = { 0, 124, W, 146 };
        keySection = { 12, H - 262, W - 24, 252 };
        const int gridTop = middleBand.getBottom() + 4;
        const auto gridArea = juce::Rectangle<int> (12, gridTop, W - 24, keySection.getY() - 8 - gridTop);
        advancedArea = juce::Rectangle<int> (12, middleBand.getY() + 8, W - 24, H - middleBand.getY() - 18);

        // Top band: waveform | six knobs | tabs, presets, brand
        waveformCaption.setBounds (20, 10, 200, 16);
        waveformSwitch.setBounds (24, 30, 196, 42);
        const int rightW = 300;
        auto knobs = juce::Rectangle<int> (250, 0, W - 250 - rightW - 10, topBand.getHeight());
        const int kw = knobs.getWidth() / 6;
        for (int i = 0; i < 6; ++i)
        {
            auto col = juce::Rectangle<int> (knobs.getX() + kw * i, 6, kw, topBand.getHeight() - 8);
            topCaptions[(size_t) i].setBounds (col.removeFromTop (16));
            topKnobs[(size_t) i].setBounds (col.withSizeKeepingCentre (std::min (kw, 96), col.getHeight()));
        }
        auto right = juce::Rectangle<int> (W - rightW, 10, rightW - 16, topBand.getHeight() - 14);
        auto tabs = right.removeFromTop (26);
        mainTab.setBounds (tabs.removeFromLeft (tabs.getWidth() / 2).reduced (2, 0));
        advancedTab.setBounds (tabs.reduced (2, 0));
        right.removeFromTop (6);
        presetBox.setBounds (right.removeFromTop (26).reduced (2, 0));
        brandArea = right.withTrimmedTop (4);

        // Middle band: Tempo | Pattern | Mode | brand | Volume
        const int my = middleBand.getY();
        tempoArea = { 24, my + 6, 140, 134 };
        tempoCaption.setBounds (tempoArea.getX(), my + 6, tempoArea.getWidth(), 16);
        tempoKnob.setBounds (tempoArea.getX() + 14, my + 24, 112, 112);
        patternKnobArea = { 210, my + 6, 170, 134 };
        patternCaption.setBounds (patternKnobArea.getX(), my + 6, patternKnobArea.getWidth(), 16);
        patternKnob.setBounds (juce::Rectangle<int> (92, 92).withCentre (patternKnobArea.getCentre().translated (0, 10)));
        modeKnobArea = { 410, my + 6, 170, 134 };
        modeCaption.setBounds (modeKnobArea.getX(), my + 6, modeKnobArea.getWidth(), 16);
        modeKnob.setBounds (juce::Rectangle<int> (86, 86).withCentre (modeKnobArea.getCentre().translated (0, 12)));
        volumeArea = { W - 170, my + 6, 140, 134 };
        volumeCaption.setBounds (volumeArea.getX(), my + 6, volumeArea.getWidth(), 16);
        volumeKnob.setBounds (volumeArea.getX() + 14, my + 24, 112, 112);

        grid.setBounds (gridArea);

        // Key section
        auto ks = keySection.reduced (10, 10);
        auto colA = ks.removeFromLeft (118);
        clearKey.setBounds (colA.removeFromTop (colA.getHeight() / 2 - 4));
        colA.removeFromTop (8);
        runKey.setBounds (colA);
        ks.removeFromLeft (10);

        auto colB = ks.removeFromLeft (86);
        transposeValue.setBounds (colB.removeFromTop (34));
        auto tk = colB.removeFromTop (colB.getHeight() / 2 + 20);
        transposeDownKey.setBounds (tk.removeFromLeft (tk.getWidth() / 2));
        transposeUpKey.setBounds (tk);
        ks.removeFromLeft (10);

        auto colE = ks.removeFromRight (104);
        backKey.setBounds (colE.removeFromTop (colE.getHeight() / 2 - 4));
        colE.removeFromTop (8);
        nextKey.setBounds (colE);
        ks.removeFromRight (10);

        auto colD = ks.removeFromRight (232);
        timeKey.setBounds (colD.removeFromTop (colD.getHeight() / 2 - 4).withTrimmedLeft (colD.getWidth() / 2));
        colD.removeFromTop (8);
        const int fw = colD.getWidth() / 4;
        downKey.setBounds (colD.removeFromLeft (fw));
        upKey.setBounds (colD.removeFromLeft (fw));
        accentKey.setBounds (colD.removeFromLeft (fw));
        slideKey.setBounds (colD);
        ks.removeFromRight (10);

        keyboardArea = ks;
        const int whiteW = ks.getWidth() / 8;
        auto blackRow = ks.removeFromTop (ks.getHeight() / 2 - 4);
        ks.removeFromTop (8);
        int white = 0;
        for (int i = 0; i < 13; ++i)
        {
            if (isBlack (i))
                noteKeys[(size_t) i]->setBounds (juce::Rectangle<int> (whiteW, blackRow.getHeight())
                                                     .withCentre ({ keyboardArea.getX() + whiteW * white, blackRow.getCentreY() }));
            else
            {
                noteKeys[(size_t) i]->setBounds (keyboardArea.getX() + whiteW * white, ks.getY(), whiteW, ks.getHeight());
                ++white;
            }
        }

        // Advanced page
        auto adv = advancedArea.reduced (24, 16);
        advancedTitle.setBounds (adv.removeFromTop (24).withWidth (200));
        adv.removeFromTop (10);
        auto row1 = adv.removeFromTop (150);
        const int aw = row1.getWidth() / 5;
        for (int i = 0; i < 5; ++i)
        {
            auto col = row1.removeFromLeft (aw);
            advCaptions[(size_t) i].setBounds (col.removeFromTop (18));
            advKnobs[(size_t) i].setBounds (col.withSizeKeepingCentre (110, col.getHeight()));
        }
        adv.removeFromTop (24);
        auto row2 = adv.removeFromTop (70);
        auto c1 = row2.removeFromLeft (aw);
        oversamplingCaption.setBounds (c1.removeFromTop (18));
        oversamplingBox.setBounds (c1.withSizeKeepingCentre (120, 28));
        auto c2 = row2.removeFromLeft (aw * 2);
        slideCCCaption.setBounds (c2.removeFromTop (18));
        slideCCSwitch.setBounds (c2.withSizeKeepingCentre (220, 44));
        auto c3 = row2;
        lengthCaption.setBounds (c3.removeFromTop (18));
        lengthSlider.setBounds (c3.withSizeKeepingCentre (std::min (c3.getWidth(), 380), 30));
    }

    // ------------------------------------------------------------------ painting

    void Dooblr303Editor::paint (juce::Graphics& g) { g.fillAll (Palette::panelBottom); }

    void Dooblr303Editor::paintSurface (juce::Graphics& g)
    {
        const auto b = surface.getLocalBounds().toFloat();
        juce::ColourGradient metal (Palette::panelTop, 0.0f, 0.0f, Palette::panelBottom, 0.0f, b.getBottom(), false);
        g.setGradientFill (metal);
        g.fillAll();
        // fine brushed lines
        g.setColour (juce::Colours::white.withAlpha (0.05f));
        for (float y = 1.0f; y < b.getBottom(); y += 3.0f)
            g.drawHorizontalLine ((int) y, 0.0f, b.getRight());

        // Band separators
        g.setColour (Palette::panelLine);
        g.drawHorizontalLine (topBand.getBottom(), 0.0f, b.getRight());
        g.setColour (juce::Colours::white.withAlpha (0.6f));
        g.drawHorizontalLine (topBand.getBottom() + 1, 0.0f, b.getRight());
        g.setColour (Palette::panelLine);
        g.drawVerticalLine (240, 8.0f, (float) topBand.getBottom() - 8.0f);
        g.drawVerticalLine (surface.getWidth() - 306, 8.0f, (float) topBand.getBottom() - 8.0f);

        // Brand (top left and top right)
        g.setColour (Palette::ink);
        g.setFont (panelFont (30.0f, true));
        g.drawText ("dooblr", juce::Rectangle<int> (24, 78, 200, 38), juce::Justification::centredLeft);
        // Sequencer status (top right): what drives the voice right now
        {
            const bool seqOn = proc.apvts.getRawParameterValue (id::seqMode)->load() >= 0.5f;
            const bool running = proc.isSequencerRunning();
            const juce::String status = ! seqOn ? "MIDI INPUT"
                                      : (! running ? "SEQUENCER STOPPED"
                                      : (proc.isHostDriving() ? "SEQUENCER  HOST SYNC"
                                      : "SEQUENCER  " + juce::String (proc.apvts.getRawParameterValue (id::tempo)->load(), 1) + " BPM"));
            auto r = brandArea.reduced (2, 6);
            drawLed (g, { (float) r.getRight() - 6.0f, (float) r.getCentreY() }, 4.0f, seqOn && running);
            g.setColour (Palette::ink);
            g.setFont (panelFont (15.0f, true));
            g.drawFittedText (status, r.withTrimmedRight (20), juce::Justification::centredRight, 1, 0.7f);
        }

        if (page == 1)
        {
            g.setColour (Palette::frame.withAlpha (0.12f));
            g.fillRoundedRectangle (advancedArea.toFloat(), 6.0f);
            g.setColour (Palette::panelLine);
            g.drawRoundedRectangle (advancedArea.toFloat(), 6.0f, 1.0f);
            return;
        }

        g.setColour (Palette::panelLine);
        g.drawHorizontalLine (middleBand.getBottom(), 0.0f, b.getRight());

        // Tempo / Volume scale labels
        g.setColour (Palette::ink);
        g.setFont (panelFont (11.0f, true));
        g.drawText ("SLOW", juce::Rectangle<int> (tempoArea.getX() - 12, tempoArea.getBottom() - 30, 40, 14), juce::Justification::centred);
        g.drawText ("FAST", juce::Rectangle<int> (tempoArea.getRight() - 28, tempoArea.getBottom() - 30, 40, 14), juce::Justification::centred);
        g.drawText ("MIN", juce::Rectangle<int> (volumeArea.getX() - 12, volumeArea.getBottom() - 30, 40, 14), juce::Justification::centred);
        g.drawText ("MAX", juce::Rectangle<int> (volumeArea.getRight() - 28, volumeArea.getBottom() - 30, 40, 14), juce::Justification::centred);

        // Pattern selector numbers around the knob
        {
            const auto kb = patternKnob.getBounds().toFloat();
            const auto c = kb.getCentre();
            const auto rp = patternKnob.getRotaryParameters();
            g.setFont (panelFont (12.0f, true));
            for (int i = 0; i < 8; ++i)
            {
                const float a = rp.startAngleRadians + (rp.endAngleRadians - rp.startAngleRadians) * (float) i / 7.0f;
                const auto p = c.getPointOnCircumference (kb.getWidth() * 0.5f + 12.0f, a);
                const bool cur = proc.getCurrentPatternIndex() == i;
                g.setColour (cur ? Palette::orange : Palette::ink);
                g.drawText (juce::String (i + 1), juce::Rectangle<float> (22.0f, 16.0f).withCentre (p), juce::Justification::centred);
            }
        }
        // Mode positions
        {
            const auto kb = modeKnob.getBounds().toFloat();
            const auto c = kb.getCentre();
            const auto rp = modeKnob.getRotaryParameters();
            const bool seqOn = proc.apvts.getRawParameterValue (id::seqMode)->load() >= 0.5f;
            g.setFont (panelFont (12.0f, true));
            const auto p0 = c.getPointOnCircumference (kb.getWidth() * 0.5f + 14.0f, rp.startAngleRadians);
            const auto p1 = c.getPointOnCircumference (kb.getWidth() * 0.5f + 14.0f, rp.endAngleRadians);
            g.setColour (seqOn ? Palette::inkMuted : Palette::orange);
            g.drawText ("MIDI", juce::Rectangle<float> (40.0f, 16.0f).withCentre (p0.translated (-14.0f, 0.0f)), juce::Justification::centred);
            g.setColour (seqOn ? Palette::orange : Palette::inkMuted);
            g.drawText ("SEQ", juce::Rectangle<float> (40.0f, 16.0f).withCentre (p1.translated (12.0f, 0.0f)), juce::Justification::centred);
        }

        // Centre brand block
        {
            const int x0 = modeKnobArea.getRight() + 20, x1 = volumeArea.getX() - 20;
            auto r = juce::Rectangle<int> (x0, middleBand.getY() + 28, x1 - x0, 90);
            g.setColour (Palette::ink);
            g.setFont (panelFont (44.0f, true));
            g.drawFittedText ("dooblr-303", r.removeFromTop (54), juce::Justification::centred, 1, 0.7f);
            g.drawHorizontalLine (r.getY() + 2, (float) r.getX() + 30.0f, (float) r.getRight() - 30.0f);
            g.setFont (panelFont (17.0f));
            g.drawFittedText ("acid bass synthesizer", r.withTrimmedTop (6), juce::Justification::centredTop, 1, 0.7f);
        }

        // Key section: dark frame with a lighter inner panel
        g.setColour (Palette::frame);
        g.fillRoundedRectangle (keySection.toFloat(), 6.0f);
        g.setColour (Palette::blackStrip);
        g.fillRect (keyboardArea.withHeight (keyboardArea.getHeight() / 2 - 4).toFloat());
    }
}
