#ifndef OPENRGB_AMBIENT_TENBITHORIZONTALREGIONPROCESSOR_H
#define OPENRGB_AMBIENT_TENBITHORIZONTALREGIONPROCESSOR_H

#include <algorithm>
#include <array>
#include <cstdint>

#include <QtGlobal>

#include <RGBController.h>

#include "ColorPostProcessor.h"

// Ten bit sRGB surface, as desktop duplication delivers for an output in
// DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709. Channels carry the same transfer function as the eight
// bit path, so dropping two bits is the whole conversion.
template<ColorPostProcessor CPP>
class TenBitHorizontalRegionProcessor final
{
public:
    TenBitHorizontalRegionProcessor(int samples, std::array<float, 3> colorFactors, CPP colorPostProcessor, bool reversed = false)
            : samples{samples}
            , colorFactors(colorFactors)
            , colorPostProcessor{colorPostProcessor}
            , reversed{reversed}
    {
    }

    void processRegion(RGBColor *result, const std::uint32_t *data, int width, int height, int stridePixels) const
    {
        if (samples <= 0) {
            return;
        }

        const auto sampleWidth = width / samples;
        const auto samplePixels = sampleWidth * height;

        if (samplePixels <= 0) {
            return;
        }

        for (auto sample = 0; sample < samples; ++sample)
        {
            uint red = 0;
            uint green = 0;
            uint blue = 0;

            for (auto y = 0; y < height; ++y)
            {
                const auto currentWidth = (sample + 1) * sampleWidth;
                for (auto x = sample * sampleWidth; x < currentWidth; ++x)
                {
                    const auto colors = data[y * stridePixels + x];
                    const ushort curRed = colors & 0x3ff;
                    const ushort curGreen = (colors >> 10) & 0x3ff;
                    const ushort curBlue = (colors >> 20) & 0x3ff;

                    red += curRed;
                    green += curGreen;
                    blue += curBlue;
                }
            }

            const float avgR = red   * colorFactors[0] / samplePixels / 4;
            const float avgG = green * colorFactors[1] / samplePixels / 4;
            const float avgB = blue  * colorFactors[2] / samplePixels / 4;
            // result doubles as the previous frame for the post-processor, so each sample must keep a fixed LED index
            const auto index = reversed ? sample : samples - sample - 1;
            result[index] = colorPostProcessor.process(
                    static_cast<uchar>(std::clamp(avgR, 0.0f, 255.0f)),
                    static_cast<uchar>(std::clamp(avgG, 0.0f, 255.0f)),
                    static_cast<uchar>(std::clamp(avgB, 0.0f, 255.0f)),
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

#endif //OPENRGB_AMBIENT_TENBITHORIZONTALREGIONPROCESSOR_H
