#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace dooblrmellotron
{
    /** The fixed instrument list. The `instrument` parameter stores an index into it, so the list is
        append-only (sessions store the index). Display names are instrument names only; the folder
        names are the on-disk names in the local sample library (never shown in the UI). */
    namespace catalogue
    {
        inline constexpr int numInstruments = 10;
        inline constexpr int defaultIndex = 3; // String Section

        const char* displayName (int index) noexcept;
        const char* folderName (int index) noexcept;
        juce::StringArray displayNames();
    }

    /** "A#2-1" / "Bb2" / "G2" / "c4" -> MIDI note (C4 = 60, A4 = 69); -1 when the stem does not start
        with a note name and octave. A trailing take suffix ("-1", " 2", "_3") is ignored. */
    int parseNoteName (juce::StringRef fileStem) noexcept;

    /** One sampled key: 16-bit mono PCM held in memory, played from the start (no loop, like a tape). */
    struct Zone
    {
        int root = 60;
        double sampleRate = 44100.0;
        std::vector<std::int16_t> data;
        juce::String fileName;

        int length() const noexcept { return (int) data.size(); }
        double seconds() const noexcept { return sampleRate > 0.0 ? (double) data.size() / sampleRate : 0.0; }
    };

    /** An instrument fully decoded into memory. Immutable once published to the audio thread. */
    struct Instrument
    {
        /** Keys this many semitones beyond the lowest / highest sampled note still play (repitched). */
        static constexpr int extendSemitones = 12;

        int index = -1;
        juce::String name;
        std::vector<Zone> zones;            // sorted by root
        std::array<std::int16_t, 128> keyZone {}; // zone index per MIDI key, -1 = not playable
        int lowRoot = -1, highRoot = -1;
        double minSeconds = 0.0, maxSeconds = 0.0;
        std::size_t bytes = 0;
        int skippedFiles = 0;               // files whose names did not parse or that failed to decode

        int zoneForKey (int key) const noexcept
        {
            return key >= 0 && key < 128 ? (int) keyZone[(size_t) key] : -1;
        }

        /** Maps every key to the nearest sampled root within extendSemitones (ties take the root
            above, so the gap is filled by repitching down). */
        void buildKeyMap();
    };

    /** Loads every WAV / AIFF in `folder` whose name parses as a note. Returns nullptr (and sets
        `error`) when nothing usable is found. Runs on the loader thread only. */
    std::unique_ptr<Instrument> loadInstrumentFolder (const juce::File& folder, int index, juce::String& error);

    namespace librarypaths
    {
        /** Name of the library folder installed next to the plug-in bundle. */
        inline constexpr const char* folderName = "dooblr-mellotron Samples";

        /** The folder holding this plug-in's .vst3 bundle, or an invalid File when not running from one. */
        juce::File bundleParentDirectory();

        /** Where the library is looked for, in order: next to this .vst3 bundle, then the system and
            user VST3 folders, then ~/Library/Application Support/dooblr/mellotron/Samples. */
        juce::Array<juce::File> searchOrder();
    }

    /** Test hook: thread ids that opened a sample file (the loader thread only, never the audio thread). */
    std::vector<std::thread::id> fileReadThreads();
    void clearFileReadThreads();

    /** Process-wide cache of decoded instruments, shared by every plug-in instance that uses the same
        library root. A background thread loads the selected instrument first and then preloads the
        rest. Loaded instruments are never replaced or freed while the cache lives, so the audio
        thread can hold raw pointers to them without locks. */
    class LibraryCache
    {
    public:
        enum class SlotState : int { pending, loading, loaded, missing, failed };

        /** `rootOverride` empty: search librarypaths::searchOrder(). Otherwise only that folder. */
        static std::shared_ptr<LibraryCache> get (const juce::File& rootOverride = {});
        ~LibraryCache();

        /** Audio-thread safe: the instrument, or nullptr while not loaded. */
        const Instrument* instrument (int index) const noexcept
        {
            return index >= 0 && index < catalogue::numInstruments ? slots[(size_t) index].ptr.load (std::memory_order_acquire) : nullptr;
        }

        SlotState state (int index) const noexcept;
        juce::String slotError (int index) const;

        /** Any thread: load this instrument next. */
        void prioritise (int index) noexcept;
        /** Re-resolve a missing library and retry missing / failed instruments. Loaded ones stay. */
        void rescan();

        bool libraryFound() const noexcept { return found.load(); }
        bool isBusy() const noexcept;
        juce::File root() const;
        juce::Array<juce::File> searchedPaths() const;
        int numLoaded() const noexcept;
        std::size_t bytesLoaded() const noexcept;
        int numZonesLoaded() const noexcept;

        /** Tests: blocks until the loader has nothing left to do. */
        bool waitUntilIdle (int timeoutMs) const;

    private:
        explicit LibraryCache (juce::File rootOverride);
        void run();
        void resolveRoot();

        struct Slot
        {
            std::atomic<const Instrument*> ptr { nullptr };
            std::atomic<int> state { (int) SlotState::pending };
            std::unique_ptr<Instrument> owned;
            juce::String error;
        };

        class Loader final : public juce::Thread
        {
        public:
            explicit Loader (LibraryCache& c) : juce::Thread ("dooblr-mellotron loader"), cache (c) {}
            void run() override { cache.run(); }
            LibraryCache& cache;
        };

        const juce::File override_;
        std::array<Slot, catalogue::numInstruments> slots;
        std::atomic<int> priority { catalogue::defaultIndex };
        std::atomic<bool> found { false }, rescanRequested { false }, working { true };
        mutable juce::CriticalSection lock; // root, searched, slot errors
        juce::File rootDir;
        juce::Array<juce::File> searched;
        Loader loader { *this };
    };
}
