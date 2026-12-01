#include "Presets.h"

namespace dooblr303::presets
{
    namespace
    {
        // Acid lines: original patterns written for dooblr-303 (16 steps, notation in Sequencer.h).
        constexpr const char* acidClassic   = "C . C^a C D#s F . C^ C Ga C . A#s G^ C D#a";
        constexpr const char* rolling       = "Ca C C^ C As G F D#s C C C^a _ Gs F D# C";
        constexpr const char* slideMania    = "Cs C^s Cs D#^s Fs Gs A#s C'a . Cs D#s Fa . Gs G^s C";
        constexpr const char* minimalPulse  = "C . . Ca . . C . C . . Ca . C^ . .";
        constexpr const char* lowDrive      = "Cv Cv Ca Cv D#v Cv Fs F# Cv Cv Ga Cv A#v Cv C^s C";
        constexpr const char* hypno         = "C C^ C D# C C^ C Fa C C^ C Gs G^ C A#a C^";
        constexpr const char* tiedUp        = "Ca _ _ C . D#s F _ Ca _ . G A#s C^ _ .";
        constexpr const char* phrygian      = "C C#a C . C C#s C^ . C Ga F# . C C#a Fs D#";
        constexpr const char* octaveBounce  = "Cv C C^a C Cv C C^ Cs Dv D D^a D Gv G G^s A#a";
        constexpr const char* squeak        = "C^a C^s D#^ C^ . A#s G^a . C^s F^ D#^a C^ . G A#s C'a";

        //                         name                     cutoff res  env  decay acc  wave drive tempo pattern
        const Preset table[] {
            { "Line: Acid Classic",      700.0f, 70.0f, 60.0f, 400.0f, 70.0f, 0, 30.0f, 125.0f, acidClassic },
            { "Line: Rolling Sixteens",  500.0f, 60.0f, 70.0f, 350.0f, 60.0f, 0, 30.0f, 128.0f, rolling },
            { "Line: Slide Mania",       900.0f, 80.0f, 50.0f, 600.0f, 80.0f, 0, 35.0f, 122.0f, slideMania },
            { "Line: Minimal Pulse",     400.0f, 85.0f, 75.0f, 300.0f, 90.0f, 1, 30.0f, 126.0f, minimalPulse },
            { "Line: Low Drive",         350.0f, 50.0f, 60.0f, 500.0f, 60.0f, 0, 70.0f, 124.0f, lowDrive },
            { "Line: Hypno",            1200.0f, 75.0f, 40.0f, 800.0f, 50.0f, 0, 30.0f, 130.0f, hypno },
            { "Line: Tied Up",           600.0f, 65.0f, 55.0f, 1200.0f, 60.0f, 1, 30.0f, 118.0f, tiedUp },
            { "Line: Phrygian",          800.0f, 88.0f, 45.0f, 500.0f, 75.0f, 0, 40.0f, 132.0f, phrygian },
            { "Line: Octave Bounce",     650.0f, 72.0f, 65.0f, 380.0f, 70.0f, 1, 30.0f, 127.0f, octaveBounce },
            { "Line: Squeak",           1500.0f, 92.0f, 35.0f, 250.0f, 85.0f, 0, 50.0f, 135.0f, squeak },
            { "Sound: Init Saw",         900.0f, 55.0f, 55.0f, 450.0f, 65.0f, 0, 30.0f, 125.0f, nullptr },
            { "Sound: Round Square",     500.0f, 30.0f, 40.0f, 700.0f, 50.0f, 1, 30.0f, 125.0f, nullptr },
            { "Sound: Screamer",        2500.0f, 95.0f, 70.0f, 300.0f, 100.0f, 0, 90.0f, 125.0f, nullptr },
            { "Sound: Deep Sub",         250.0f, 10.0f, 20.0f, 1500.0f, 30.0f, 1, 10.0f, 125.0f, nullptr },
            { "Sound: Snappy Pluck",     300.0f, 60.0f, 90.0f, 200.0f, 70.0f, 0, 30.0f, 125.0f, nullptr },
            { "Sound: Rubber Bass",      450.0f, 80.0f, 50.0f, 900.0f, 60.0f, 1, 40.0f, 125.0f, nullptr },
        };
    }

    int count() noexcept { return (int) (sizeof (table) / sizeof (table[0])); }
    const Preset& get (int index) noexcept { return table[juce::jlimit (0, count() - 1, index)]; }
    int initIndex() noexcept { return 10; }
    const char* factoryPattern (int slot) noexcept { return table[juce::jlimit (0, 7, slot)].pattern; }
}
