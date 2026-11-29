#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <cmath>

namespace dooblrmellotron
{
    namespace id = params::id;

    namespace
    {
        constexpr int subBlock = 32;
        constexpr float halfPi = 1.57079632679489661923f;
        constexpr double twoPi = 6.28318530717958647692;

        /** Output safety: transparent below -1 dBFS, then a tanh knee that never exceeds 1.0. */
        inline float safety (float x) noexcept
        {
            constexpr float knee = 0.891f, room = 1.0f - knee;
            const float a = std::abs (x);
            if (a <= knee)
                return x;
            const float y = knee + room * std::tanh ((a - knee) / room);
            return x < 0.0f ? -y : y;
        }

        inline float hermite (const std::int16_t* d, int len, double pos) noexcept
        {
            const int i = (int) pos;
            const float f = (float) (pos - (double) i);
            const float xm1 = (float) d[i > 0 ? i - 1 : 0];
            const float x0 = (float) d[i];
            const float x1 = (float) d[i + 1 < len ? i + 1 : len - 1];
            const float x2 = (float) d[i + 2 < len ? i + 2 : len - 1];
            const float c1 = 0.5f * (x1 - xm1);
            const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
            const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
            return (((c3 * f + c2) * f + c1) * f + x0) * (1.0f / 32768.0f);
        }
    }

    DooblrMellotronProcessor::DooblrMellotronProcessor (juce::File libraryRootOverride)
        : juce::AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
          library (LibraryCache::get (libraryRootOverride)),
          state (*this, nullptr, "DooblrMellotron", params::createLayout())
    {
        pInstrument = state.getRawParameterValue (id::instrument);
        pTone = state.getRawParameterValue (id::tone);
        pAttack = state.getRawParameterValue (id::attack);
        pRelease = state.getRawParameterValue (id::release);
        pVolume = state.getRawParameterValue (id::volume);
        pVelocity = state.getRawParameterValue (id::velocity);
        pBendRange = state.getRawParameterValue (id::bendRange);
        pOctave = state.getRawParameterValue (id::octave);
        pFine = state.getRawParameterValue (id::fine);
        pWow = state.getRawParameterValue (id::wow);
        pSaturation = state.getRawParameterValue (id::saturation);
        pSwitchMode = state.getRawParameterValue (id::switchMode);
        library->prioritise (getSelectedInstrument());
        mono.assign ((size_t) subBlock, 0.0f);
        pitch.assign ((size_t) subBlock, 1.0f);
    }

    DooblrMellotronProcessor::~DooblrMellotronProcessor()
    {
        for (auto& v : voices)
            v = Voice {}; // drop instrument pointers before the cache can go
    }

    int DooblrMellotronProcessor::getSelectedInstrument() const noexcept
    {
        return juce::jlimit (0, catalogue::numInstruments - 1, (int) std::lround (pInstrument->load()));
    }

