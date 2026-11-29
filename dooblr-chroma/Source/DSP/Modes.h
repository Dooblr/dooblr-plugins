#pragma once

#include <array>
#include <cmath>
#include <cstddef>

namespace dooblrchroma::dsp
{
    /** Concert-pitch C4 used as the resonator reference when Pitch is 0.00. */
    inline constexpr float kC4Hz = 261.63f;
    inline constexpr int kMaxModes = 70;
    inline constexpr int kMaxManualPartials = 4;
    inline constexpr int kDensityCounts[4] = { 4, 16, 30, 70 };

    enum class ResType
    {
        string = 0,
        bar,
        marimba,
        plate,
        drumhead,
        membrane,
        openTube,
        closedTube,
        manual
    };

    inline constexpr int kNumResTypes = 9;

    inline const char* resTypeName (ResType t) noexcept
    {
        switch (t)
        {
            case ResType::string:     return "String";
            case ResType::bar:        return "Bar";
            case ResType::marimba:    return "Marimba";
            case ResType::plate:      return "Plate";
            case ResType::drumhead:   return "Drumhead";
            case ResType::membrane:   return "Membrane";
            case ResType::openTube:   return "Open Tube";
            case ResType::closedTube: return "Closed Tube";
            case ResType::manual:     return "Manual";
        }
        return "String";
    }

    inline bool isTube (ResType t) noexcept
    {
        return t == ResType::openTube || t == ResType::closedTube;
    }

    /** How many modes to compute for this type and density index (0..3). */
    int modeCount (ResType type, int densityIndex, float fundamentalHz, float sampleRate) noexcept;

    /** Fill `ratios[0..n)` with f_k / f_0 for the type. `manualRanks` is four 1-based ranks. */
    int fillRatios (ResType type, int n, float* ratios, const float* manualRanks) noexcept;

    /** Physical coupling pickup used by the coupled-resonator path.
        Equals the pre-0.1.4 "0.85 toward centre" location: 0.02 + 0.85 * 0.48. */
    inline constexpr float kCouplePickup = 0.02f + 0.85f * 0.48f;
    /** Drumhead coupling radius (centre = 0, edge = 1), matching pre-0.1.4 r = 1 - 0.85. */
    inline constexpr float kDrumCoupleRadius = 1.0f - 0.85f;

    inline bool hitIsPlanar (ResType type) noexcept
    {
        return type == ResType::plate || type == ResType::membrane || type == ResType::drumhead;
    }

    /** Relative mode amplitude from a physical hit position in [0, 1] along the object
        (and, for planar types, [0, 1] in Y). 0 and 1 are the ends / opposite edges. */
    float hitAmplitude (ResType type, int modeIndex, float ratio, float x, float y) noexcept;

    inline float hitAmplitude (ResType type, int modeIndex, float ratio, float position) noexcept
    {
        return hitAmplitude (type, modeIndex, ratio, position, position);
    }
}
