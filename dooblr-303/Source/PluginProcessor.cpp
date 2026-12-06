#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Presets.h"

namespace dooblr303
{
    namespace id = params::id;

    Dooblr303Processor::Dooblr303Processor()
        : juce::AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
          apvts (*this, nullptr, "dooblr303", params::createLayout())
    {
        auto raw = [this] (const char* pid) { return apvts.getRawParameterValue (pid); };
        pTuning = raw (id::tuning);         pCutoff = raw (id::cutoff);       pResonance = raw (id::resonance);
        pEnvMod = raw (id::envMod);         pDecay = raw (id::decay);         pAccent = raw (id::accent);
        pWaveform = raw (id::waveform);     pTempo = raw (id::tempo);         pVolume = raw (id::volume);
        pSeqMode = raw (id::seqMode);       pRun = raw (id::run);             pPattern = raw (id::pattern);
        pTranspose = raw (id::transpose);   pAccentThreshold = raw (id::accentThreshold);
        pSlideTime = raw (id::slideTime);   pDrive = raw (id::drive);         pOversampling = raw (id::oversampling);
        pSwing = raw (id::swing);           pGateLength = raw (id::gateLength); pSlideCC = raw (id::slideCC);

        resetFactoryPatterns();
        currentProgram = presets::initIndex();
    }

    void Dooblr303Processor::resetFactoryPatterns()
    {
        for (int p = 0; p < seq::numPatterns; ++p)
            if (! patterns.fromNotation (p, presets::factoryPattern (p)))
                patterns.clear (p);
    }

    bool Dooblr303Processor::isBusesLayoutSupported (const BusesLayout& layouts) const
    {
        return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
            && layouts.getMainInputChannelSet().isDisabled();
    }

    void Dooblr303Processor::prepareToPlay (double sampleRate, int)
    {
        baseRate = sampleRate;
        using OS = juce::dsp::Oversampling<float>;
        os2 = std::make_unique<OS> (1, 1, OS::filterHalfBandPolyphaseIIR, true, false);
        os4 = std::make_unique<OS> (1, 2, OS::filterHalfBandPolyphaseIIR, true, false);
        os2->initProcessing (chunkSize);
        os4->initProcessing (chunkSize);
        mono.setSize (1, chunkSize);
        mono.clear();

        sequencer.prepare (sampleRate);
        osIndex = -1;
        applyOversampling ((int) pOversampling->load());
        updateSettings();
        engine.snapSettings();
        engine.reset();
        numHeld = 0;
        freeRunning = false;
        setLatencySamples (0);
    }

    void Dooblr303Processor::applyOversampling (int index) noexcept
    {
        index = juce::jlimit (0, 2, index);
        if (index == osIndex) return;
        osIndex = index;
        osFactor = params::oversamplingFactor (index);
        engine.prepare (baseRate * osFactor);
        if (os2 != nullptr) os2->reset();
        if (os4 != nullptr) os4->reset();
    }

    void Dooblr303Processor::updateSettings() noexcept
    {
        dsp::Settings s;
        s.tuneSemis = pTuning->load();
        s.cutoffHz = pCutoff->load();
        s.resonance = pResonance->load() / 100.0;
        s.envMod = pEnvMod->load() / 100.0;
        s.decayMs = pDecay->load();
        s.accent = pAccent->load() / 100.0;
        s.square = pWaveform->load() >= 0.5f ? 1.0 : 0.0;
        s.drive = pDrive->load() / 100.0;
        s.slideMs = pSlideTime->load();
        const float db = pVolume->load();
        s.gain = db <= -59.9f ? 0.0 : (double) juce::Decibels::decibelsToGain (db);
        engine.setSettings (s);
    }

    int Dooblr303Processor::getCurrentPatternIndex() const noexcept
    {
        return juce::jlimit (0, seq::numPatterns - 1, (int) std::lround (pPattern->load()));
    }

    void Dooblr303Processor::auditionNote (int midiNote, bool on) noexcept
    {
        const auto scope = auditionFifo.write (1);
        if (scope.blockSize1 > 0) auditionData[(size_t) scope.startIndex1] = on ? midiNote : -1 - midiNote;
        else if (scope.blockSize2 > 0) auditionData[(size_t) scope.startIndex2] = on ? midiNote : -1 - midiNote;
    }

    void Dooblr303Processor::noteOnFromMidi (int note, int velocity) noexcept
    {
        const bool accent = velocity >= (int) std::lround (pAccentThreshold->load());
        const bool legato = numHeld > 0;
        const bool slide = legato || (pSlideCC->load() >= 0.5f && slidePedal);

        for (int i = 0; i < numHeld; ++i)
            if (heldNotes[(size_t) i] == note)
            {
                for (int j = i; j < numHeld - 1; ++j) { heldNotes[(size_t) j] = heldNotes[(size_t) j + 1]; heldAccents[(size_t) j] = heldAccents[(size_t) j + 1]; }
                --numHeld;
                break;
            }
        if (numHeld == (int) heldNotes.size())
        {
            for (int j = 0; j < numHeld - 1; ++j) { heldNotes[(size_t) j] = heldNotes[(size_t) j + 1]; heldAccents[(size_t) j] = heldAccents[(size_t) j + 1]; }
            --numHeld;
        }
        heldNotes[(size_t) numHeld] = note;
        heldAccents[(size_t) numHeld] = accent;
        ++numHeld;
        engine.noteOn (note, accent, slide);
    }

