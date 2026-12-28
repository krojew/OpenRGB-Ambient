#ifndef OPENRGB_AMBIENT_SAMPLEGEOMETRY_H
#define OPENRGB_AMBIENT_SAMPLEGEOMETRY_H

#include <array>

// Only the edges of the captured frame are ever read: the top and bottom strips are a tenth of the
// frame high, the left and right strips a twelfth of it wide. ScreenCapture brings just these
// strips across to the CPU, so the divisors it uses and the ones the processors sample with have
// to be the same.
constexpr int resolutionHeightDivisor = 10;
constexpr int resolutionWidthDivisor  = 12;

struct SampleStrip
{
    int x      = 0;
    int y      = 0;
    int width  = 0;
    int height = 0;
};

// Top, bottom, left and right strips of a frame, in pixels.
inline std::array<SampleStrip, 4> sampleStrips(int width, int height) noexcept
{
    const auto stripHeight = height / resolutionHeightDivisor;
    const auto stripWidth  = width / resolutionWidthDivisor;

    return {{
        {0, 0, width, stripHeight},
        {0, height - stripHeight, width, stripHeight},
        {0, 0, stripWidth, height},
        {width - stripWidth, 0, stripWidth, height},
    }};
}

#endif //OPENRGB_AMBIENT_SAMPLEGEOMETRY_H
