#include "PluginEditor.h"

namespace dooblrmellotron
{
    namespace id = params::id;
    namespace Palette = ui::Palette;
    using SlotState = LibraryCache::SlotState;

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

        juce::String megabytes (std::size_t bytes) { return juce::String (juce::roundToInt ((double) bytes / (1024.0 * 1024.0))) + " MB"; }
    }

    DooblrMellotronEditor::DooblrMellotronEditor (DooblrMellotronProcessor& p)
        : juce::AudioProcessorEditor (p), owner (p), state (p.getState())
    {
        setLookAndFeel (&lookAndFeel);
        surface.setComponentID ("surface");
        surface.painter = [this] (juce::Graphics& g) { paintSurface (g); };
        addAndMakeVisible (surface);

        // ---- header ----
        styleLabel (titleLabel, JucePlugin_Name, 22.0f, Palette::textPrimary, juce::Justification::centredLeft, true);
        styleLabel (subtitleLabel, "v" JucePlugin_VersionString "  tape-replay sample keyboard", 11.0f, Palette::textMuted, juce::Justification::centredLeft);
        subtitleLabel.setComponentID ("version");
        styleLabel (libraryCaption, "LIBRARY", 10.0f, Palette::textMuted, juce::Justification::bottomLeft, true);
        styleLabel (voicesCaption, "VOICES", 10.0f, Palette::textMuted, juce::Justification::bottomLeft, true);
        styleLabel (libraryStatus, {}, 12.0f, Palette::textPrimary, juce::Justification::centredLeft, true);
        styleLabel (voicesStatus, {}, 12.0f, Palette::textPrimary, juce::Justification::centredLeft, true);
        libraryStatus.setComponentID ("libraryStatus");
        voicesStatus.setComponentID ("voicesStatus");
        for (auto* l : { &titleLabel, &subtitleLabel, &libraryCaption, &voicesCaption, &libraryStatus, &voicesStatus })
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

        // ---- main page ----
        styleLabel (instrumentCaption, "INSTRUMENT", 10.0f, Palette::textMuted, juce::Justification::centredLeft, true);
        styleLabel (instrumentName, {}, 26.0f, Palette::textPrimary, juce::Justification::centred, true);
        styleLabel (instrumentInfo, {}, 11.5f, Palette::textMuted, juce::Justification::centred);
        styleLabel (keysCaption, "KEYS AND TAPE", 10.0f, Palette::textMuted, juce::Justification::centredLeft, true);
        instrumentName.setComponentID ("instrumentName");
        instrumentInfo.setComponentID ("instrumentInfo");
        prevButton.setComponentID ("prevInstrument");
        nextButton.setComponentID ("nextInstrument");
        prevButton.setTooltip ("Previous instrument");
        nextButton.setTooltip ("Next instrument");
        prevButton.onClick = [this] { step (-1); };
        nextButton.onClick = [this] { step (1); };

        for (int i = 0; i < catalogue::numInstruments; ++i)
        {
            auto& t = tiles[(size_t) i];
            t.setButtonText (catalogue::displayName (i));
            t.setComponentID ("tile" + juce::String (i));
            t.setClickingTogglesState (false);
            t.setColour (juce::TextButton::buttonOnColourId, ui::bandColour (i).withAlpha (0.40f));
            t.setTooltip ("Play " + juce::String (catalogue::displayName (i)) + " (held notes keep their instrument)");
            t.onClick = [this, i] { owner.selectInstrument (i); timerCallback(); };
        }

        keys.setComponentID ("keys");
        message.setComponentID ("message");
        message.onRescan = [this] { owner.getLibrary().rescan(); timerCallback(); };

        setupKnob (toneKnob, toneCaption, id::tone, "TONE", "Tone: darker (low-pass) to the left, brighter (high shelf) to the right; centre is flat");
        setupKnob (attackKnob, attackCaption, id::attack, "ATTACK", "Attack: fade-in of each note (1 ms minimum, click-free)");
        setupKnob (releaseKnob, releaseCaption, id::release, "RELEASE", "Release: fade-out after the key is let go");
        setupKnob (volumeKnob, volumeCaption, id::volume, "VOLUME", "Volume: output level");

        for (juce::Component* c : { (juce::Component*) &instrumentCaption, (juce::Component*) &instrumentName, (juce::Component*) &instrumentInfo,
                                    (juce::Component*) &keysCaption, (juce::Component*) &prevButton, (juce::Component*) &nextButton,
                                    (juce::Component*) &keys, (juce::Component*) &message,
                                    (juce::Component*) &toneKnob, (juce::Component*) &attackKnob, (juce::Component*) &releaseKnob, (juce::Component*) &volumeKnob,
                                    (juce::Component*) &toneCaption, (juce::Component*) &attackCaption, (juce::Component*) &releaseCaption, (juce::Component*) &volumeCaption })
        {
            surface.addChildComponent (c);
            mainOnly.push_back (c);
        }
        for (auto& t : tiles)
        {
            surface.addChildComponent (t);
            mainOnly.push_back (&t);
        }

        // ---- advanced page ----
        styleLabel (settingsTitle, "SETTINGS", 11.0f, Palette::textMuted, juce::Justification::centredLeft, true);
        surface.addChildComponent (settingsTitle);
        advancedOnly.push_back (&settingsTitle);
        setupBar (velocitySlider, velocityCaption, id::velocity, "Velocity", "How much key velocity changes the level (0 % = every note at full level, like the original)");
        setupBar (bendSlider, bendCaption, id::bendRange, "Bend range", "Pitch-bend range in semitones");
        setupCombo (octaveBox, octaveCaption, id::octave, "Octave", params::octaveNames(), "Shifts the keyboard by octaves (the sampled range moves with it)");
        setupBar (fineSlider, fineCaption, id::fine, "Fine tune", "Fine tuning in cents");
        setupBar (wowSlider, wowCaption, id::wow, "Wow & flutter", "Tape speed wobble: slow wow, fast flutter and a little random drift");
        setupBar (saturationSlider, saturationCaption, id::saturation, "Saturation", "Tape saturation: soft compression of loud peaks");
        setupCombo (switchBox, switchCaption, id::switchMode, "Held notes on switch", params::switchModeNames(),
                    "When the instrument changes: Keep lets held notes finish on the old instrument; Crossfade moves them to the new one at the same tape position");
        libraryView.setComponentID ("library");
        rescanButton.setComponentID ("rescanLibrary");
        rescanButton.setTooltip ("Look for the sample library again and retry any instrument that failed to load");
        rescanButton.onClick = [this] { owner.getLibrary().rescan(); timerCallback(); };
        for (juce::Component* c : { (juce::Component*) &libraryView, (juce::Component*) &rescanButton })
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

    DooblrMellotronEditor::~DooblrMellotronEditor()
    {
        stopTimer();
        setLookAndFeel (nullptr);
    }

    void DooblrMellotronEditor::setupKnob (juce::Slider& s, juce::Label& caption, const char* pid, const juce::String& name, const juce::String& tip)
    {
        s.setComponentID (pid);
        s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 96, 20);
        s.setTooltip (tip);
        sliderAttachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (state, pid, s));
        if (auto* param = state.getParameter (pid))
            s.setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));
        styleLabel (caption, name, 10.0f, Palette::textMuted, juce::Justification::centred, true);
    }

    void DooblrMellotronEditor::setupBar (juce::Slider& s, juce::Label& caption, const char* pid, const juce::String& name, const juce::String& tip)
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

    void DooblrMellotronEditor::setupCombo (juce::ComboBox& box, juce::Label& caption, const char* pid, const juce::String& name,
                                            const juce::StringArray& items, const juce::String& tip)
    {
        box.setComponentID (pid);
        box.addItemList (items, 1);
        box.setTooltip (tip);
        comboAttachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (state, pid, box));
        styleLabel (caption, name, 11.5f, Palette::textMuted, juce::Justification::centredLeft);
        for (juce::Component* c : { (juce::Component*) &box, (juce::Component*) &caption })
        {
            surface.addChildComponent (c);
            advancedOnly.push_back (c);
        }
    }

    void DooblrMellotronEditor::step (int delta)
    {
        const int n = catalogue::numInstruments;
        owner.selectInstrument (((owner.getSelectedInstrument() + delta) % n + n) % n);
        timerCallback();
    }

    void DooblrMellotronEditor::showPage (int newPage)
    {
        page = juce::jlimit (0, 1, newPage);
        const bool main = page == 0;
        mainTab.setToggleState (main, juce::dontSendNotification);
        advancedTab.setToggleState (! main, juce::dontSendNotification);
        for (auto* c : mainOnly)
            c->setVisible (main);
        for (auto* c : advancedOnly)
            c->setVisible (! main);
        if (main)
            updateMessage();
        resized();
        repaint();
    }

    void DooblrMellotronEditor::updateMessage()
    {
        auto& lib = owner.getLibrary();
        const int sel = owner.getSelectedInstrument();
        const auto st = lib.state (sel);
        const auto name = juce::String (catalogue::displayName (sel));
        juce::String title, body;
        juce::Colour colour = Palette::danger;
        bool rescan = false;

        if (! lib.libraryFound() && ! lib.isBusy())
        {
            title = "Sample library not found";
            body = "dooblr-mellotron plays samples from a folder named \"" + juce::String (librarypaths::folderName)
                   + "\" kept next to the plug-in. It looked in:\n";
            for (const auto& f : lib.searchedPaths())
                body << "  " << f.getFullPathName() << "\n";
            body << "\nCopy the library into one of these folders (keep its instrument folders), then press Rescan. "
                    "Notes are silent until it is found.";
            rescan = true;
        }
        else if (st == SlotState::missing || st == SlotState::failed)
        {
            title = name + " samples not found";
            // The on-disk folder name is the sample pack's own name, so it is not shown here (see the
            // library's README.txt); the library path is.
            body = "The sample library at\n  " + lib.root().getFullPathName() + "\nhas no usable samples for " + name
                   + (st == SlotState::failed ? " (its files could not be read)." : " (its instrument folder is missing).")
                   + "\nRestore the folder from the original download, then press Rescan.";
            if (owner.getPlayingInstrument() >= 0)
                body << "\n\nNew notes keep playing " << catalogue::displayName (owner.getPlayingInstrument()) << ".";
            rescan = true;
        }
        else if (st == SlotState::pending || st == SlotState::loading || lib.instrument (sel) == nullptr)
        {
            title = "Loading " + name + "...";
            colour = Palette::dynamic;
            body = owner.getPlayingInstrument() >= 0 && owner.getPlayingInstrument() != sel
                     ? "New notes keep playing " + juce::String (catalogue::displayName (owner.getPlayingInstrument())) + " until it is ready."
                     : juce::String ("Samples are read into memory in the background.");
        }

        const bool show = title.isNotEmpty();
        if (show)
            message.setMessage (title, body, colour, rescan);
        const bool main = page == 0;
        const bool changed = message.isVisible() != (show && main) || keys.isVisible() != (! show && main);
        message.setVisible (show && main);
        keys.setVisible (! show && main);
        if (changed || show)
            message.resized();
    }

    void DooblrMellotronEditor::updateLibraryView()
    {
        auto& lib = owner.getLibrary();
        ui::LibraryView::Data d;
        d.location = lib.libraryFound() ? lib.root().getFullPathName()
                                        : (lib.isBusy() ? juce::String ("Searching...") : juce::String ("Not found (see the Main page for where it looks)"));
        const int sel = owner.getSelectedInstrument();
        for (int i = 0; i < catalogue::numInstruments; ++i)
        {
            ui::LibraryView::Row row;
            row.name = catalogue::displayName (i);
            row.selected = i == sel;
            switch (lib.state (i))
            {
                case SlotState::loaded:  row.state = "Loaded"; row.stateColour = Palette::good; break;
                case SlotState::loading: row.state = "Loading"; row.stateColour = Palette::dynamic; break;
                case SlotState::pending: row.state = "Queued"; row.stateColour = Palette::textMuted; break;
                case SlotState::missing: row.state = "Missing"; row.stateColour = Palette::danger; break;
                case SlotState::failed:  row.state = "Failed"; row.stateColour = Palette::danger; break;
            }
            if (const auto* inst = lib.instrument (i))
            {
                row.notes = (int) inst->zones.size();
                row.minSeconds = inst->minSeconds;
                row.maxSeconds = inst->maxSeconds;
                row.megabytes = (double) inst->bytes / (1024.0 * 1024.0);
            }
            d.rows.push_back (row);
        }
        d.totals = juce::String (lib.numLoaded()) + " of " + juce::String (catalogue::numInstruments) + " instruments, "
                   + juce::String (lib.numZonesLoaded()) + " samples, " + megabytes (lib.bytesLoaded()) + " in memory (shared by every instance)";
        libraryView.setData (std::move (d));
    }

    void DooblrMellotronEditor::timerCallback()
    {
        auto& lib = owner.getLibrary();
        const int sel = owner.getSelectedInstrument();
        lib.prioritise (sel);

        // Header status.
        if (! lib.libraryFound() && ! lib.isBusy())
        {
            libraryStatus.setText ("Not found", juce::dontSendNotification);
            libraryStatus.setColour (juce::Label::textColourId, Palette::danger);
        }
        else if (lib.isBusy())
        {
            libraryStatus.setText ("Loading " + juce::String (lib.numLoaded()) + " / " + juce::String (catalogue::numInstruments), juce::dontSendNotification);
            libraryStatus.setColour (juce::Label::textColourId, Palette::dynamic);
        }
        else
        {
            const int loaded = lib.numLoaded();
            libraryStatus.setText (juce::String (loaded) + " / " + juce::String (catalogue::numInstruments) + " loaded, " + megabytes (lib.bytesLoaded()),
                                   juce::dontSendNotification);
            libraryStatus.setColour (juce::Label::textColourId, loaded == catalogue::numInstruments ? Palette::good : Palette::dynamic);
        }
        voicesStatus.setText (juce::String (owner.getActiveVoiceCount()) + " / " + juce::String (DooblrMellotronProcessor::maxPolyphony),
                              juce::dontSendNotification);

        // Instrument picker.
        instrumentName.setText (catalogue::displayName (sel), juce::dontSendNotification);
        if (const auto* inst = lib.instrument (sel))
            instrumentInfo.setText (juce::String ((int) inst->zones.size()) + " sampled notes, "
                                        + juce::MidiMessage::getMidiNoteName (inst->lowRoot, true, true, 4) + " - "
                                        + juce::MidiMessage::getMidiNoteName (inst->highRoot, true, true, 4) + ", tape "
                                        + juce::String (inst->minSeconds, 1) + " - " + juce::String (inst->maxSeconds, 1) + " s",
                                    juce::dontSendNotification);
        else
            instrumentInfo.setText (lib.state (sel) == SlotState::missing || lib.state (sel) == SlotState::failed ? "Samples missing" : "Loading...",
                                    juce::dontSendNotification);
        for (int i = 0; i < catalogue::numInstruments; ++i)
        {
            auto& t = tiles[(size_t) i];
            t.setToggleState (i == sel, juce::dontSendNotification);
            const auto st = lib.state (i);
            ui::setDimmed (t, st == SlotState::missing || st == SlotState::failed);
        }

        // Keyboard and tape strips.
        if (page == 0)
        {
            updateMessage();
            ui::KeyTapeView::Data d;
            d.notes = owner.playableKeys();
            const int octave = params::octaveSemitones ((int) std::lround (state.getRawParameterValue (id::octave)->load()));
            d.notes = d.notes.isEmpty() ? juce::Range<int> (31, 90) : d.notes - octave;
            d.notes = d.notes.getIntersectionWith ({ 0, 128 });
            const int playingIndex = owner.getPlayingInstrument() >= 0 ? owner.getPlayingInstrument() : sel;
            if (const auto* inst = lib.instrument (playingIndex))
                for (const auto& z : inst->zones)
                    d.sampledNotes.push_back (z.root - octave);
            DooblrMellotronProcessor::VoiceView views[DooblrMellotronProcessor::voicePoolSize];
            const int n = owner.readVoices (views, DooblrMellotronProcessor::voicePoolSize);
            for (int i = 0; i < n; ++i)
                d.voices.push_back ({ views[i].key - octave, views[i].instrument, views[i].progress, views[i].level, views[i].held });
            keys.setData (std::move (d));
        }
        else
        {
            updateLibraryView();
        }
    }

    void DooblrMellotronEditor::paint (juce::Graphics& g)
    {
        g.fillAll (Palette::background);
    }

    void DooblrMellotronEditor::paintSurface (juce::Graphics& g)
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
        {
            g.fillRoundedRectangle (instrumentPanel.toFloat(), 6.0f);
            g.fillRoundedRectangle (knobPanel.toFloat(), 6.0f);
        }
        else
        {
            g.fillRoundedRectangle (settingsPanel.toFloat(), 6.0f);
        }
    }

    void DooblrMellotronEditor::resized()
    {
        // Base size 1080x660; larger windows scale the whole surface (1x .. 2x).
        surfaceScale = juce::jlimit (1.0f, 2.0f, std::min ((float) getWidth() / 1080.0f, (float) getHeight() / 660.0f));
        surface.setTransform ({});
        surface.setBounds (0, 0, juce::roundToInt ((float) getWidth() / surfaceScale), juce::roundToInt ((float) getHeight() / surfaceScale));
        surface.setTransform (juce::AffineTransform::scale (surfaceScale));

        auto area = surface.getLocalBounds();
        auto header = area.removeFromTop (headerHeight).reduced (margin, 0);

        auto brand = header.removeFromLeft (std::max (230, header.getWidth() / 4)).withTrimmedLeft (12);
        titleLabel.setBounds (brand.withHeight (28).withY (6));
        subtitleLabel.setBounds (brand.withY (35).withHeight (16));
        header.removeFromLeft (gap);
        auto tabs = header.removeFromLeft (156).withSizeKeepingCentre (156, 26);
        mainTab.setBounds (tabs.removeFromLeft (72));
        tabs.removeFromLeft (8);
        advancedTab.setBounds (tabs.removeFromLeft (76));

        const auto controlRow = [] (juce::Rectangle<int> r) { return r.withY (24).withHeight (26); };
        const auto captionRow = [] (juce::Rectangle<int> r) { return r.withY (6).withHeight (17); };
        auto right = header;
        auto lib = right.removeFromRight (200);
        libraryCaption.setBounds (captionRow (lib));
        libraryStatus.setBounds (controlRow (lib));
        right.removeFromRight (gap * 2);
        auto voicesArea = right.removeFromRight (90);
        voicesCaption.setBounds (captionRow (voicesArea));
        voicesStatus.setBounds (controlRow (voicesArea));

        auto body = area.reduced (margin).withTrimmedTop (gap - margin + 4).withTrimmedBottom (4);
        const auto W = surface.getWidth();

        if (page == 0)
        {
            knobPanel = body.removeFromRight (juce::jlimit (250, 330, W * 27 / 100));
            body.removeFromRight (gap);

            instrumentPanel = body.removeFromTop (juce::jlimit (190, 250, body.getHeight() * 40 / 100));
            body.removeFromTop (gap);
            keysCaption.setBounds (body.removeFromTop (18).withTrimmedLeft (4));
            keys.setBounds (body);
            message.setBounds (body);

            auto ip = instrumentPanel.reduced (12, 8);
            instrumentCaption.setBounds (ip.removeFromTop (18));
            auto nameRow = ip.removeFromTop (40);
            prevButton.setBounds (nameRow.removeFromLeft (44).withSizeKeepingCentre (40, 32));
            nextButton.setBounds (nameRow.removeFromRight (44).withSizeKeepingCentre (40, 32));
            instrumentName.setBounds (nameRow);
            instrumentInfo.setBounds (ip.removeFromTop (18));
            ip.removeFromTop (6);
            const int cols = 5, rows = 2;
            const int tileGap = 6;
            const int tileW = (ip.getWidth() - (cols - 1) * tileGap) / cols;
            const int tileH = std::min (40, (ip.getHeight() - (rows - 1) * tileGap) / rows);
            for (int i = 0; i < catalogue::numInstruments; ++i)
            {
                const int c = i % cols, r = i / cols;
                tiles[(size_t) i].setBounds (ip.getX() + c * (tileW + tileGap), ip.getY() + r * (tileH + tileGap), tileW, tileH);
            }

            // Knobs, 2 x 2.
            auto k = knobPanel.reduced (10, 10);
            const int cellW = k.getWidth() / 2, cellH = k.getHeight() / 2;
            const auto cell = [&] (int c, int r, juce::Label& caption, juce::Slider& knob)
            {
                auto b = juce::Rectangle<int> (k.getX() + c * cellW, k.getY() + r * cellH, cellW, cellH).reduced (4);
                caption.setBounds (b.removeFromTop (18));
                knob.setBounds (b.withSizeKeepingCentre (std::min (b.getWidth(), 130), std::min (b.getHeight(), 150)));
            };
            cell (0, 0, toneCaption, toneKnob);
            cell (1, 0, volumeCaption, volumeKnob);
            cell (0, 1, attackCaption, attackKnob);
            cell (1, 1, releaseCaption, releaseKnob);
        }
        else
        {
            settingsPanel = body.removeFromLeft (juce::jlimit (360, 520, W * 40 / 100));
            body.removeFromLeft (gap);
            rescanButton.setBounds (body.removeFromBottom (30).removeFromLeft (150));
            body.removeFromBottom (gap);
            libraryView.setBounds (body);

            auto s = settingsPanel.reduced (10, 0).withTrimmedBottom (8);
            settingsTitle.setBounds (s.removeFromTop (28));
            const auto rowH = juce::jlimit (28, 48, s.getHeight() / 9);
            const auto captionW = juce::jlimit (110, 190, s.getWidth() * 38 / 100);
            const auto row = [&] (juce::Label& caption, juce::Component& control)
            {
                auto r = s.removeFromTop (rowH);
                caption.setBounds (r.removeFromLeft (captionW));
                control.setBounds (r.withSizeKeepingCentre (r.getWidth(), std::min (24, r.getHeight() - 4)));
            };
            row (velocityCaption, velocitySlider);
            row (bendCaption, bendSlider);
            row (octaveCaption, octaveBox);
            row (fineCaption, fineSlider);
            row (wowCaption, wowSlider);
            row (saturationCaption, saturationSlider);
            row (switchCaption, switchBox);
        }
        message.resized();
    }
}
