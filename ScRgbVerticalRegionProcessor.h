#ifndef OPENRGB_AMBIENT_SCRGBVERTICALREGIONPROCESSOR_H
#define OPENRGB_AMBIENT_SCRGBVERTICALREGIONPROCESSOR_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include <QtGlobal>

#include <RGBController.h>

#include "ColorPostProcessor.h"
#include "ScRgbDecode.h"

template<ColorPostProcessor CPP>
class ScRgbVerticalRegionProcessor final
{
public:
    ScRgbVerticalRegionProcessor(int samples, std::array<float, 3> colorFactors, CPP colorPostProcessor, bool reversed = false)
            : samples{samples}
            , colorFactors(colorFactors)
            , colorPostProcessor{colorPostProcessor}
            , reversed{reversed}
    {
    }

    // whiteScale is SDR white in multiples of the 80 nit scRGB reference, so dividing by it puts
    // SDR white back at 1.0 whatever the "SDR content brightness" slider is set to.
    void processRegion(RGBColor *result, const std::uint16_t *data, int width, int height, int startX, int realWidth, float whiteScale) const
    {
        if (samples <= 0)
            return;

        const auto sampleHeight = height / samples;
        const auto samplePixels = sampleHeight * width;

        if (samplePixels <= 0 || whiteScale <= 0.0f)
            return;

        const auto *table = halfToFloatTable();

        for (auto sample = 0; sample < samples; ++sample)
        {
            // Averaging happens in linear light, so each row is summed in float and folded into a
            // wider running total to keep the sum exact over a strip of a 4K frame.
            double red = 0;
            double green = 0;
            double blue = 0;

            const auto currentHeight = (sample + 1) * sampleHeight;
            const auto endX = startX + width;

            for (auto y = sample * sampleHeight; y < currentHeight; ++y)
            {
                const auto *row = data + static_cast<std::size_t>(y) * realWidth * 4;

                float rowRed = 0;
                float rowGreen = 0;
                float rowBlue = 0;

                for (auto x = startX; x < endX; ++x)
                {
                    const auto *pixel = row + static_cast<std::size_t>(x) * 4;
                    rowRed   += table[pixel[0]];
                    rowGreen += table[pixel[1]];
                    rowBlue  += table[pixel[2]];
                }

                red   += rowRed;
                green += rowGreen;
                blue  += rowBlue;
            }

            // Dividing by the exact divisor rather than by a precomputed reciprocal keeps full
            // scale white landing on 1.0 instead of a hair under it.
            const auto divisor = static_cast<double>(samplePixels) * whiteScale;
            auto avgR = static_cast<float>(red / divisor);
            auto avgG = static_cast<float>(green / divisor);
            auto avgB = static_cast<float>(blue / divisor);

            normalizeHighlights(avgR, avgG, avgB);

            // Encode first, then apply the color factors, so they scale the same quantity here as
            // they do on the 8 and 10 bit paths.
            const auto outR = linearToSrgb255(avgR) * colorFactors[0];
            const auto outG = linearToSrgb255(avgG) * colorFactors[1];
            const auto outB = linearToSrgb255(avgB) * colorFactors[2];

            // result doubles as the previous frame for the post-processor, so each sample must keep a fixed LED index
            const auto index = reversed ? sample : samples - sample - 1;
            result[index] = colorPostProcessor.process(
                    static_cast<uchar>(std::clamp(std::round(outR), 0.0f, 255.0f)),
                    static_cast<uchar>(std::clamp(std::round(outG), 0.0f, 255.0f)),
                    static_cast<uchar>(std::clamp(std::round(outB), 0.0f, 255.0f)),
                    result[index]
            );
        }
    }

private:
    int samples = 0;
    std::array<float, 3> colorFactors;
    CPP colorPostProcessor;
    bool reversed = false;
};

#endif //OPENRGB_AMBIENT_SCRGBVERTICALREGIONPROCESSOR_H
