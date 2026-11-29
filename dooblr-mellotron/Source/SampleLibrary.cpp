#include "SampleLibrary.h"

#include <algorithm>
#include <map>

namespace dooblrmellotron
{
    namespace catalogue
    {
        namespace
        {
            struct Entry { const char* name; const char* folder; };
            // Append-only. Folder names are the local library's on-disk names.
            constexpr Entry entries[numInstruments] {
                { "Strings A",      "M300A" },
                { "Strings B",      "M300B" },
                { "Violins",        "MK2 Violins" },
                { "String Section", "String Section" },
                { "Cello",          "Cello" },
                { "Flute",          "MK2 Flute" },
                { "Woodwinds",      "Woodwinds" },
                { "Brass A",        "M300 Brass" },
                { "Brass B",        "MK2 Brass" },
                { "Choir",          "Choir" },
            };
        }

        const char* displayName (int index) noexcept { return entries[(size_t) juce::jlimit (0, numInstruments - 1, index)].name; }
        const char* folderName (int index) noexcept { return entries[(size_t) juce::jlimit (0, numInstruments - 1, index)].folder; }

        juce::StringArray displayNames()
        {
            juce::StringArray names;
            for (const auto& e : entries)
                names.add (e.name);
            return names;
        }
    }

    int parseNoteName (juce::StringRef fileStem) noexcept
    {
        const juce::String s = juce::String (fileStem).trim();
        if (s.isEmpty())
            return -1;

        static constexpr int pcs[7] { 9, 11, 0, 2, 4, 5, 7 }; // A B C D E F G
        const auto letter = juce::CharacterFunctions::toUpperCase (s[0]);
        if (letter < 'A' || letter > 'G')
            return -1;

        int pc = pcs[letter - 'A'];
        int i = 1;
        if (s[i] == '#') { ++pc; ++i; }
        else if (s[i] == 'b') { --pc; ++i; }

        bool negative = false;
        if (s[i] == '-' && juce::CharacterFunctions::isDigit (s[i + 1]) && s[i + 1] == '1'
            && ! juce::CharacterFunctions::isDigit (s[i + 2]))
        {
            negative = true;
            ++i;
        }

        if (! juce::CharacterFunctions::isDigit (s[i]))
            return -1;
        const int octave = (negative ? -1 : 1) * (s[i] - '0');
        ++i;
        if (juce::CharacterFunctions::isDigit (s[i]))
            return -1; // two-digit octaves are not note names

        const auto rest = s[i];
        if (rest != 0 && rest != '-' && rest != ' ' && rest != '_' && rest != '.')
            return -1;

        const int midi = (octave + 1) * 12 + pc;
        return midi >= 0 && midi < 128 ? midi : -1;
    }

    void Instrument::buildKeyMap()
    {
        std::sort (zones.begin(), zones.end(), [] (const Zone& a, const Zone& b) { return a.root < b.root; });
        keyZone.fill (-1);
        lowRoot = zones.empty() ? -1 : zones.front().root;
        highRoot = zones.empty() ? -1 : zones.back().root;
        if (zones.empty())
            return;

        for (int key = 0; key < 128; ++key)
        {
            if (key < lowRoot - extendSemitones || key > highRoot + extendSemitones)
                continue;
            int best = -1, bestDistance = 1 << 20;
            for (int z = 0; z < (int) zones.size(); ++z)
            {
                const int d = std::abs (zones[(size_t) z].root - key);
                // Ties take the root above (repitch down).
                if (d < bestDistance || (d == bestDistance && zones[(size_t) z].root > key))
                {
                    best = z;
                    bestDistance = d;
                }
            }
            keyZone[(size_t) key] = (std::int16_t) best;
        }
    }

    namespace
    {
        std::mutex readThreadsMutex;
        std::vector<std::thread::id> readThreads;

        void noteFileRead()
        {
            const std::lock_guard<std::mutex> g (readThreadsMutex);
            const auto id = std::this_thread::get_id();
            if (std::find (readThreads.begin(), readThreads.end(), id) == readThreads.end())
                readThreads.push_back (id);
        }
    }

    std::vector<std::thread::id> fileReadThreads()
    {
        const std::lock_guard<std::mutex> g (readThreadsMutex);
        return readThreads;
    }

    void clearFileReadThreads()
    {
        const std::lock_guard<std::mutex> g (readThreadsMutex);
        readThreads.clear();
    }

