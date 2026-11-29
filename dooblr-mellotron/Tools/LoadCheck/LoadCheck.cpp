/*
    DooblrMellotronLoadCheck: loads a built or installed dooblr-mellotron.vst3 the way a host does.

    1. dlopen()s the bundle's binary and looks up GetPluginFactory. This goes through
       the same system checks a DAW's plug-in scanner hits (Gatekeeper/quarantine,
       library validation, missing symbols), and prints dlerror() verbatim on failure.
    2. Uses JUCE's VST3 hosting to scan the bundle, instantiate the plug-in, prepare it
       and process a few blocks of audio, checking the output is finite.

    Usage:
      DooblrMellotronLoadCheck [--expect-latency N | --allow-latency] [--expect-audio] /path/to/dooblr-mellotron.vst3 [expected-version]

    Latency (checked after prepareToPlay at 48 kHz + 32 process blocks):
      default              must be 0
      --expect-latency N   must equal N
      --allow-latency      any reported latency is accepted

    Instrument: the plug-in must accept MIDI and expose a stereo output with no audio input. The
    check sends a held note (MIDI 60) while processing and reports the output peak.
      --expect-audio       fail unless the note becomes audible within 5 s (the sample library
                           is read on a background thread, so the check keeps processing until then)

    Exit code 0 only when every step succeeds. 2 = bad arguments.
*/

#include <juce_audio_processors/juce_audio_processors.h>

#include <dlfcn.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <optional>

namespace
{
    int fail (const juce::String& message)
    {
        std::fprintf (stderr, "LOAD CHECK FAILED: %s\n", message.toRawUTF8());
        return 1;
    }

    juce::File findBinary (const juce::File& bundle)
    {
        const auto macDir = bundle.getChildFile ("Contents/MacOS");
        const auto named = macDir.getChildFile (bundle.getFileNameWithoutExtension());

        if (named.existsAsFile())
            return named;

        const auto files = macDir.findChildFiles (juce::File::findFiles, false);
        return files.isEmpty() ? juce::File() : files.getFirst();
    }

    void printUsage (const char* argv0)
    {
        std::fprintf (stderr,
                      "usage: %s [--expect-latency N | --allow-latency] [--expect-audio] /path/to/plugin.vst3 [expected-version]\n",
                      argv0);
    }
}

