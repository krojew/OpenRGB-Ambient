#ifndef OPENRGB_AMBIENT_IMAGEPROCESSOR_H
#define OPENRGB_AMBIENT_IMAGEPROCESSOR_H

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
            , rightRange{rightRange.clampedTo(totalLeds)}
            , leftRange{leftRange.clampedTo(totalLeds)}
            , bottomRange{bottomRange.clampedTo(totalLeds)}
            , topRange{topRange.clampedTo(totalLeds)}
            , topSdrProcessor{topRange.clampedTo(totalLeds).getLength(), colorFactors, colorPostProcessor, topRange.isReversed()}
            , bottomSdrProcessor{bottomRange.clampedTo(totalLeds).getLength(), colorFactors, colorPostProcessor, bottomRange.isReversed()}
            , leftSdrProcessor{leftRange.clampedTo(totalLeds).getLength(), colorFactors, colorPostProcessor, leftRange.isReversed()}
            , rightSdrProcessor{rightRange.clampedTo(totalLeds).getLength(), colorFactors, colorPostProcessor, rightRange.isReversed()}
            , topTenBitProcessor{topRange.clampedTo(totalLeds).getLength(), colorFactors, colorPostProcessor, topRange.isReversed()}
            , bottomTenBitProcessor{bottomRange.clampedTo(totalLeds).getLength(), colorFactors, colorPostProcessor, bottomRange.isReversed()}
            , leftTenBitProcessor{leftRange.clampedTo(totalLeds).getLength(), colorFactors, colorPostProcessor, leftRange.isReversed()}
            , rightTenBitProcessor{rightRange.clampedTo(totalLeds).getLength(), colorFactors, colorPostProcessor, rightRange.isReversed()}
            , topScRgbProcessor{topRange.clampedTo(totalLeds).getLength(), colorFactors, colorPostProcessor, topRange.isReversed()}
            , bottomScRgbProcessor{bottomRange.clampedTo(totalLeds).getLength(), colorFactors, colorPostProcessor, bottomRange.isReversed()}
            , leftScRgbProcessor{leftRange.clampedTo(totalLeds).getLength(), colorFactors, colorPostProcessor, leftRange.isReversed()}
            , rightScRgbProcessor{rightRange.clampedTo(totalLeds).getLength(), colorFactors, colorPostProcessor, rightRange.isReversed()}
            , colors(static_cast<std::size_t>(std::max(totalLeds, 0)))
            , useZoneMapping{useZoneMapping}
    {
        for (const auto &zoneMapping : zoneMappings)
        {
            const auto z = ZoneLedRange{zoneMapping.range.clampedTo(totalLeds), zoneMapping.region, zoneMapping.reversed};
            const auto len = z.range.getLength();
            switch (z.region)
            {
                case ScreenRegion::Top:
                    topZoneRanges.push_back(z.range);
                    topSdrZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    topTenBitZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    topScRgbZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    break;
                case ScreenRegion::Bottom:
                    bottomZoneRanges.push_back(z.range);
                    bottomSdrZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    bottomTenBitZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    bottomScRgbZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    break;
                case ScreenRegion::Left:
                    leftZoneRanges.push_back(z.range);
                    leftSdrZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    leftTenBitZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    leftScRgbZoneProcs.emplace_back(len, colorFactors, colorPostProcessor, z.reversed);
                    break;
                case ScreenRegion::Right:
                    rightZoneRanges.push_back(z.range);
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
            topSdrProcessor.processRegion(colors.data() + regionStart(topRange), data, width, sampleHeight, stridePixels);
            bottomSdrProcessor.processRegion(colors.data() + regionStart(bottomRange), data + 4 * stridePixels * (height - sampleHeight), width, sampleHeight, stridePixels);
            leftSdrProcessor.processRegion(colors.data() + regionStart(leftRange), data, sampleWidth, height, 0, stridePixels);
            rightSdrProcessor.processRegion(colors.data() + regionStart(rightRange), data, sampleWidth, height, width - sampleWidth, stridePixels);
        }
        else
        {
            for (auto i = 0u; i < topZoneRanges.size(); ++i)
                topSdrZoneProcs[i].processRegion(colors.data() + regionStart(topZoneRanges[i]), data, width, sampleHeight, stridePixels);
            for (auto i = 0u; i < bottomZoneRanges.size(); ++i)
                bottomSdrZoneProcs[i].processRegion(colors.data() + regionStart(bottomZoneRanges[i]), data + 4 * stridePixels * (height - sampleHeight), width, sampleHeight, stridePixels);
            for (auto i = 0u; i < leftZoneRanges.size(); ++i)
                leftSdrZoneProcs[i].processRegion(colors.data() + regionStart(leftZoneRanges[i]), data, sampleWidth, height, 0, stridePixels);
            for (auto i = 0u; i < rightZoneRanges.size(); ++i)
                rightSdrZoneProcs[i].processRegion(colors.data() + regionStart(rightZoneRanges[i]), data, sampleWidth, height, width - sampleWidth, stridePixels);
        }

        postColors();
    }

    void processTenBitImage(const std::uint32_t *data, int width, int height, int stridePixels) override
    {
        const auto sampleHeight = height / resolutionHeightDivisor;
        const auto sampleWidth = width / resolutionWidthDivisor;

        if (!useZoneMapping)
        {
            topTenBitProcessor.processRegion(colors.data() + regionStart(topRange), data, width, sampleHeight, stridePixels);
            bottomTenBitProcessor.processRegion(colors.data() + regionStart(bottomRange), data + stridePixels * (height - sampleHeight), width, sampleHeight, stridePixels);
            leftTenBitProcessor.processRegion(colors.data() + regionStart(leftRange), data, sampleWidth, height, 0, stridePixels);
            rightTenBitProcessor.processRegion(colors.data() + regionStart(rightRange), data, sampleWidth, height, width - sampleWidth, stridePixels);
        }
        else
        {
            for (auto i = 0u; i < topZoneRanges.size(); ++i)
                topTenBitZoneProcs[i].processRegion(colors.data() + regionStart(topZoneRanges[i]), data, width, sampleHeight, stridePixels);
            for (auto i = 0u; i < bottomZoneRanges.size(); ++i)
                bottomTenBitZoneProcs[i].processRegion(colors.data() + regionStart(bottomZoneRanges[i]), data + stridePixels * (height - sampleHeight), width, sampleHeight, stridePixels);
            for (auto i = 0u; i < leftZoneRanges.size(); ++i)
                leftTenBitZoneProcs[i].processRegion(colors.data() + regionStart(leftZoneRanges[i]), data, sampleWidth, height, 0, stridePixels);
            for (auto i = 0u; i < rightZoneRanges.size(); ++i)
                rightTenBitZoneProcs[i].processRegion(colors.data() + regionStart(rightZoneRanges[i]), data, sampleWidth, height, width - sampleWidth, stridePixels);
        }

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
            topScRgbProcessor.processRegion(colors.data() + regionStart(topRange), data, width, sampleHeight, stridePixels, whiteScale);
            bottomScRgbProcessor.processRegion(colors.data() + regionStart(bottomRange), bottomData, width, sampleHeight, stridePixels, whiteScale);
            leftScRgbProcessor.processRegion(colors.data() + regionStart(leftRange), data, sampleWidth, height, 0, stridePixels, whiteScale);
            rightScRgbProcessor.processRegion(colors.data() + regionStart(rightRange), data, sampleWidth, height, width - sampleWidth, stridePixels, whiteScale);
        }
        else
        {
            for (auto i = 0u; i < topZoneRanges.size(); ++i)
                topScRgbZoneProcs[i].processRegion(colors.data() + regionStart(topZoneRanges[i]), data, width, sampleHeight, stridePixels, whiteScale);
            for (auto i = 0u; i < bottomZoneRanges.size(); ++i)
                bottomScRgbZoneProcs[i].processRegion(colors.data() + regionStart(bottomZoneRanges[i]), bottomData, width, sampleHeight, stridePixels, whiteScale);
            for (auto i = 0u; i < leftZoneRanges.size(); ++i)
                leftScRgbZoneProcs[i].processRegion(colors.data() + regionStart(leftZoneRanges[i]), data, sampleWidth, height, 0, stridePixels, whiteScale);
            for (auto i = 0u; i < rightZoneRanges.size(); ++i)
                rightScRgbZoneProcs[i].processRegion(colors.data() + regionStart(rightZoneRanges[i]), data, sampleWidth, height, width - sampleWidth, stridePixels, whiteScale);
        }

        postColors();
    }

private:
    static int regionStart(const LedRange &range) noexcept
    {
        return std::min(range.from, range.to);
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

    LedRange topRange;
    LedRange bottomRange;
    LedRange leftRange;
    LedRange rightRange;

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

    std::vector<LedRange> topZoneRanges;
    std::vector<LedRange> bottomZoneRanges;
    std::vector<LedRange> leftZoneRanges;
    std::vector<LedRange> rightZoneRanges;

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