    std::unique_ptr<Instrument> loadInstrumentFolder (const juce::File& folder, int index, juce::String& error)
    {
        if (! folder.isDirectory())
        {
            error = "folder not found: " + folder.getFullPathName();
            return nullptr;
        }

        juce::AudioFormatManager formats;
        formats.registerFormat (new juce::WavAudioFormat(), true);
        formats.registerFormat (new juce::AiffAudioFormat(), false);

        auto files = folder.findChildFiles (juce::File::findFiles, false, "*.wav;*.WAV;*.aif;*.aiff;*.AIF;*.AIFF");
        files.sort();

        auto inst = std::make_unique<Instrument>();
        inst->index = index;
        inst->name = catalogue::displayName (index);

        for (const auto& file : files)
        {
            if (file.getFileName().startsWithChar ('.'))
                continue;
            const int root = parseNoteName (file.getFileNameWithoutExtension());
            const bool duplicate = std::any_of (inst->zones.begin(), inst->zones.end(), [root] (const Zone& z) { return z.root == root; });
            if (root < 0 || duplicate)
            {
                ++inst->skippedFiles;
                continue;
            }

            noteFileRead();
            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
            if (reader == nullptr || reader->lengthInSamples <= 0 || reader->lengthInSamples > (juce::int64) 1 << 26
                || reader->numChannels == 0 || reader->sampleRate <= 0.0)
            {
                ++inst->skippedFiles;
                continue;
            }

            const auto length = (int) reader->lengthInSamples;
            const auto channels = (int) reader->numChannels;
            juce::AudioBuffer<float> buffer (channels, length);
            if (! reader->read (&buffer, 0, length, 0, true, true))
            {
                ++inst->skippedFiles;
                continue;
            }

            Zone zone;
            zone.root = root;
            zone.sampleRate = reader->sampleRate;
            zone.fileName = file.getFileName();
            zone.data.resize ((size_t) length);
            const float scale = 32767.0f / (float) channels;
            for (int n = 0; n < length; ++n)
            {
                float sum = 0.0f;
                for (int ch = 0; ch < channels; ++ch)
                    sum += buffer.getSample (ch, n);
                zone.data[(size_t) n] = (std::int16_t) juce::jlimit (-32768, 32767, juce::roundToInt (sum * scale));
            }
            inst->bytes += zone.data.size() * sizeof (std::int16_t);
            inst->zones.push_back (std::move (zone));
        }

        if (inst->zones.empty())
        {
            error = "no note samples in " + folder.getFullPathName();
            return nullptr;
        }

        inst->buildKeyMap();
        inst->minSeconds = 1.0e9;
        inst->maxSeconds = 0.0;
        for (const auto& z : inst->zones)
        {
            inst->minSeconds = std::min (inst->minSeconds, z.seconds());
            inst->maxSeconds = std::max (inst->maxSeconds, z.seconds());
        }
        return inst;
    }

    namespace librarypaths
    {
        juce::File bundleParentDirectory()
        {
            // For a plug-in, JUCE resolves this to the module (the .vst3's binary), not the host app.
            auto f = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
            for (int i = 0; i < 6 && f.getFullPathName().isNotEmpty() && f != f.getParentDirectory(); ++i)
            {
                if (f.hasFileExtension ("vst3") && f.isDirectory())
                    return f.getParentDirectory();
                f = f.getParentDirectory();
            }
            return {};
        }

        juce::Array<juce::File> searchOrder()
        {
            juce::Array<juce::File> paths;
            const auto add = [&paths] (const juce::File& f)
            {
                if (f.getFullPathName().isNotEmpty() && ! paths.contains (f))
                    paths.add (f);
            };

            if (const auto sibling = bundleParentDirectory(); sibling.getFullPathName().isNotEmpty())
                add (sibling.getChildFile (folderName));

            const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
            add (juce::File ("/Library/Audio/Plug-Ins/VST3").getChildFile (folderName));
            add (home.getChildFile ("Library/Audio/Plug-Ins/VST3").getChildFile (folderName));
            add (home.getChildFile ("Library/Application Support/dooblr/mellotron/Samples"));
            return paths;
        }
    }

    // ------------------------------------------------------------------------------------------

    std::shared_ptr<LibraryCache> LibraryCache::get (const juce::File& rootOverride)
    {
        static std::mutex registryMutex;
        static std::map<juce::String, std::weak_ptr<LibraryCache>> registry;

        const std::lock_guard<std::mutex> g (registryMutex);
        const auto key = rootOverride.getFullPathName();
        if (auto existing = registry[key].lock())
            return existing;

        std::shared_ptr<LibraryCache> cache (new LibraryCache (rootOverride));
        registry[key] = cache;
        return cache;
    }

    LibraryCache::LibraryCache (juce::File rootOverride) : override_ (std::move (rootOverride))
    {
        loader.startThread (juce::Thread::Priority::low);
    }

    LibraryCache::~LibraryCache()
    {
        loader.signalThreadShouldExit();
        loader.notify();
        loader.stopThread (10000);
    }

