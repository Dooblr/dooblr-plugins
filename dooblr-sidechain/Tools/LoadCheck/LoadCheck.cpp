/*
    DooblrSidechainLoadCheck: loads a built or installed dooblr-sidechain.vst3 the way a host does.

    1. dlopen()s the bundle's binary and looks up GetPluginFactory. This goes through
       the same system checks a DAW's plug-in scanner hits (Gatekeeper/quarantine,
       library validation, missing symbols), and prints dlerror() verbatim on failure.
    2. Uses JUCE's VST3 hosting to scan the bundle, instantiate the plug-in, prepare it
       and process a few blocks of audio, checking the output is finite.

    Usage:
      DooblrSidechainLoadCheck [--expect-latency N | --allow-latency] /path/to/dooblr-sidechain.vst3 [expected-version]

    Latency (checked after prepareToPlay at 48 kHz + 32 process blocks):
      default              must be 0 (dooblr-sidechain with Lookahead Off, the default)
      --expect-latency N   must equal N
      --allow-latency      any reported latency is accepted

    Sidechain: the plug-in must expose a second (aux) input bus that accepts mono and stereo and
    can be disabled; the check prints the bus names and layouts and processes audio with it on.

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
                      "usage: %s [--expect-latency N | --allow-latency] /path/to/plugin.vst3 [expected-version]\n",
                      argv0);
    }
}

int main (int argc, char* argv[])
{
    std::optional<int> expectedLatency = 0;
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

    // --- 3. Buses: main in / out plus the sidechain input ------------------------------
    const auto numIn = instance->getBusCount (true), numOut = instance->getBusCount (false);
    for (int b = 0; b < numIn; ++b)
        if (auto* bus = instance->getBus (true, b))
            std::printf ("  input bus %d: \"%s\" %s%s\n", b, bus->getName().toRawUTF8(),
                         bus->getCurrentLayout().getDescription().toRawUTF8(), bus->isEnabled() ? "" : " (disabled)");
    for (int b = 0; b < numOut; ++b)
        if (auto* bus = instance->getBus (false, b))
            std::printf ("  output bus %d: \"%s\" %s\n", b, bus->getName().toRawUTF8(), bus->getCurrentLayout().getDescription().toRawUTF8());

    if (numIn < 2)
        return fail ("no sidechain input bus exposed");
    {
        auto layouts = instance->getBusesLayout();
        bool monoOk = false, disabledOk = false, stereoOk = false;
        layouts.inputBuses.getReference (1) = juce::AudioChannelSet::mono();
        monoOk = instance->checkBusesLayoutSupported (layouts);
        layouts.inputBuses.getReference (1) = juce::AudioChannelSet::disabled();
        disabledOk = instance->checkBusesLayoutSupported (layouts);
        layouts.inputBuses.getReference (1) = juce::AudioChannelSet::stereo();
        stereoOk = instance->checkBusesLayoutSupported (layouts);
        std::printf ("  sidechain layouts: stereo %s, mono %s, disabled %s\n", stereoOk ? "yes" : "NO",
                     monoOk ? "yes" : "NO", disabledOk ? "yes" : "NO");
        if (! (stereoOk && monoOk && disabledOk))
            return fail ("the sidechain bus must accept stereo, mono and disabled");
        if (! instance->setBusesLayout (layouts))
            return fail ("could not set the stereo + stereo sidechain layout");
        if (auto* sc = instance->getBus (true, 1); sc == nullptr || ! sc->isEnabled())
            if (! instance->enableAllBuses())
                return fail ("could not enable the sidechain bus");
        std::printf ("  sidechain bus exposed and enabled: %d channels\n", instance->getBus (true, 1)->getNumberOfChannels());
    }

    instance->prepareToPlay (sampleRate, blockSize);

    // Sized for every bus the host gives us (main in / out plus the optional sidechain).
    const auto numChannels = std::max (2, std::max (instance->getTotalNumInputChannels(), instance->getTotalNumOutputChannels()));
    juce::AudioBuffer<float> buffer (numChannels, blockSize);
    juce::MidiBuffer midi;
    bool finite = true;

    for (int block = 0; block < 32; ++block)
    {
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            for (int i = 0; i < blockSize; ++i)
                buffer.setSample (ch, i, 0.25f * std::sin (0.05f * static_cast<float> (block * blockSize + i)));

        instance->processBlock (buffer, midi);

        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            for (int i = 0; i < blockSize; ++i)
                finite = finite && std::isfinite (buffer.getSample (ch, i));
    }

    const auto latency = instance->getLatencySamples();
    instance->releaseResources();
    std::printf ("  instantiated, %d parameters, latency %d samples, processed 32 blocks: %s\n",
                 instance->getParameters().size(), latency,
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