int main (int argc, char* argv[])
{
    std::optional<int> expectedLatency = 0;
    bool expectAudio = false;
    juce::String bundleArg, expectedVersion;

    for (int i = 1; i < argc; ++i)
    {
        const juce::String arg (argv[i]);
        if (arg == "--expect-latency")
        {
            if (i + 1 >= argc)
            {
                printUsage (argv[0]);
                return 2;
            }
            char* end = nullptr;
            const auto value = std::strtol (argv[++i], &end, 10);
            if (end == argv[i] || *end != '\0' || value < 0 || value > 1'000'000)
            {
                std::fprintf (stderr, "LOAD CHECK FAILED: --expect-latency needs a non-negative integer\n");
                return 2;
            }
            expectedLatency = (int) value;
        }
        else if (arg == "--expect-audio")
        {
            expectAudio = true;
        }
        else if (arg == "--allow-latency")
        {
            expectedLatency.reset();
        }
        else if (arg == "-h" || arg == "--help")
        {
            printUsage (argv[0]);
            return 2;
        }
        else if (arg.startsWith ("-"))
        {
            std::fprintf (stderr, "LOAD CHECK FAILED: unknown option %s\n", argv[i]);
            printUsage (argv[0]);
            return 2;
        }
        else if (bundleArg.isEmpty())
        {
            bundleArg = arg;
        }
        else if (expectedVersion.isEmpty())
        {
            expectedVersion = arg;
        }
        else
        {
            printUsage (argv[0]);
            return 2;
        }
    }

    if (bundleArg.isEmpty())
    {
        printUsage (argv[0]);
        return 2;
    }

    const juce::File bundle (juce::File::getCurrentWorkingDirectory().getChildFile (bundleArg));

    if (! bundle.isDirectory())
        return fail ("bundle not found: " + bundle.getFullPathName());

    // --- 1. Raw dynamic-loader check -------------------------------------------------
    const auto binary = findBinary (bundle);

    if (! binary.existsAsFile())
        return fail ("no binary in " + bundle.getFullPathName() + "/Contents/MacOS");

    dlerror();
    void* handle = dlopen (binary.getFullPathName().toRawUTF8(), RTLD_NOW | RTLD_LOCAL);

    if (handle == nullptr)
    {
        const char* error = dlerror();
        return fail (juce::String ("dlopen: ") + (error != nullptr ? error : "unknown error"));
    }

    if (dlsym (handle, "GetPluginFactory") == nullptr)
        return fail ("dlopen succeeded but GetPluginFactory is not exported");

    std::printf ("  dlopen OK, GetPluginFactory exported: %s\n", binary.getFullPathName().toRawUTF8());

    // --- 2. Real VST3 hosting through JUCE ---------------------------------------------
    juce::ScopedJuceInitialiser_GUI juceInit;
    juce::VST3PluginFormat format;
    juce::OwnedArray<juce::PluginDescription> types;
    format.findAllTypesForFile (types, bundle.getFullPathName());

    if (types.isEmpty())
        return fail ("JUCE's VST3 scanner found no plug-in classes in the bundle");

    const auto& description = *types.getFirst();
    std::printf ("  scanned: \"%s\" by %s, version %s, %d in / %d out\n",
                 description.name.toRawUTF8(), description.manufacturerName.toRawUTF8(),
                 description.version.toRawUTF8(), description.numInputChannels,
                 description.numOutputChannels);

    if (expectedVersion.isNotEmpty() && description.version != expectedVersion)
        return fail ("version is " + description.version + ", expected " + expectedVersion);

    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 512;
    juce::String error;
    auto instance = format.createInstanceFromDescription (description, sampleRate, blockSize, error);

    if (instance == nullptr)
        return fail ("instantiation failed: " + error);

    // --- 3. Buses: stereo out, no audio input, MIDI in ------------------------------------
    for (int b = 0; b < instance->getBusCount (true); ++b)
        if (auto* bus = instance->getBus (true, b))
            std::printf ("  input bus %d: \"%s\" %s%s\n", b, bus->getName().toRawUTF8(),
                         bus->getCurrentLayout().getDescription().toRawUTF8(), bus->isEnabled() ? "" : " (disabled)");
    for (int b = 0; b < instance->getBusCount (false); ++b)
        if (auto* bus = instance->getBus (false, b))
            std::printf ("  output bus %d: \"%s\" %s\n", b, bus->getName().toRawUTF8(), bus->getCurrentLayout().getDescription().toRawUTF8());

    if (! instance->acceptsMidi())
        return fail ("the instrument does not accept MIDI");
    if (instance->getTotalNumOutputChannels() != 2)
        return fail ("expected a stereo output, got " + juce::String (instance->getTotalNumOutputChannels()) + " channels");
    if (instance->getTotalNumInputChannels() != 0)
        return fail ("an instrument should have no audio input, got " + juce::String (instance->getTotalNumInputChannels()));

    instance->prepareToPlay (sampleRate, blockSize);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    bool finite = true;
    float peak = 0.0f;
    int blocks = 0, audibleAfterBlocks = -1;
    const auto startMs = juce::Time::getMillisecondCounter();

    // Process at least 32 blocks; keep going (up to 5 s of wall time) until the note is heard.
    // Once audible, 40 more blocks (~0.4 s) so the reported peak is the note's, not its first attack samples.
    while (blocks < 32 || (audibleAfterBlocks < 0 && juce::Time::getMillisecondCounter() - startMs < 5000)
           || (audibleAfterBlocks >= 0 && blocks < audibleAfterBlocks + 40))
    {
        midi.clear();
        if (audibleAfterBlocks < 0 && blocks % 200 == 0) // re-press the key now and then in case it was pressed before the samples loaded
        {
            midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 1);
        }
        buffer.clear();
        instance->processBlock (buffer, midi);
        ++blocks;

        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            for (int i = 0; i < blockSize; ++i)
            {
                const auto v = buffer.getSample (ch, i);
                finite = finite && std::isfinite (v);
                peak = std::max (peak, std::abs (v));
            }
        if (audibleAfterBlocks < 0 && peak > 1.0e-4f)
            audibleAfterBlocks = blocks;
        if (audibleAfterBlocks < 0 && blocks >= 32)
            juce::Thread::sleep (2);
    }

    std::printf ("  held note 60: output peak %.4f (%.1f dBFS), %s\n", peak, 20.0 * std::log10 (std::max (1.0e-9f, peak)),
                 audibleAfterBlocks >= 0 ? ("audible after " + juce::String (audibleAfterBlocks) + " blocks").toRawUTF8() : "SILENT");
    if (expectAudio && audibleAfterBlocks < 0)
        return fail ("no audible output from a held note (sample library missing?)");
    if (peak > 1.0f)
        return fail ("output exceeds 0 dBFS");

    const auto latency = instance->getLatencySamples();
    instance->releaseResources();
    std::printf ("  instantiated, %d parameters, latency %d samples, processed %d blocks: %s\n",
                 instance->getParameters().size(), latency, blocks,
                 finite ? "output finite" : "NON-FINITE OUTPUT");
    instance.reset();

    if (! finite)
        return fail ("processed audio contains NaN/Inf");

    if (expectedLatency.has_value() && latency != *expectedLatency)
    {
        if (*expectedLatency == 0)
            return fail ("expected zero latency, got " + juce::String (latency)
                         + " (pass --expect-latency N or --allow-latency)");
        return fail ("expected latency " + juce::String (*expectedLatency)
                     + " samples, got " + juce::String (latency));
    }

    std::printf ("  load check passed\n");
    return 0;
}