    void DooblrMellotronProcessor::selectInstrument (int index)
    {
        index = juce::jlimit (0, catalogue::numInstruments - 1, index);
        library->prioritise (index);
        if (auto* p = state.getParameter (id::instrument))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 ((float) index));
            p->endChangeGesture();
        }
    }

    void DooblrMellotronProcessor::prepareToPlay (double newSampleRate, int)
    {
        sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
        for (auto& v : voices)
            v = Voice {};
        bendCoef = (float) (1.0 - std::exp (-1.0 / (0.005 * sampleRate)));
        driftCoef = (float) (1.0 - std::exp (-twoPi * 1.2 / sampleRate));
        drift = 0.0f;
        sustainPedal = false;
        bendSemis = bendWheel * pBendRange->load();
        volumeGain.reset (sampleRate, 0.02);
        const float vol = pVolume->load();
        volumeGain.setCurrentAndTargetValue (vol <= -59.9f ? 0.0f : juce::Decibels::decibelsToGain (vol));
        toneSmoothed = pTone->load();
        satSmoothed = pSaturation->load() * 0.01f;
        lowPass.reset();
        highShelf.reset();
        updateToneFilters();
        activeVoices = 0;
        usedVoices = 0;
    }

    void DooblrMellotronProcessor::releaseResources() {}

    bool DooblrMellotronProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
    {
        const auto out = layouts.getMainOutputChannelSet();
        return (out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono())
               && layouts.getMainInputChannelSet().isDisabled();
    }

    void DooblrMellotronProcessor::updateToneFilters()
    {
        const double t = toneSmoothed;
        const double top = std::min (20000.0, sampleRate * 0.45);
        const double cutoff = t < 50.0 ? top * std::pow (600.0 / top, (50.0 - t) / 50.0) : top;
        lowPass.setLowPass (sampleRate, cutoff, 0.7071);
        highShelf.setHighShelf (sampleRate, 3000.0, t > 50.0 ? (t - 50.0) / 50.0 * 9.0 : 0.0);
    }

    void DooblrMellotronProcessor::startVoice (Voice& v, const Instrument& inst, int instIndex, int zoneIndex, int note, int key, float velocity)
    {
        const auto& zone = inst.zones[(size_t) zoneIndex];
        const float sens = juce::jlimit (0.0f, 1.0f, pVelocity->load() * 0.01f);
        const float attackSamples = (float) std::max (1.0, pAttack->load() * 0.001 * sampleRate);
        v = Voice {};
        v.stage = Voice::Stage::attack;
        v.inst = &inst;
        v.zone = &zone;
        v.instIndex = instIndex;
        v.note = note;
        v.key = key;
        v.held = true;
        v.baseRatio = std::exp2 ((double) (key - zone.root) / 12.0) * zone.sampleRate / sampleRate;
        v.velGain = voiceGain * ((1.0f - sens) + sens * std::pow (juce::jlimit (0.0f, 1.0f, velocity), 1.6f));
        v.attackStep = 1.0f / attackSamples;
        v.endFadeLength = std::max (1.0, tapeEndFadeMs * 0.001 * zone.sampleRate);
        v.age = ++ageCounter;
    }

    void DooblrMellotronProcessor::releaseVoice (Voice& v)
    {
        if (v.stage == Voice::Stage::off)
            return;
        v.stage = Voice::Stage::release;
        const double samples = std::max (1.0, pRelease->load() * 0.001 * sampleRate);
        v.releaseCoef = (float) std::exp (std::log (1.0e-4) / samples);
    }

    void DooblrMellotronProcessor::fadeVoice (Voice& v, double ms)
    {
        if (v.stage == Voice::Stage::off)
            return;
        v.fading = true;
        v.held = false;
        v.pedal = false;
        const double samples = std::max (1.0, ms * 0.001 * sampleRate);
        v.gateStep = -std::max (v.gate, 1.0e-3f) / (float) samples;
    }

    DooblrMellotronProcessor::Voice* DooblrMellotronProcessor::findFreeVoice() noexcept
    {
        for (auto& v : voices)
            if (v.stage == Voice::Stage::off)
                return &v;
        return nullptr;
    }

    void DooblrMellotronProcessor::noteOn (int note, float velocity)
    {
        if (playing == nullptr)
        {
            droppedNotes.fetch_add (1);
            return;
        }

        const int key = note + params::octaveSemitones ((int) std::lround (pOctave->load()));
        const int zoneIndex = playing->zoneForKey (key);
        if (zoneIndex < 0)
        {
            droppedNotes.fetch_add (1);
            return;
        }

        // Same key again: the tape restarts; the previous playback fades out quickly.
        for (auto& v : voices)
            if (v.stage != Voice::Stage::off && ! v.fading && v.note == note && (v.held || v.pedal))
                fadeVoice (v, retriggerFadeMs);

        int sounding = 0;
        for (const auto& v : voices)
            sounding += (v.stage != Voice::Stage::off && ! v.fading) ? 1 : 0;

        if (sounding >= maxPolyphony)
        {
            // Steal the oldest released voice, else the oldest held one, with a short fade.
            Voice* victim = nullptr;
            for (auto& v : voices)
                if (v.stage == Voice::Stage::release && ! v.fading && (victim == nullptr || v.age < victim->age))
                    victim = &v;
            if (victim == nullptr)
                for (auto& v : voices)
                    if (v.stage != Voice::Stage::off && ! v.fading && (victim == nullptr || v.age < victim->age))
                        victim = &v;
            if (victim != nullptr)
                fadeVoice (*victim, stealFadeMs);
        }

        Voice* slot = findFreeVoice();
        if (slot == nullptr)
        {
            // Every slot is busy (many voices still fading): reuse the quietest fading one.
            for (auto& v : voices)
                if (v.fading && (slot == nullptr || v.env * v.gate < slot->env * slot->gate))
                    slot = &v;
        }
        if (slot == nullptr)
        {
            droppedNotes.fetch_add (1);
            return;
        }

        startVoice (*slot, *playing, playingIndex.load(), zoneIndex, note, key, velocity);
    }

    void DooblrMellotronProcessor::noteOff (int note)
    {
        for (auto& v : voices)
        {
            if (v.stage == Voice::Stage::off || v.note != note || ! v.held)
                continue;
            v.held = false;
            if (sustainPedal)
                v.pedal = true;
            else
                releaseVoice (v);
        }
    }

    void DooblrMellotronProcessor::handleMidi (const juce::MidiMessage& m)
    {
        if (m.isNoteOn())
            noteOn (m.getNoteNumber(), m.getFloatVelocity());
        else if (m.isNoteOff())
            noteOff (m.getNoteNumber());
        else if (m.isPitchWheel())
            bendWheel = juce::jlimit (-1.0f, 1.0f, (float) (m.getPitchWheelValue() - 8192) / 8192.0f);
        else if (m.isSustainPedalOn())
            sustainPedal = true;
        else if (m.isSustainPedalOff())
        {
            sustainPedal = false;
            for (auto& v : voices)
                if (v.stage != Voice::Stage::off && v.pedal && ! v.held)
                {
                    v.pedal = false;
                    releaseVoice (v);
                }
        }
        else if (m.isAllSoundOff())
        {
            for (auto& v : voices)
                fadeVoice (v, stealFadeMs);
        }
        else if (m.isAllNotesOff())
        {
            for (auto& v : voices)
            {
                v.held = v.pedal = false;
                releaseVoice (v);
            }
        }
    }

    void DooblrMellotronProcessor::crossfadeHeldVoices (const Instrument& next, int nextIndex)
    {
        const double fadeSamples = std::max (1.0, switchFadeMs * 0.001 * sampleRate);
        for (auto& old : voices)
        {
            if (old.stage == Voice::Stage::off || old.stage == Voice::Stage::release || old.fading
                || old.inst == &next || ! (old.held || old.pedal))
                continue;

            const int zoneIndex = next.zoneForKey (old.key);
            if (zoneIndex < 0)
                continue; // the new instrument has no sample for this key: the old one keeps playing
            const auto& zone = next.zones[(size_t) zoneIndex];
            const double pos = old.pos * zone.sampleRate / old.zone->sampleRate;
            if (pos >= (double) zone.length() - 3.0 * std::max (1.0, tapeEndFadeMs * 0.001 * zone.sampleRate))
                continue;

            Voice* slot = findFreeVoice();
            if (slot == nullptr)
                continue;

            const Voice copy = old;
            startVoice (*slot, next, nextIndex, zoneIndex, copy.note, copy.key, 1.0f);
            slot->velGain = copy.velGain;
            slot->held = copy.held;
            slot->pedal = copy.pedal;
            slot->stage = copy.stage;
            slot->env = copy.env;
            slot->attackStep = copy.attackStep;
            slot->pos = pos;
            slot->age = copy.age;
            slot->gate = 0.0f;
            slot->gateStep = (float) (1.0 / fadeSamples);

            old.fading = true;
            old.held = old.pedal = false;
            old.gateStep = (float) (-old.gate / fadeSamples);
        }
    }

    void DooblrMellotronProcessor::updateInstrument()
    {
        const int sel = getSelectedInstrument();
        if (sel != lastSelected)
        {
            library->prioritise (sel);
            lastSelected = sel;
        }

        if (const auto* inst = library->instrument (sel); inst != nullptr && inst != playing)
        {
            if (playing != nullptr && (int) std::lround (pSwitchMode->load()) == 1)
                crossfadeHeldVoices (*inst, sel);
            playing = inst;
            playingIndex = sel;
        }
    }

    void DooblrMellotronProcessor::render (float* out, int numSamples)
    {
        const double wowInc = twoPi * 0.55 / sampleRate, flutterInc = twoPi * 6.6 / sampleRate;
        const float driftNorm = 1.0f / std::sqrt (std::max (1.0e-9f, driftCoef * 0.5f));
        const float toneK = (float) (1.0 - std::exp (-(double) subBlock / (0.03 * sampleRate)));

        for (int start = 0; start < numSamples; start += subBlock)
        {
            const int n = std::min (subBlock, numSamples - start);
            const float bendTarget = bendWheel * pBendRange->load();
            const float fine = pFine->load() * 0.01f;
            const float wowAmount = pWow->load() * 0.01f;

            for (int i = 0; i < n; ++i)
            {
                bendSemis += (bendTarget - bendSemis) * bendCoef;
                float semis = bendSemis + fine;
                if (wowAmount > 0.0f)
                {
                    wowPhase += wowInc;
                    flutterPhase += flutterInc;
                    if (wowPhase > twoPi) wowPhase -= twoPi;
                    if (flutterPhase > twoPi) flutterPhase -= twoPi;
                    rng = rng * 1664525u + 1013904223u;
                    const float noise = (float) (rng >> 8) * (2.0f / 16777216.0f) - 1.0f;
                    drift += (noise - drift) * driftCoef;
                    const float driftUnit = juce::jlimit (-1.0f, 1.0f, drift * driftNorm * 0.577f);
                    // Full depth: wow +-8 cents at 0.55 Hz, flutter +-3 cents at 6.6 Hz, drift +-4 cents.
                    semis += wowAmount * (0.08f * (float) std::sin (wowPhase) + 0.03f * (float) std::sin (flutterPhase) + 0.04f * driftUnit);
                }
                pitch[(size_t) i] = std::exp2 (semis * (1.0f / 12.0f));
            }

            float* m = mono.data();
            std::fill (m, m + n, 0.0f);

            for (auto& v : voices)
            {
                if (v.stage == Voice::Stage::off)
                    continue;

                const std::int16_t* d = v.zone->data.data();
                const int len = v.zone->length();
                for (int i = 0; i < n; ++i)
                {
                    if (v.stage == Voice::Stage::attack)
                    {
                        v.env += v.attackStep;
                        if (v.env >= 1.0f) { v.env = 1.0f; v.stage = Voice::Stage::sustain; }
                    }
                    else if (v.stage == Voice::Stage::release)
                    {
                        v.env *= v.releaseCoef;
                        if (v.env < 1.0e-4f) { v.stage = Voice::Stage::off; break; }
                    }

                    float g = 1.0f;
                    if (v.gateStep != 0.0f)
                    {
                        v.gate += v.gateStep;
                        if (v.gate <= 0.0f) { v.stage = Voice::Stage::off; break; }
                        if (v.gate >= 1.0f) { v.gate = 1.0f; v.gateStep = 0.0f; }
                    }
                    if (v.gate < 1.0f)
                        g = std::sin (v.gate * halfPi);

                    if (v.pos >= (double) (len - 1))
                    {
                        v.stage = Voice::Stage::off; // end of the tape
                        break;
                    }
                    const float endGain = (float) std::min (1.0, ((double) (len - 1) - v.pos) / v.endFadeLength);
                    m[i] += hermite (d, len, v.pos) * v.env * g * endGain * v.velGain;
                    v.pos += v.baseRatio * (double) pitch[(size_t) i];
                }

                if (v.stage == Voice::Stage::off)
                    v = Voice {};
            }

            toneSmoothed += (pTone->load() - toneSmoothed) * toneK;
            satSmoothed += (pSaturation->load() * 0.01f - satSmoothed) * toneK;
            updateToneFilters();
            const float vol = pVolume->load();
            volumeGain.setTargetValue (vol <= -59.9f ? 0.0f : juce::Decibels::decibelsToGain (vol));
            const float sat = satSmoothed;
            const float drive = 1.0f + 4.0f * sat;

            for (int i = 0; i < n; ++i)
            {
                float x = highShelf.process (lowPass.process (m[i]));
                if (sat > 1.0e-4f)
                    x += sat * (std::tanh (drive * x) / drive - x);
                x *= volumeGain.getNextValue();
                out[start + i] = safety (x);
            }
        }
    }

    void DooblrMellotronProcessor::publishViews()
    {
        int active = 0, used = 0;
        for (size_t i = 0; i < voices.size(); ++i)
        {
            const auto& v = voices[i];
            auto& view = views[i];
            if (v.stage == Voice::Stage::off)
            {
                view.key.store (-1, std::memory_order_relaxed);
                continue;
            }
            ++used;
            active += v.fading ? 0 : 1;
            view.instrument.store (v.instIndex, std::memory_order_relaxed);
            view.progress.store ((float) (v.pos / std::max (1, v.zone->length())), std::memory_order_relaxed);
            view.level.store (v.env * v.gate, std::memory_order_relaxed);
            view.held.store (v.held || v.pedal, std::memory_order_relaxed);
            view.key.store (v.key, std::memory_order_release);
        }
        activeVoices = active;
        usedVoices = used;
        viewOctave = params::octaveSemitones ((int) std::lround (pOctave->load()));
    }

    int DooblrMellotronProcessor::readVoices (VoiceView* out, int max) const noexcept
    {
        int count = 0;
        for (const auto& view : views)
        {
            if (count >= max)
                break;
            const int key = view.key.load (std::memory_order_acquire);
            if (key < 0)
                continue;
            out[count++] = { key, view.instrument.load (std::memory_order_relaxed), view.progress.load (std::memory_order_relaxed),
                             view.level.load (std::memory_order_relaxed), view.held.load (std::memory_order_relaxed) };
        }
        return count;
    }

    juce::Range<int> DooblrMellotronProcessor::playableKeys() const noexcept
    {
        int index = playingIndex.load();
        if (index < 0)
            index = getSelectedInstrument();
        const auto* inst = library->instrument (index);
        if (inst == nullptr || inst->zones.empty())
            return {};
        return { inst->lowRoot - Instrument::extendSemitones, inst->highRoot + Instrument::extendSemitones + 1 };
    }

    void DooblrMellotronProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
    {
        juce::ScopedNoDenormals noDenormals;
        const int numSamples = buffer.getNumSamples();
        buffer.clear();
        if (numSamples <= 0 || buffer.getNumChannels() <= 0)
            return;

        updateInstrument();

        float* out = buffer.getWritePointer (0);
        int position = 0;
        for (const auto metadata : midi)
        {
            const int at = juce::jlimit (0, numSamples, metadata.samplePosition);
            if (at > position)
            {
                render (out + position, at - position);
                position = at;
            }
            handleMidi (metadata.getMessage());
        }
        if (position < numSamples)
            render (out + position, numSamples - position);

        for (int ch = 1; ch < buffer.getNumChannels(); ++ch)
            buffer.copyFrom (ch, 0, buffer, 0, 0, numSamples);

        const float peak = buffer.getMagnitude (0, 0, numSamples);
        outputPeak.store (std::max (peak, outputPeak.load (std::memory_order_relaxed) * 0.9f), std::memory_order_relaxed);
        publishViews();
    }

    void DooblrMellotronProcessor::getStateInformation (juce::MemoryBlock& destData)
    {
        auto copy = state.copyState();
        copy.setProperty ("stateVersion", params::stateVersion, nullptr);
        if (auto xml = copy.createXml())
            copyXmlToBinary (*xml, destData);
    }

    void DooblrMellotronProcessor::setStateInformation (const void* data, int sizeInBytes)
    {
        if (auto xml = getXmlFromBinary (data, sizeInBytes); xml != nullptr && xml->hasTagName (state.state.getType()))
            state.replaceState (juce::ValueTree::fromXml (*xml));
        library->prioritise (getSelectedInstrument());
    }

    juce::AudioProcessorEditor* DooblrMellotronProcessor::createEditor()
    {
        return new DooblrMellotronEditor (*this);
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new dooblrmellotron::DooblrMellotronProcessor();
}
