#include "PluginProcessor.h"

#include "PluginEditor.h"
#include "Presets.h"

namespace dooblrsidechain
{
    namespace id = params::id;

    namespace
    {
        constexpr double maxLookaheadMs = 5.0;
        constexpr double captureSeconds = 24.0;
        constexpr double silentSeconds = 1.5;
        constexpr float silentLevel = 1.0e-5f; // -100 dBFS
    }

    class DooblrSidechainProcessor::LearnThread final : public juce::Thread
    {
    public:
        explicit LearnThread (DooblrSidechainProcessor& p) : juce::Thread ("dooblr-sidechain learn"), owner (p) {}

        void run() override
        {
            while (! threadShouldExit())
            {
                if (owner.getLearnState() == LearnState::analysing)
                {
                    owner.analysePending();
                    owner.triggerAsyncUpdate();
                }
                wait (25);
            }
        }

    private:
        DooblrSidechainProcessor& owner;
    };

    DooblrSidechainProcessor::DooblrSidechainProcessor()
        : juce::AudioProcessor (BusesProperties()
                                    .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                    .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                                    .withInput ("Sidechain", juce::AudioChannelSet::stereo(), true)),
          state (*this, nullptr, "dooblr-sidechain", params::createLayout())
    {
        const auto raw = [this] (const char* pid) { return state.getRawParameterValue (pid); };
        pDepth = raw (id::depth);
        pRelease = raw (id::release);
        pSync = raw (id::sync);
        pReleaseDiv = raw (id::releaseDiv);
        pCurve = raw (id::curve);
        pBand = raw (id::band);
        pAttack = raw (id::attack);
        pHold = raw (id::hold);
        pThreshold = raw (id::threshold);
        pTriggerLp = raw (id::triggerLp);
        pSource = raw (id::source);
        pBeatRate = raw (id::beatRate);
        pCrossover = raw (id::crossover);
        pMix = raw (id::mix);
        pOutput = raw (id::output);
        pLookahead = raw (id::lookahead);
        pLearnBars = raw (id::learnBars);
        pLearnGoal = raw (id::learnGoal);

        ringTrigger.reset (new std::atomic<float>[displayFrames]);
        ringMain.reset (new std::atomic<float>[displayFrames]);
        ringGain.reset (new std::atomic<float>[displayFrames]);
        for (int i = 0; i < displayFrames; ++i)
        {
            ringTrigger[(size_t) i].store (0.0f);
            ringMain[(size_t) i].store (0.0f);
            ringGain[(size_t) i].store (1.0f);
        }
        for (auto& o : onsetRing)
            o.store (-1);

        state.state.setProperty ("stateVersion", params::stateVersion, nullptr);
        learnThread = std::make_unique<LearnThread> (*this);
    }

    DooblrSidechainProcessor::~DooblrSidechainProcessor()
    {
        learnThread->stopThread (4000);
        cancelPendingUpdate();
    }

    bool DooblrSidechainProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
    {
        const auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
        if (in != out || (out != juce::AudioChannelSet::stereo() && out != juce::AudioChannelSet::mono()))
            return false;
        if (layouts.inputBuses.size() > 1)
        {
            const auto sc = layouts.getChannelSet (true, 1);
            if (! sc.isDisabled() && sc != juce::AudioChannelSet::mono() && sc != juce::AudioChannelSet::stereo())
                return false;
        }
        return true;
    }

    void DooblrSidechainProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
    {
        learnThread->stopThread (4000);
        sr = sampleRate;
        detector.prepare (sr);
        envelope.reset();

        juce::dsp::ProcessSpec spec { sr, (juce::uint32) std::max (1, samplesPerBlock), 2 };
        crossover.prepare (spec);
        crossover.setType (juce::dsp::LinkwitzRileyFilterType::lowpass);
        crossoverHz = -1.0f;

        for (auto* s : { &gMinSmooth, &mixSmooth, &outSmooth, &bandSmooth })
            s->reset (sr, 0.02);
        gMinSmooth.setCurrentAndTargetValue (std::pow (10.0f, -pDepth->load() / 20.0f));
        mixSmooth.setCurrentAndTargetValue (pMix->load() * 0.01f);
        outSmooth.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (pOutput->load()));
        bandSmooth.setCurrentAndTargetValue (pBand->load() > 0.5f ? 1.0f : 0.0f);

