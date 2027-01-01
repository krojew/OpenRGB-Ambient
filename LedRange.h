//
// Created by Kamil Rojewski on 16.07.2021.
//

#ifndef OPENRGB_AMBIENT_LEDRANGE_H
#define OPENRGB_AMBIENT_LEDRANGE_H

#include <algorithm>

// The part of a LED range the screen edge is sampled into, and the LEDs on either side of it that
// repeat the color at its ends. All counts are in LEDs; start is the first LED of the range.
struct LedSpan
{
    int start  = 0;
    int lead   = 0;
    int length = 0;
    int trail  = 0;
};

struct LedRange
{
    int from = 0;
    int to   = 0;

    // Remapping confines the picture to part of the range: the edge is spread across
    // [sampledFrom, sampledTo) as if that section were the whole range, and the LEDs left over on
    // either side of it repeat the color of the nearest sampled one.
    bool remapped    = false;
    int  sampledFrom = 0;
    int  sampledTo   = 0;

    // A range entered back to front drives the strip the other way round, for a strip mounted
    // against the direction the screen is sampled in.
    inline bool isReversed() const noexcept
    {
        return from > to;
    }

    // Saved ranges can exceed the current LED count, e.g. after a zone resize.
    inline LedRange clampedTo(int ledCount) const noexcept
    {
        const auto max = std::max(ledCount, 0);
        return {std::clamp(from, 0, max),
                std::clamp(to, 0, max),
                remapped,
                std::clamp(sampledFrom, 0, max),
                std::clamp(sampledTo, 0, max)};
    }

    // Where the sampled colors land and how many LEDs repeat the ends. A range that is not
    // remapped is sampled across its whole length and has nothing to repeat.
    inline LedSpan sampledSpan() const noexcept
    {
        const auto first = std::min(from, to);
        const auto last  = std::max(from, to);

        if (!remapped)
        {
            return {first, 0, last - first, 0};
        }

        const auto sampledFirst = std::clamp(std::min(sampledFrom, sampledTo), first, last);
        const auto sampledLast  = std::clamp(std::max(sampledFrom, sampledTo), first, last);

        // A section collapsed to nothing leaves no color to repeat, so the range is sampled whole.
        if (sampledLast <= sampledFirst)
        {
            return {first, 0, last - first, 0};
        }

        return {first, sampledFirst - first, sampledLast - sampledFirst, last - sampledLast};
    }
};

#endif //OPENRGB_AMBIENT_LEDRANGE_H
