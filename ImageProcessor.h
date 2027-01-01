#ifndef OPENRGB_AMBIENT_IMAGEPROCESSOR_H
#define OPENRGB_AMBIENT_IMAGEPROCESSOR_H

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>
#include <array>

#include <QtGlobal>
#include <QCoreApplication>

#include <RGBController.h>

#include "SdrHorizontalRegionProcessor.h"
#include "SdrVerticalRegionProcessor.h"
#include "TenBitHorizontalRegionProcessor.h"
#include "TenBitVerticalRegionProcessor.h"
#include "ScRgbHorizontalRegionProcessor.h"
#include "ScRgbVerticalRegionProcessor.h"
#include "ColorPostProcessor.h"
#include "LedUpdateEvent.h"
#include "LedRange.h"
#include "SampleGeometry.h"
#include "ZoneMapping.h"

class QObject;

class ImageProcessorBase
{
public:
    virtual ~ImageProcessorBase() = default;

    virtual void processSdrImage(const uchar *data, int width, int height, int stridePixels) = 0;
    virtual void processTenBitImage(const std::uint32_t *data, int width, int height, int stridePixels) = 0;
    virtual void processScRgbImage(const std::uint16_t *data, int width, int height, int stridePixels, float whiteScale) = 0;
};

template<ColorPostProcessor CPP>
class ImageProcessor final
        : public ImageProcessorBase
{
public:
    ImageProcessor(std::string controllerLocation,
                   int totalLeds,
                   LedRange topRange,
                   LedRange bottomRange,
                   LedRange rightRange,
                   LedRange leftRange,
                   const std::vector<ZoneLedRange> &zoneMappings,
                   std::array<float, 3> colorFactors,
                   CPP colorPostProcessor,
                   bool useZoneMapping,
                   QObject *eventReceiver,
                   std::chrono::nanoseconds minSendInterval = std::chrono::nanoseconds::zero())
            : controllerLocation{std::move(controllerLocation)}
            , eventReceiver{eventReceiver}
            , minSendInterval{minSendInterval}
            // Due immediately, so the first captured frame is sent without waiting out an interval.
            , nextSend{std::chrono::steady_clock::now()}
            // Ranges come from the saved configuration and can name LEDs the device does not
            // have, overlap each other, or run backwards. Clamping every range to the device here
            // keeps min(from, to) + length within the color buffer whatever the file holds;
            // overlapping ranges stay legal and simply write the shared LEDs more than once.
            // A range running backwards keeps its span and drives the strip the other way round.
            // A remapped range samples the edge into part of its length only, so the processor
            // behind it takes the length of that section rather than of the whole range.
            , topSpan{topRange.clampedTo(totalLeds).sampledSpan()}
            , bottomSpan{bottomRange.clampedTo(totalLeds).sampledSpan()}
            , leftSpan{leftRange.clampedTo(totalLeds).sampledSpan()}
            , rightSpan{rightRange.clampedTo(totalLeds).sampledSpan()}
            , topSdrProcessor{topSpan.length, colorFactors, colorPostProcessor, topRange.isReversed()}
            , bottomSdrProcessor{bottomSpan.length, colorFactors, colorPostProcessor, bottomRange.isReversed()}
            , leftSdrProcessor{leftSpan.length, colorFactors, colorPostProcessor, leftRange.isReversed()}
            , rightSdrProcessor{rightSpan.length, colorFactors, colorPostProcessor, rightRange.isReversed()}
            , topTenBitProcessor{topSpan.length, colorFactors, colorPostProcessor, topRange.isReversed()}
            , bottomTenBitProcessor{bottomSpan.length, colorFactors, colorPostProcessor, bottomRange.isReversed()}
            , leftTenBitProcessor{leftSpan.length, colorFactors, colorPostProcessor, leftRange.isReversed()}
            , rightTenBitProcessor{rightSpan.length, colorFactors, colorPostProcessor, rightRange.isReversed()}
            , topScRgbProcessor{topSpan.length, colorFactors, colorPostProcessor, topRange.isReversed()}
            , bottomScRgbProcessor{bottomSpan.length, colorFactors, colorPostProcessor, bottomRange.isReversed()}
            , leftScRgbProcessor{leftSpan.length, colorFactors, colorPostProcessor, leftRange.isReversed()}
            , rightScRgbProcessor{rightSpan.length, colorFactors, colorPostProcessor, rightRange.isReversed()}
            , colors(static_cast<std::size_t>(std::max(totalLeds, 0)))
            , useZoneMapping{useZoneMapping}
    {
        for (const auto &zoneMapping : zoneMappings)
        {
            const auto z = ZoneLedRange{zoneMapping.range.clampedTo(totalLeds), zoneMapping.region, zoneMapping.reversed};
            const auto span = z.range.sampledSpan();
            const auto len = span.length;
            switch (z.region)
            {
                case ScreenRegion::Top:
                    topZoneSpans.push_back(span);
                    topSdrZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    topTenBitZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    topScRgbZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    break;
                case ScreenRegion::Bottom:
                    bottomZoneSpans.push_back(span);
                    bottomSdrZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    bottomTenBitZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    bottomScRgbZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    break;
                case ScreenRegion::Left:
                    leftZoneSpans.push_back(span);
                    leftSdrZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    leftTenBitZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    leftScRgbZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    break;
                case ScreenRegion::Right:
                    rightZoneSpans.push_back(span);
                    rightSdrZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    rightTenBitZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    rightScRgbZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    break;
                default:
                    break;
            }
        }
    }

    void processSdrImage(const uchar *data, int width, int height, int stridePixels) override
    {
        const auto sampleHeight = height / resolutionHeightDivisor;
        const auto sampleWidth = width / resolutionWidthDivisor;

        if (!useZoneMapping)
        {
            topSdrProcessor.processRegion(sampleStart(topSpan), data, width, sampleHeight, stridePixels);
            bottomSdrProcessor.processRegion(sampleStart(bottomSpan), data + 4 * stridePixels * (height - sampleHeight), width, sampleHeight, stridePixels);
            leftSdrProcessor.processRegion(sampleStart(leftSpan), data, sampleWidth, height, 0, stridePixels);
            rightSdrProcessor.processRegion(sampleStart(rightSpan), data, sampleWidth, height, width - sampleWidth, stridePixels);
        }
        else
        {
            for (auto i = 0u; i < topZoneSpans.size(); ++i)
                topSdrZoneProcs[i].processRegion(sampleStart(topZoneSpans[i]), data, width, sampleHeight, stridePixels);
            for (auto i = 0u; i < bottomZoneSpans.size(); ++i)
                bottomSdrZoneProcs[i].processRegion(sampleStart(bottomZoneSpans[i]), data + 4 * stridePixels * (height - sampleHeight), width, sampleHeight, stridePixels);
            for (auto i = 0u; i < leftZoneSpans.size(); ++i)
                leftSdrZoneProcs[i].processRegion(sampleStart(leftZoneSpans[i]), data, sampleWidth, height, 0, stridePixels);
            for (auto i = 0u; i < rightZoneSpans.size(); ++i)
                rightSdrZoneProcs[i].processRegion(sampleStart(rightZoneSpans[i]), data, sampleWidth, height, width - sampleWidth, stridePixels);
        }

        repeatSampledEnds();
        postColors();
    }

    void processTenBitImage(const std::uint32_t *data, int width, int height, int stridePixels) override
    {
        const auto sampleHeight = height / resolutionHeightDivisor;
        const auto sampleWidth = width / resolutionWidthDivisor;

        if (!useZoneMapping)
        {
            topTenBitProcessor.processRegion(sampleStart(topSpan), data, width, sampleHeight, stridePixels);
            bottomTenBitProcessor.processRegion(sampleStart(bottomSpan), data + stridePixels * (height - sampleHeight), width, sampleHeight, stridePixels);
            leftTenBitProcessor.processRegion(sampleStart(leftSpan), data, sampleWidth, height, 0, stridePixels);
            rightTenBitProcessor.processRegion(sampleStart(rightSpan), data, sampleWidth, height, width - sampleWidth, stridePixels);
        }
        else
        {
            for (auto i = 0u; i < topZoneSpans.size(); ++i)
                topTenBitZoneProcs[i].processRegion(sampleStart(topZoneSpans[i]), data, width, sampleHeight, stridePixels);
            for (auto i = 0u; i < bottomZoneSpans.size(); ++i)
                bottomTenBitZoneProcs[i].processRegion(sampleStart(bottomZoneSpans[i]), data + stridePixels * (height - sampleHeight), width, sampleHeight, stridePixels);
            for (auto i = 0u; i < leftZoneSpans.size(); ++i)
                leftTenBitZoneProcs[i].processRegion(sampleStart(leftZoneSpans[i]), data, sampleWidth, height, 0, stridePixels);
            for (auto i = 0u; i < rightZoneSpans.size(); ++i)
                rightTenBitZoneProcs[i].processRegion(sampleStart(rightZoneSpans[i]), data, sampleWidth, height, width - sampleWidth, stridePixels);
        }

        repeatSampledEnds();
        postColors();
    }

    void processScRgbImage(const std::uint16_t *data, int width, int height, int stridePixels, float whiteScale) override
    {
        const auto sampleHeight = height / resolutionHeightDivisor;
        const auto sampleWidth = width / resolutionWidthDivisor;

        // Four channels per pixel, so the bottom strip starts that many values into the row.
        const auto *bottomData = data + static_cast<std::size_t>(stridePixels) * (height - sampleHeight) * 4;

        if (!useZoneMapping)
        {
            topScRgbProcessor.processRegion(sampleStart(topSpan), data, width, sampleHeight, stridePixels, whiteScale);
            bottomScRgbProcessor.processRegion(sampleStart(bottomSpan), bottomData, width, sampleHeight, stridePixels, whiteScale);
            leftScRgbProcessor.processRegion(sampleStart(leftSpan), data, sampleWidth, height, 0, stridePixels, whiteScale);
            rightScRgbProcessor.processRegion(sampleStart(rightSpan), data, sampleWidth, height, width - sampleWidth, stridePixels, whiteScale);
        }
        else
        {
            for (auto i = 0u; i < topZoneSpans.size(); ++i)
                topScRgbZoneProcs[i].processRegion(sampleStart(topZoneSpans[i]), data, width, sampleHeight, stridePixels, whiteScale);
            for (auto i = 0u; i < bottomZoneSpans.size(); ++i)
                bottomScRgbZoneProcs[i].processRegion(sampleStart(bottomZoneSpans[i]), bottomData, width, sampleHeight, stridePixels, whiteScale);
            for (auto i = 0u; i < leftZoneSpans.size(); ++i)
                leftScRgbZoneProcs[i].processRegion(sampleStart(leftZoneSpans[i]), data, sampleWidth, height, 0, stridePixels, whiteScale);
            for (auto i = 0u; i < rightZoneSpans.size(); ++i)
                rightScRgbZoneProcs[i].processRegion(sampleStart(rightZoneSpans[i]), data, sampleWidth, height, width - sampleWidth, stridePixels, whiteScale);
        }

        repeatSampledEnds();
        postColors();
    }

private:
    // The first LED the screen is sampled into, which is where the region processor starts writing.
    RGBColor *sampleStart(const LedSpan &span) noexcept
    {
        return colors.data() + span.start + span.lead;
    }

    // The LEDs a remapped range leaves outside its sampled section take the color at the near end
    // of that section, so the whole range stays lit.
    void repeatSampledEnds(const LedSpan &span)
    {
        if (span.length <= 0)
        {
            return;
        }

        auto *const first   = colors.data() + span.start;
        auto *const sampled = first + span.lead;

        std::fill(first, sampled, *sampled);
        std::fill(sampled + span.length, sampled + span.length + span.trail, sampled[span.length - 1]);
    }

    void repeatSampledEnds()
    {
        if (!useZoneMapping)
        {
            repeatSampledEnds(topSpan);
            repeatSampledEnds(bottomSpan);
            repeatSampledEnds(leftSpan);
            repeatSampledEnds(rightSpan);

            return;
        }

        for (const auto &span : topZoneSpans)
            repeatSampledEnds(span);
        for (const auto &span : bottomZoneSpans)
            repeatSampledEnds(span);
        for (const auto &span : leftZoneSpans)
            repeatSampledEnds(span);
        for (const auto &span : rightZoneSpans)
            repeatSampledEnds(span);
    }

    void postColors()
    {
        // A frame arriving before its slot is dropped rather than held back, so what reaches the
        // device is always the newest sample. Slots advance on a fixed schedule instead of from
        // the last frame that went out: measuring from the last one would add that frame's share
        // of capture and processing jitter to every interval, which rounds the achieved rate down
        // to the next whole number of capture frames.
        if (minSendInterval > std::chrono::nanoseconds::zero())
        {
            const auto now = std::chrono::steady_clock::now();
            if (now < nextSend)
                return;

            nextSend += minSendInterval;

            // More than a whole interval behind, after a stall or a capture restart: pick the
            // schedule up from here rather than firing the backlog as a burst.
            if (nextSend < now)
                nextSend = now + minSendInterval;
        }

        QCoreApplication::postEvent(eventReceiver, new LedUpdateEvent{controllerLocation, colors});
    }

    std::string controllerLocation;
    QObject *eventReceiver;
    std::chrono::nanoseconds minSendInterval;
    std::chrono::steady_clock::time_point nextSend;
    bool useZoneMapping = false;

    LedSpan topSpan;
    LedSpan bottomSpan;
    LedSpan leftSpan;
    LedSpan rightSpan;

    SdrHorizontalRegionProcessor<CPP> topSdrProcessor;
    SdrHorizontalRegionProcessor<CPP> bottomSdrProcessor;
    SdrVerticalRegionProcessor<CPP> leftSdrProcessor;
    SdrVerticalRegionProcessor<CPP> rightSdrProcessor;

    TenBitHorizontalRegionProcessor<CPP> topTenBitProcessor;
    TenBitHorizontalRegionProcessor<CPP> bottomTenBitProcessor;
    TenBitVerticalRegionProcessor<CPP> leftTenBitProcessor;
    TenBitVerticalRegionProcessor<CPP> rightTenBitProcessor;

    ScRgbHorizontalRegionProcessor<CPP> topScRgbProcessor;
    ScRgbHorizontalRegionProcessor<CPP> bottomScRgbProcessor;
    ScRgbVerticalRegionProcessor<CPP> leftScRgbProcessor;
    ScRgbVerticalRegionProcessor<CPP> rightScRgbProcessor;

    std::vector<LedSpan> topZoneSpans;
    std::vector<LedSpan> bottomZoneSpans;
    std::vector<LedSpan> leftZoneSpans;
    std::vector<LedSpan> rightZoneSpans;

    std::vector<SdrHorizontalRegionProcessor<CPP>> topSdrZoneProcs;
    std::vector<SdrHorizontalRegionProcessor<CPP>> bottomSdrZoneProcs;
    std::vector<SdrVerticalRegionProcessor<CPP>>   leftSdrZoneProcs;
    std::vector<SdrVerticalRegionProcessor<CPP>>   rightSdrZoneProcs;

    std::vector<TenBitHorizontalRegionProcessor<CPP>> topTenBitZoneProcs;
    std::vector<TenBitHorizontalRegionProcessor<CPP>> bottomTenBitZoneProcs;
    std::vector<TenBitVerticalRegionProcessor<CPP>>   leftTenBitZoneProcs;
    std::vector<TenBitVerticalRegionProcessor<CPP>>   rightTenBitZoneProcs;

    std::vector<ScRgbHorizontalRegionProcessor<CPP>> topScRgbZoneProcs;
    std::vector<ScRgbHorizontalRegionProcessor<CPP>> bottomScRgbZoneProcs;
    std::vector<ScRgbVerticalRegionProcessor<CPP>>   leftScRgbZoneProcs;
    std::vector<ScRgbVerticalRegionProcessor<CPP>>   rightScRgbZoneProcs;

    std::vector<RGBColor> colors;
};

#endif //OPENRGB_AMBIENT_IMAGEPROCESSOR_H
