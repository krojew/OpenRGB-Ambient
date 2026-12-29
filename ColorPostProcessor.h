//
// Created by Kamil Rojewski on 09.03.2023.
//

#ifndef OPENRGB_AMBIENT_COLORPOSTPROCESSOR_H
#define OPENRGB_AMBIENT_COLORPOSTPROCESSOR_H

#include <algorithm>
#include <concepts>

#include <QtGlobal>

#include <RGBController.h>

template<class T>
concept ColorPostProcessor = requires(T cpp) {
    { cpp.process(uchar(), uchar(), uchar(), RGBColor()) } noexcept -> std::convertible_to<RGBColor>;
};

struct IdentityColorPostProcessor
{
#pragma clang diagnostic push
#pragma ide diagnostic ignored "readability-convert-member-functions-to-static"
    [[nodiscard]] inline RGBColor process(uchar red, uchar green, uchar blue, RGBColor previous) const noexcept {
        return ToRGBColor(red, green, blue);
    }
#pragma clang diagnostic pop
};

struct SmoothingColorPostProcessor
{
    float weight;

    // The blend is rounded, and a step too small to change the stored value still moves by one
    // count. Both matter because the result is fed back in as the previous frame: truncation
    // alone biases every step downward and stalls a static full white on 244, and even rounded,
    // the filter stops once it is within half a count per frame of the target - short of it by
    // up to 0.5 / weight. At weight 0.05 a target of 10 never leaves 0.
    [[nodiscard]] inline RGBColor process(uchar red, uchar green, uchar blue, RGBColor previous) const noexcept {
        const auto previousWeight = 1 - weight;
        const auto blend = [&](uchar current, uchar earlier) -> uchar {
            const auto mixed = std::clamp(current * weight + earlier * previousWeight + 0.5f, 0.0f, 255.0f);
            const auto result = static_cast<uchar>(mixed);

            if (result != earlier || current == earlier)
                return result;

            return current > earlier ? earlier + 1 : earlier - 1;
        };

        return ToRGBColor(
                blend(red, RGBGetRValue(previous)),
                blend(green, RGBGetGValue(previous)),
                blend(blue, RGBGetBValue(previous))
        );
    }
};

template<ColorPostProcessor Inner>
struct SaturatingColorPostProcessor
{
    float saturation;  // 1.0 = no change; >1 = more vivid; 0 = fully gray
    Inner inner;

    [[nodiscard]] inline RGBColor process(uchar red, uchar green, uchar blue, RGBColor previous) const noexcept {
        const float r = red, g = green, b = blue;
        const float gray = (r + g + b) / 3.0f;
        const auto sr = static_cast<uchar>(std::clamp(gray + (r - gray) * saturation, 0.0f, 255.0f));
        const auto sg = static_cast<uchar>(std::clamp(gray + (g - gray) * saturation, 0.0f, 255.0f));
        const auto sb = static_cast<uchar>(std::clamp(gray + (b - gray) * saturation, 0.0f, 255.0f));
        return inner.process(sr, sg, sb, previous);
    }
};

template<ColorPostProcessor Inner>
struct BrightnessColorPostProcessor
{
    float brightness;  // [0.0, 2.0]; 1.0 leaves the sample alone, above 1.0 brightens and clips
    Inner inner;

    // The incoming sample is scaled, not the result. The result is also the previous frame that
    // the smoothing stage reads back, so scaling it would re-apply the factor on every frame and
    // settle far below the requested brightness - at weight 0.09 and brightness 0.42, on 14
    // instead of 107.
    //
    // Each channel is clamped before narrowing: a factor above 1.0 takes bright samples past 255,
    // and converting those to uchar directly is undefined.
    [[nodiscard]] inline RGBColor process(uchar red, uchar green, uchar blue, RGBColor previous) const noexcept {
        const auto scale = [this](uchar channel) -> uchar {
            return static_cast<uchar>(std::clamp(channel * brightness, 0.0f, 255.0f));
        };

        return inner.process(scale(red), scale(green), scale(blue), previous);
    }
};

#endif //OPENRGB_AMBIENT_COLORPOSTPROCESSOR_H