    void Dooblr303Processor::noteOffFromMidi (int note) noexcept
    {
        int found = -1;
        for (int i = 0; i < numHeld; ++i)
            if (heldNotes[(size_t) i] == note) { found = i; break; }
        if (found < 0) return;
        const bool wasTop = found == numHeld - 1;
        for (int j = found; j < numHeld - 1; ++j) { heldNotes[(size_t) j] = heldNotes[(size_t) j + 1]; heldAccents[(size_t) j] = heldAccents[(size_t) j + 1]; }
        --numHeld;
        if (numHeld == 0)
            engine.gateOff();
        else if (wasTop)
            engine.noteOn (heldNotes[(size_t) numHeld - 1], heldAccents[(size_t) numHeld - 1], true); // back to the previous key, slid
    }

    void Dooblr303Processor::handleMidi (const juce::MidiMessage& m) noexcept
    {
        if (m.isNoteOn())
            noteOnFromMidi (m.getNoteNumber(), m.getVelocity());
        else if (m.isNoteOff())
            noteOffFromMidi (m.getNoteNumber());
        else if (m.isController() && m.getControllerNumber() == 65)
            slidePedal = m.getControllerValue() >= 64;
        else if (m.isAllNotesOff() || m.isAllSoundOff())
        {
            numHeld = 0;
            engine.gateOff();
        }
    }

    float Dooblr303Processor::softClip (float x) noexcept
    {
        // Output safety: linear below 0.7, smooth knee that never reaches the 0.966 (-0.3 dBFS) ceiling.
        constexpr float knee = 0.7f, ceiling = 0.966f;
        const float a = std::abs (x);
        if (! (a > knee)) return std::isfinite (x) ? x : 0.0f;
        const float span = ceiling - knee;
        return std::copysign (knee + span * std::tanh ((a - knee) / span), x);
    }

    void Dooblr303Processor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
    {
        juce::ScopedNoDenormals noDenormals;
        const int numSamples = buffer.getNumSamples();
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            buffer.clear (ch, 0, numSamples);
        if (numSamples == 0) return;

        applyOversampling ((int) std::lround (pOversampling->load()));
        updateSettings();

        // Panel keys
        {
            const auto scope = auditionFifo.read (auditionFifo.getNumReady());
            auto apply = [this] (int start, int size)
            {
                for (int i = 0; i < size; ++i)
                {
                    const int v = auditionData[(size_t) (start + i)];
                    if (v >= 0) noteOnFromMidi (v, 100); else noteOffFromMidi (-1 - v);
                }
            };
            apply (scope.startIndex1, scope.blockSize1);
            apply (scope.startIndex2, scope.blockSize2);
        }

        // Transport
        bool hostPlaying = false;
        std::optional<double> hostPpq, hostBpm;
        if (auto* ph = getPlayHead())
            if (auto pos = ph->getPosition())
            {
                hostPlaying = pos->getIsPlaying();
                if (auto p = pos->getPpqPosition()) hostPpq = *p;
                if (auto b = pos->getBpm()) hostBpm = *b;
            }

        const bool seqOn = pSeqMode->load() >= 0.5f;
        const bool useHost = seqOn && hostPlaying && hostPpq.has_value();
        const bool running = seqOn && (useHost || pRun->load() >= 0.5f);
        const double bpm = useHost && hostBpm.has_value() && *hostBpm > 0.0 ? *hostBpm : (double) pTempo->load();
        double ppq = 0.0;
        if (useHost) { ppq = *hostPpq; freeRunning = false; }
        else if (running)
        {
            if (! freeRunning) { freePpq = 0.0; freeRunning = true; }
            ppq = freePpq;
        }
        else
            freeRunning = false;

        seq::BlockSettings bs;
        bs.pattern = getCurrentPatternIndex();
        bs.transpose = (int) std::lround (pTranspose->load());
        bs.swing = pSwing->load() / 100.0;
        bs.gateLength = pGateLength->load() / 100.0;
        const int numEvents = sequencer.process (patterns, bs, running, ppq, bpm, numSamples, seqEvents.data(), (int) seqEvents.size());
        if (running && ! useHost) freePpq += (double) numSamples * bpm / (60.0 * baseRate);
        seqRunning.store (running, std::memory_order_relaxed);
        hostDriving.store (useHost, std::memory_order_relaxed);

        auto midiIt = midi.cbegin();
        const auto midiEnd = midi.cend();
        int seqIdx = 0;
        auto handleEventsAt = [&] (int n)
        {
            while (midiIt != midiEnd && (*midiIt).samplePosition <= n)
            {
                handleMidi ((*midiIt).getMessage());
                ++midiIt;
            }
            while (seqIdx < numEvents && seqEvents[(size_t) seqIdx].sample <= n)
            {
                const auto& e = seqEvents[(size_t) seqIdx++];
                if (e.kind == seq::Event::Kind::noteOn) engine.noteOn (e.note, e.accent, e.slide);
                else engine.gateOff();
            }
        };

        float* left = buffer.getWritePointer (0);
        auto* os = osFactor == 2 ? os2.get() : (osFactor == 4 ? os4.get() : nullptr);

        for (int start = 0; start < numSamples; start += chunkSize)
        {
            const int len = std::min (chunkSize, numSamples - start);
            if (os == nullptr)
            {
                for (int n = 0; n < len; ++n)
                {
                    handleEventsAt (start + n);
                    left[start + n] = (float) engine.process();
                }
            }
            else
            {
                float* m = mono.getWritePointer (0);
                juce::FloatVectorOperations::clear (m, len);
                float* chans[] { m };
                juce::dsp::AudioBlock<float> block (chans, 1, (size_t) len);
                auto up = os->processSamplesUp (block);
                float* u = up.getChannelPointer (0);
                for (int n = 0; n < len; ++n)
                {
                    handleEventsAt (start + n);
                    for (int j = 0; j < osFactor; ++j)
                        u[n * osFactor + j] = (float) engine.process();
                }
                os->processSamplesDown (block);
                juce::FloatVectorOperations::copy (left + start, m, len);
            }
        }
        handleEventsAt (std::numeric_limits<int>::max());

        for (int n = 0; n < numSamples; ++n)
            left[n] = softClip (left[n]);
        for (int ch = 1; ch < buffer.getNumChannels(); ++ch)
            buffer.copyFrom (ch, 0, buffer, 0, 0, numSamples);
    }