        delay.setSize (2, (int) std::ceil (maxLookaheadMs * 0.001 * sr) + 2, false, true, false);
        delay.clear();
        delayWrite = 0;
        lookaheadIndex = -1;
        updateLatency (juce::roundToInt (pLookahead->load()));

        silentSamples = 0;
        lastBeatIndex = std::numeric_limits<juce::int64>::min();
        expectedPpq = -1.0;
        frameFill = 0;
        accTrigger = accMain = 0.0f;
        accGain = 1.0f;
        mainFollow = 0.0f;
        mainFollowCoef = (float) std::exp (-1.0 / (0.030 * sr));

        // Learn capture: allocated here, never on the audio thread. Cancels a capture in progress.
        learnState.store ((int) LearnState::idle);
        const auto capacity = (size_t) std::ceil (captureSeconds * sr);
        if (capTrigger.size() != capacity)
        {
            capTrigger.assign (capacity, 0.0f);
            capMain.assign (capacity, 0.0f);
        }
        capHits.assign (4096, 0);
        capWrite.store (0);
        capHitCount.store (0);

        if (learnThreadEnabled)
            learnThread->startThread (juce::Thread::Priority::low);
    }

    void DooblrSidechainProcessor::releaseResources()
    {
        learnThread->stopThread (4000);
    }

    void DooblrSidechainProcessor::updateLatency (int index)
    {
        if (index == lookaheadIndex)
            return;
        lookaheadIndex = index;
        lookaheadSamples = juce::jlimit (0, delay.getNumSamples() - 2, (int) std::lround (params::lookaheadMs (index) * 0.001 * sr));
        delay.clear();
        delayWrite = 0;
        setLatencySamples (lookaheadSamples);
    }

    dsp::DuckSettings DooblrSidechainProcessor::readSettings() const
    {
        dsp::DuckSettings s;
        s.attackMs = pAttack->load();
        s.holdMs = pHold->load();
        s.releaseMs = pRelease->load();
        s.sync = pSync->load() > 0.5f;
        s.releaseDiv = juce::roundToInt (pReleaseDiv->load());
        s.depthDb = pDepth->load();
        s.curve = pCurve->load();
        s.thresholdDb = pThreshold->load();
        s.triggerLpHz = pTriggerLp->load();
        s.lowBand = pBand->load() > 0.5f;
        s.crossoverHz = pCrossover->load();
        s.mix = pMix->load() * 0.01f;
        s.lookaheadMs = params::lookaheadMs (juce::roundToInt (pLookahead->load()));
        return s;
    }

    void DooblrSidechainProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
    {
        juce::ScopedNoDenormals noDenormals;
        const int n = buffer.getNumSamples();
        auto mainBus = getBusBuffer (buffer, true, 0);
        const int numCh = std::min (mainBus.getNumChannels(), 2);
        if (n <= 0 || numCh <= 0)
            return;

        // Sidechain bus (disabled or absent = no sidechain).
        const float* scL = nullptr;
        const float* scR = nullptr;
        if (getBusCount (true) > 1)
        {
            if (auto* bus = getBus (true, 1); bus != nullptr && bus->isEnabled() && bus->getNumberOfChannels() > 0)
            {
                auto sc = getBusBuffer (buffer, true, 1);
                if (sc.getNumChannels() > 0)
                {
                    scL = sc.getReadPointer (0);
                    scR = sc.getNumChannels() > 1 ? sc.getReadPointer (1) : nullptr;
                }
            }
        }

        // Host transport and tempo.
        bool playing = false;
        double ppq = 0.0, bpm = 0.0;
        bool hasPpq = false;
        if (auto* head = getPlayHead())
        {
            if (const auto pos = head->getPosition())
            {
                playing = pos->getIsPlaying();
                if (const auto b = pos->getBpm(); b.hasValue() && *b > 1.0)
                    bpm = *b;
                if (const auto p = pos->getPpqPosition(); p.hasValue())
                {
                    ppq = *p;
                    hasPpq = true;
                }
            }
        }
        hostBpm.store (bpm);
        const double tempo = bpm > 0.0 ? bpm : 120.0;

        // Settings for this block.
        const auto settings = readSettings();
        const auto timing = dsp::toTiming (settings, sr, tempo);
        detector.setThresholdDb (settings.thresholdDb);
        detector.setLowPassHz (settings.triggerLpHz);
        if (settings.crossoverHz != crossoverHz)
        {
            crossoverHz = settings.crossoverHz;
            crossover.setCutoffFrequency (crossoverHz);
        }
        gMinSmooth.setTargetValue (std::pow (10.0f, -settings.depthDb / 20.0f));
        mixSmooth.setTargetValue (settings.mix);
        outSmooth.setTargetValue (juce::Decibels::decibelsToGain (pOutput->load()));
        bandSmooth.setTargetValue (settings.lowBand ? 1.0f : 0.0f);
        updateLatency (juce::roundToInt (pLookahead->load()));

        const bool beatMode = juce::roundToInt (pSource->load()) == 1;

        // Beat trigger: the grid crossings inside this block.
        int numBeatHits = 0;
        if (beatMode && playing && hasPpq)
        {
            const double rate = params::beatRateQuarters (juce::roundToInt (pBeatRate->load()));
            const double qps = tempo / 60.0 / sr; // quarter notes per sample
            if (expectedPpq < 0.0 || std::abs (ppq - expectedPpq) > 0.01)
                lastBeatIndex = std::numeric_limits<juce::int64>::min(); // started or jumped
            auto k = (juce::int64) std::ceil (ppq / rate - 1.0e-9);
            for (;; ++k)
            {
                // First sample at or after the grid line (a tiny tolerance absorbs ppq rounding).
                const auto at = (int) std::max (0.0, std::ceil (((double) k * rate - ppq) / qps - 1.0e-4));
                if (at >= n || numBeatHits >= (int) beatHits.size())
                    break;
                if (k > lastBeatIndex)
                {
                    beatHits[(size_t) numBeatHits++] = at;
                    lastBeatIndex = k;
                }
            }
            expectedPpq = ppq + n * qps;
        }
        else
        {
            expectedPpq = -1.0;
        }

        // Learn capture.
        const bool capturing = learnState.load (std::memory_order_acquire) == (int) LearnState::capturing;
        int capPos = capWrite.load (std::memory_order_relaxed);
        const int capEnd = capTarget.load (std::memory_order_relaxed);
        int capHitsN = capHitCount.load (std::memory_order_relaxed);

        auto* outL = mainBus.getWritePointer (0);
        auto* outR = numCh > 1 ? mainBus.getWritePointer (1) : nullptr;
        auto* delayL = delay.getWritePointer (0);
        auto* delayR = delay.getWritePointer (1);
        const int delaySize = delay.getNumSamples();
        float minGain = 1.0f;
        float scPeak = 0.0f;
        int nextBeat = 0;

        for (int i = 0; i < n; ++i)
        {
            const float sc = scL != nullptr ? (scR != nullptr ? 0.5f * (scL[i] + scR[i]) : scL[i]) : 0.0f;
            scPeak = std::max (scPeak, std::abs (sc));
            bool hit = detector.process (sc) && ! beatMode;
            while (nextBeat < numBeatHits && beatHits[(size_t) nextBeat] <= i)
            {
                hit = true;
                ++nextBeat;
            }
            if (hit)
            {
                envelope.trigger();
                hitCount.fetch_add (1, std::memory_order_relaxed);
                const auto slot = onsetWrite.load (std::memory_order_relaxed);
                onsetRing[(size_t) (slot % onsetSlots)].store (displayCount.load (std::memory_order_relaxed), std::memory_order_relaxed);
                onsetWrite.store (slot + 1, std::memory_order_release);
                if (capturing && beatMode && capPos < capEnd && capHitsN < (int) capHits.size())
                    capHits[(size_t) capHitsN++] = capPos;
            }

            const float e = envelope.next (timing);
            const float gMin = gMinSmooth.getNextValue();
            const float mix = mixSmooth.getNextValue();
            const float outGain = outSmooth.getNextValue();
            const float bandAmt = bandSmooth.getNextValue();
            const float g = dsp::duckGain (e, gMin, mix);
            minGain = std::min (minGain, g);

            const float inL = outL[i];
            const float inR = outR != nullptr ? outR[i] : inL;
            if (capturing && capPos < capEnd)
            {
                capTrigger[(size_t) capPos] = sc;
                capMain[(size_t) capPos] = outR != nullptr ? 0.5f * (inL + inR) : inL;
                ++capPos;
            }

            // Lookahead: the main is delayed, the gain is not, so the duck leads the audio.
            float xL = inL, xR = inR;
            if (lookaheadSamples > 0)
            {
                delayL[delayWrite] = inL;
                delayR[delayWrite] = inR;
                int readPos = delayWrite - lookaheadSamples;
                if (readPos < 0)
                    readPos += delaySize;
                xL = delayL[readPos];
                xR = delayR[readPos];
                if (++delayWrite >= delaySize)
                    delayWrite = 0;
            }

            float yL, yR;
            {
                // The crossover always runs so switching Full <-> Low crossfades without a cold start.
                float loL, hiL, loR, hiR;
                crossover.processSample (0, xL, loL, hiL);
                crossover.processSample (1, xR, loR, hiR);
                if (bandAmt <= 0.0f)
                {
                    yL = xL * g;
                    yR = xR * g;
                }
                else
                {
                    const float bandL = loL * g + hiL, bandR = loR * g + hiR;
                    yL = xL * g + bandAmt * (bandL - xL * g);
                    yR = xR * g + bandAmt * (bandR - xR * g);
                }
            }
            outL[i] = yL * outGain;
            if (outR != nullptr)
                outR[i] = yR * outGain;

            // Display: one frame per 32 samples (trigger level, main level, gain).
            accTrigger = std::max (accTrigger, detector.level());
            const float mainPeak = std::max (std::abs (xL), std::abs (xR));
            mainFollow = mainPeak > mainFollow ? mainPeak : mainFollow * mainFollowCoef;
            accMain = std::max (accMain, mainFollow);
            accGain = std::min (accGain, g);
            if (++frameFill >= displayDecimation)
            {
                const auto count = displayCount.load (std::memory_order_relaxed);
                const auto slot = (size_t) (count % displayFrames);
                ringTrigger[slot].store (accTrigger, std::memory_order_relaxed);
                ringMain[slot].store (accMain, std::memory_order_relaxed);
                ringGain[slot].store (accGain, std::memory_order_relaxed);
                displayCount.store (count + 1, std::memory_order_release);
                frameFill = 0;
                accTrigger = accMain = 0.0f;
                accGain = 1.0f;
            }
        }

        if (capturing)
        {
            if (bpm > 0.0)
                capBpm.store (bpm, std::memory_order_relaxed);
            capWrite.store (capPos, std::memory_order_relaxed);
            capHitCount.store (capHitsN, std::memory_order_relaxed);
            if (capPos >= capEnd)
                learnState.store ((int) LearnState::analysing, std::memory_order_release);
        }

        // Other output channels (none in the supported layouts) stay as they came in.
        grDb.store (minGain < 1.0f ? -juce::Decibels::gainToDecibels (minGain, -120.0f) : 0.0f);

        // Trigger status.
        const bool scPresent = scL != nullptr;
        silentSamples = scPeak < silentLevel ? std::min (silentSamples + n, 1 << 30) : 0;
        TriggerStatus status;
        if (beatMode)
            status = playing && hasPpq ? TriggerStatus::beat : TriggerStatus::beatStopped;
        else if (! scPresent)
            status = TriggerStatus::noSidechain;
        else
            status = silentSamples >= (int) (silentSeconds * sr) ? TriggerStatus::silent : TriggerStatus::sidechain;
        triggerStatus.store ((int) status, std::memory_order_relaxed);
    }

    void DooblrSidechainProcessor::readDisplay (juce::int64 first, int n, float* trigger, float* main, float* gain) const noexcept
    {
        for (int i = 0; i < n; ++i)
        {
            const auto slot = (size_t) ((first + i) % displayFrames);
            trigger[i] = ringTrigger[slot].load (std::memory_order_relaxed);
            main[i] = ringMain[slot].load (std::memory_order_relaxed);
            gain[i] = ringGain[slot].load (std::memory_order_relaxed);
        }
    }

    int DooblrSidechainProcessor::readOnsets (juce::int64* dest, int maxCount) const noexcept
    {
        const int written = onsetWrite.load (std::memory_order_acquire);
        const int count = std::min ({ written, maxCount, onsetSlots });
        for (int i = 0; i < count; ++i)
            dest[i] = onsetRing[(size_t) ((written - 1 - i) % onsetSlots)].load (std::memory_order_relaxed);
        return count;
    }

    // ---- learn ------------------------------------------------------------------------------------

    void DooblrSidechainProcessor::startLearn()
    {
        if (capTrigger.empty())
            return; // not prepared yet
        learnState.store ((int) LearnState::idle, std::memory_order_release);
        const int bars = params::learnBars (juce::roundToInt (pLearnBars->load()));
        const double seconds = bars * 4.0 * 60.0 / getTempo();
        const auto target = (int) std::min ((double) capTrigger.size(), std::max (2.0, seconds) * sr);
        capBpm.store (hostBpm.load());
        capBeatMode.store (juce::roundToInt (pSource->load()) == 1);
        capTarget.store (target);
        capWrite.store (0);
        capHitCount.store (0);
        learnState.store ((int) LearnState::capturing, std::memory_order_release);
    }

    void DooblrSidechainProcessor::cancelLearn()
    {
        const auto s = getLearnState();
        if (s == LearnState::capturing)
            learnState.store ((int) LearnState::idle, std::memory_order_release);
    }

    float DooblrSidechainProcessor::getLearnProgress() const noexcept
    {
        const auto target = capTarget.load();
        return target > 0 ? juce::jlimit (0.0f, 1.0f, (float) capWrite.load() / (float) target) : 0.0f;
    }

    double DooblrSidechainProcessor::getLearnSeconds() const noexcept
    {
        return capTarget.load() / sr;
    }

    std::shared_ptr<const dsp::LearnResult> DooblrSidechainProcessor::getLastLearn() const
    {
        const juce::ScopedLock lock (resultLock);
        return lastLearn;
    }

    void DooblrSidechainProcessor::analysePending()
    {
        // The audio thread stopped writing when it switched the state to analysing.
        dsp::LearnInput in;
        in.trigger = capTrigger.data();
        in.main = capMain.data();
        in.numSamples = std::min (capWrite.load (std::memory_order_acquire), (int) capTrigger.size());
        in.sampleRate = sr;
        in.hostBpm = capBpm.load();
        in.useRecordedHits = capBeatMode.load();
        if (in.useRecordedHits)
            in.recordedHits.assign (capHits.begin(), capHits.begin() + std::min (capHitCount.load(), (int) capHits.size()));
        in.current = readSettings();
        in.goal = juce::roundToInt (pLearnGoal->load());

        auto result = std::make_shared<dsp::LearnResult> (dsp::learn (in));
        {
            const juce::ScopedLock lock (resultLock);
            lastLearn = result;
            pendingApply = result;
        }
        learnState.store ((int) (result->ok ? LearnState::done : LearnState::failed), std::memory_order_release);
    }

    void DooblrSidechainProcessor::handleAsyncUpdate()
    {
        std::shared_ptr<const dsp::LearnResult> result;
        {
            const juce::ScopedLock lock (resultLock);
            result = std::move (pendingApply);
            pendingApply.reset();
        }
        if (result != nullptr && result->ok)
            applyResult (*result);
    }

    bool DooblrSidechainProcessor::runPendingLearnNow()
    {
        if (getLearnState() != LearnState::analysing)
            return false;
        analysePending();
        handleAsyncUpdate();
        return true;
    }

    void DooblrSidechainProcessor::applyResult (const dsp::LearnResult& r)
    {
        const auto set = [this] (const char* pid, float plain)
        {
            if (auto* p = state.getParameter (pid))
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost (p->convertTo0to1 (plain));
                p->endChangeGesture();
            }
        };
        const auto& s = r.settings;
        set (id::attack, s.attackMs);
        set (id::hold, s.holdMs);
        if (s.sync)
            set (id::releaseDiv, (float) s.releaseDiv);
        else
            set (id::release, s.releaseMs);
        set (id::depth, s.depthDb);
        set (id::curve, s.curve);
        set (id::threshold, s.thresholdDb);
    }

    // ---- programs and state --------------------------------------------------------------------

    int DooblrSidechainProcessor::getNumPrograms()
    {
        return (int) presets::factory().size();
    }

    void DooblrSidechainProcessor::setCurrentProgram (int index)
    {
        const auto& all = presets::factory();
        if (index < 0 || index >= (int) all.size())
            return;
        currentProgram = index;
        presets::apply (state, all[(size_t) index]);
    }

    const juce::String DooblrSidechainProcessor::getProgramName (int index)
    {
        const auto& all = presets::factory();
        return index >= 0 && index < (int) all.size() ? all[(size_t) index].name : juce::String();
    }

    juce::AudioProcessorEditor* DooblrSidechainProcessor::createEditor()
    {
        return new DooblrSidechainEditor (*this);
    }

    namespace
    {
        juce::String joinFloats (const std::vector<float>& v)
        {
            juce::StringArray parts;
            for (auto x : v)
                parts.add (juce::String (x, 3));
            return parts.joinIntoString (" ");
        }

        std::vector<float> splitFloats (const juce::String& s)
        {
            std::vector<float> out;
            for (const auto& part : juce::StringArray::fromTokens (s, " ", ""))
                if (part.isNotEmpty())
                    out.push_back (part.getFloatValue());
            return out;
        }
    }

    void DooblrSidechainProcessor::getStateInformation (juce::MemoryBlock& destData)
    {
        auto tree = state.copyState();
        tree.setProperty ("stateVersion", params::stateVersion, nullptr);
        tree.setProperty ("program", currentProgram, nullptr);
        tree.removeChild (tree.getChildWithName ("learn"), nullptr);
        if (const auto r = getLastLearn(); r != nullptr)
        {
            juce::ValueTree l ("learn");
            l.setProperty ("ok", r->ok, nullptr);
            l.setProperty ("message", juce::String (r->message), nullptr);
            l.setProperty ("hits", r->hits, nullptr);
            l.setProperty ("bpm", r->bpm, nullptr);
            l.setProperty ("bpmFromHost", r->bpmFromHost, nullptr);
            l.setProperty ("spacingMs", r->spacingMs, nullptr);
            l.setProperty ("kickDecayMs", r->kickDecayMs, nullptr);
            l.setProperty ("seconds", r->seconds, nullptr);
            l.setProperty ("overlapBefore", r->overlapBefore, nullptr);
            l.setProperty ("overlapAfter", r->overlapAfter, nullptr);
            l.setProperty ("lossBeforeDb", r->lossBeforeDb, nullptr);
            l.setProperty ("lossAfterDb", r->lossAfterDb, nullptr);
            l.setProperty ("costBefore", r->costBefore, nullptr);
            l.setProperty ("costAfter", r->costAfter, nullptr);
            l.setProperty ("scanMs", joinFloats (r->scanReleaseMs), nullptr);
            l.setProperty ("scanCost", joinFloats (r->scanCost), nullptr);
            l.setProperty ("release", r->settings.sync ? (float) dsp::divisionMs (r->settings.releaseDiv, r->bpm) : r->settings.releaseMs, nullptr);
            tree.appendChild (l, nullptr);
        }
        if (auto xml = tree.createXml())
            copyXmlToBinary (*xml, destData);
    }

    void DooblrSidechainProcessor::setStateInformation (const void* data, int sizeInBytes)
    {
        auto xml = getXmlFromBinary (data, sizeInBytes);
        if (xml == nullptr || ! xml->hasTagName (state.state.getType()))
            return;
        auto tree = juce::ValueTree::fromXml (*xml);
        const auto l = tree.getChildWithName ("learn");
        tree.removeChild (l, nullptr);
        currentProgram = juce::jlimit (0, getNumPrograms() - 1, (int) tree.getProperty ("program", 0));
        state.replaceState (tree);

        if (l.isValid())
        {
            auto r = std::make_shared<dsp::LearnResult>();
            r->ok = (bool) l["ok"];
            r->message = l["message"].toString().toStdString();
            r->hits = (int) l["hits"];
            r->bpm = (double) l["bpm"];
            r->bpmFromHost = (bool) l["bpmFromHost"];
            r->spacingMs = (double) l["spacingMs"];
            r->kickDecayMs = (double) l["kickDecayMs"];
            r->seconds = (double) l["seconds"];
            r->overlapBefore = (double) l["overlapBefore"];
            r->overlapAfter = (double) l["overlapAfter"];
            r->lossBeforeDb = (double) l["lossBeforeDb"];
            r->lossAfterDb = (double) l["lossAfterDb"];
            r->costBefore = (double) l["costBefore"];
            r->costAfter = (double) l["costAfter"];
            r->scanReleaseMs = splitFloats (l["scanMs"].toString());
            r->scanCost = splitFloats (l["scanCost"].toString());
            r->settings = readSettings();
            r->settings.sync = false;
            r->settings.releaseMs = (float) (double) l["release"];
            const juce::ScopedLock lock (resultLock);
            lastLearn = r;
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new dooblrsidechain::DooblrSidechainProcessor();
}