    LibraryCache::SlotState LibraryCache::state (int index) const noexcept
    {
        if (index < 0 || index >= catalogue::numInstruments)
            return SlotState::missing;
        return (SlotState) slots[(size_t) index].state.load();
    }

    juce::String LibraryCache::slotError (int index) const
    {
        const juce::ScopedLock sl (lock);
        return index >= 0 && index < catalogue::numInstruments ? slots[(size_t) index].error : juce::String();
    }

    void LibraryCache::prioritise (int index) noexcept
    {
        if (index >= 0 && index < catalogue::numInstruments && priority.exchange (index) != index)
            loader.notify();
    }

    void LibraryCache::rescan()
    {
        working = true;
        rescanRequested = true;
        loader.notify();
    }

    bool LibraryCache::isBusy() const noexcept { return working.load(); }

    juce::File LibraryCache::root() const
    {
        const juce::ScopedLock sl (lock);
        return rootDir;
    }

    juce::Array<juce::File> LibraryCache::searchedPaths() const
    {
        const juce::ScopedLock sl (lock);
        return searched;
    }

    int LibraryCache::numLoaded() const noexcept
    {
        int n = 0;
        for (const auto& s : slots)
            n += s.ptr.load() != nullptr ? 1 : 0;
        return n;
    }

    std::size_t LibraryCache::bytesLoaded() const noexcept
    {
        std::size_t n = 0;
        for (const auto& s : slots)
            if (const auto* inst = s.ptr.load())
                n += inst->bytes;
        return n;
    }

    int LibraryCache::numZonesLoaded() const noexcept
    {
        int n = 0;
        for (const auto& s : slots)
            if (const auto* inst = s.ptr.load())
                n += (int) inst->zones.size();
        return n;
    }

    bool LibraryCache::waitUntilIdle (int timeoutMs) const
    {
        const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
        while (working.load())
        {
            if (juce::Time::getMillisecondCounter() > end)
                return false;
            juce::Thread::sleep (2);
        }
        return true;
    }

    void LibraryCache::resolveRoot()
    {
        juce::Array<juce::File> candidates;
        if (override_.getFullPathName().isNotEmpty())
            candidates.add (override_);
        else
            candidates = librarypaths::searchOrder();

        juce::File chosen;
        for (const auto& dir : candidates)
        {
            if (! dir.isDirectory())
                continue;
            for (int i = 0; i < catalogue::numInstruments && chosen == juce::File(); ++i)
                if (dir.getChildFile (catalogue::folderName (i)).isDirectory())
                    chosen = dir;
            if (chosen != juce::File())
                break;
        }

        const juce::ScopedLock sl (lock);
        searched = candidates;
        rootDir = chosen;
        found = chosen != juce::File();
    }

    void LibraryCache::run()
    {
        resolveRoot();

        while (! loader.threadShouldExit())
        {
            if (rescanRequested.exchange (false))
            {
                if (! found.load())
                    resolveRoot();
                for (auto& s : slots)
                {
                    const auto st = (SlotState) s.state.load();
                    if (st == SlotState::missing || st == SlotState::failed)
                        s.state = (int) SlotState::pending;
                }
            }

            // Next slot: the prioritised one if pending, else the first pending in catalogue order.
            int next = -1;
            if (const int p = priority.load(); p >= 0 && p < catalogue::numInstruments
                                                && slots[(size_t) p].state.load() == (int) SlotState::pending)
                next = p;
            for (int i = 0; i < catalogue::numInstruments && next < 0; ++i)
                if (slots[(size_t) i].state.load() == (int) SlotState::pending)
                    next = i;

            if (next < 0)
            {
                if (rescanRequested.load())
                    continue;
                working = false;
                if (rescanRequested.load())
                {
                    working = true;
                    continue;
                }
                loader.wait (-1);
                continue;
            }

            working = true;
            auto& slot = slots[(size_t) next];
            if (! found.load())
            {
                for (auto& s : slots)
                    if (s.state.load() == (int) SlotState::pending)
                        s.state = (int) SlotState::missing;
                const juce::ScopedLock sl (lock);
                for (auto& s : slots)
                    s.error = "sample library not found";
                continue;
            }

            slot.state = (int) SlotState::loading;
            juce::String error;
            auto inst = loadInstrumentFolder (root().getChildFile (catalogue::folderName (next)), next, error);
            if (inst != nullptr)
            {
                slot.owned = std::move (inst);
                slot.ptr.store (slot.owned.get(), std::memory_order_release);
                slot.state = (int) SlotState::loaded;
            }
            else
            {
                const bool folderMissing = ! root().getChildFile (catalogue::folderName (next)).isDirectory();
                slot.state = (int) (folderMissing ? SlotState::missing : SlotState::failed);
                const juce::ScopedLock sl (lock);
                slot.error = error;
            }
        }
    }
}