    // ------------------------------------------------------------------ programs

    int Dooblr303Processor::getNumPrograms() { return presets::count(); }
    const juce::String Dooblr303Processor::getProgramName (int index) { return presets::get (index).name; }

    void Dooblr303Processor::setCurrentProgram (int index)
    {
        if (index < 0 || index >= presets::count()) return;
        currentProgram = index;
        loadPreset (index);
    }

    void Dooblr303Processor::loadPreset (int index)
    {
        const auto& p = presets::get (index);
        auto set = [this] (const char* pid, float value)
        {
            if (auto* param = apvts.getParameter (pid))
                param->setValueNotifyingHost (param->convertTo0to1 (value));
        };
        set (id::cutoff, p.cutoff);
        set (id::resonance, p.resonance);
        set (id::envMod, p.envMod);
        set (id::decay, p.decay);
        set (id::accent, p.accent);
        set (id::waveform, (float) p.waveform);
        set (id::drive, p.drive);
        set (id::tempo, p.tempo);
        if (p.pattern != nullptr)
            patterns.fromNotation (getCurrentPatternIndex(), p.pattern);
    }

    // ------------------------------------------------------------------ state

    void Dooblr303Processor::getStateInformation (juce::MemoryBlock& dest)
    {
        auto state = apvts.copyState();
        state.setProperty ("stateVersion", params::stateVersion, nullptr);
        state.setProperty ("program", currentProgram, nullptr);
        if (auto old = state.getChildWithName ("patterns"); old.isValid())
            state.removeChild (old, nullptr);
        juce::ValueTree pt ("patterns");
        for (int p = 0; p < seq::numPatterns; ++p)
            pt.setProperty ("p" + juce::String (p), juce::String (patterns.toString (p)), nullptr);
        state.appendChild (pt, nullptr);
        if (auto xml = state.createXml())
            copyXmlToBinary (*xml, dest);
    }

    void Dooblr303Processor::setStateInformation (const void* data, int size)
    {
        auto xml = getXmlFromBinary (data, size);
        if (xml == nullptr || ! xml->hasTagName (apvts.state.getType())) return;
        auto tree = juce::ValueTree::fromXml (*xml);
        if (auto pt = tree.getChildWithName ("patterns"); pt.isValid())
        {
            for (int p = 0; p < seq::numPatterns; ++p)
            {
                const auto text = pt.getProperty ("p" + juce::String (p)).toString();
                if (text.isNotEmpty())
                    patterns.fromString (p, text.toStdString());
            }
            tree.removeChild (pt, nullptr);
        }
        currentProgram = juce::jlimit (0, presets::count() - 1, (int) tree.getProperty ("program", presets::initIndex()));
        apvts.replaceState (tree);
    }

    juce::AudioProcessorEditor* Dooblr303Processor::createEditor() { return new Dooblr303Editor (*this); }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new dooblr303::Dooblr303Processor(); }
