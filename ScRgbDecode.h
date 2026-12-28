#ifndef OPENRGB_AMBIENT_SCRGBDECODE_H
#define OPENRGB_AMBIENT_SCRGBDECODE_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include <DirectXPackedVector.h>

// Desktop duplication hands HDR outputs an scRGB surface: linear light, Rec.709 primaries, with
// 1.0 meaning the 80 nit scRGB reference white. Windows composes SDR content at the "SDR content
// brightness" level instead, so SDR white arrives at sdrWhiteNits / 80 and highlights go above
// that; nothing is clipped on the way in.

// Every half float bit pattern mapped to its value. A table turns the decode into one load, which
// measures about six times faster over the border strips of a 4K frame than converting each value.
inline const float *halfToFloatTable() noexcept
{
    static const std::vector<float> table = [] {
        std::vector<float> values(65536);
        for (std::size_t i = 0; i < values.size(); ++i)
            values[i] = DirectX::PackedVector::XMConvertHalfToFloat(
                    static_cast<DirectX::PackedVector::HALF>(i));
        return values;
    }();

    return table.data();
}

// Linear light to an sRGB-encoded 0-255 value, the domain the color factors and the post
// processors work in.
inline float linearToSrgb255(float linear) noexcept
{
    const auto clamped = std::clamp(linear, 0.0f, 1.0f);
    const auto encoded = clamped <= 0.0031308f
                             ? clamped * 12.92f
                             : 1.055f * std::pow(clamped, 1.0f / 2.4f) - 0.055f;
    return encoded * 255.0f;
}

// Brings an averaged linear color into the 0-1 range that an LED can show.
//
// Anything above SDR white is an HDR highlight. Scaling all three channels by the brightest one,
// rather than clamping each on its own, keeps the hue and the saturation: a clamp turns a bright
// saturated color such as (4.0, 1.0, 1.0) into white, whereas this leaves it a saturated red at
// full brightness. The scaling only engages once a channel passes SDR white, so content that stays
// within SDR is untouched.
inline void normalizeHighlights(float &red, float &green, float &blue) noexcept
{
    // scRGB can encode colors outside Rec.709 with negative components.
    red   = std::max(red, 0.0f);
    green = std::max(green, 0.0f);
    blue  = std::max(blue, 0.0f);

    const auto peak = std::max({red, green, blue});
    if (peak > 1.0f)
    {
        const auto scale = 1.0f / peak;
        red   *= scale;
        green *= scale;
        blue  *= scale;
    }
}

#endif //OPENRGB_AMBIENT_SCRGBDECODE_H
