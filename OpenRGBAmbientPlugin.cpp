#include <chrono>

#include <windows.h>

#include <QThread>

#include "ColorConversion.h"
#include "LedUpdateEvent.h"
#include "ScRgbDecode.h"
#include "ZoneMapping.h"
#include "ReleaseWrapper.h"
#include "ScreenCapture.h"
#include "SettingsTab.h"
#include "Limiter.h"
#include "PluginMetadata.h"

#include "OpenRGBAmbientPlugin.h"

#include <ResourceManagerCallback.h>

using namespace std::chrono_literals;

const TCHAR *OpenRGBAmbientPlugin::END_SESSION_WND_CLASS = TEXT("OpenRGBAmbientPlugin");

namespace
{
    // Zero means the device takes every captured frame, which is what a rate at or above the
    // capture rate asks for: frames cannot be sent faster than they arrive.
    std::chrono::nanoseconds sendInterval(int hz)
    {
        if (hz <= 0 || hz >= Settings::captureRate)
            return std::chrono::nanoseconds::zero();

        return std::chrono::nanoseconds{std::chrono::nanoseconds::period::den / hz};
    }

    LRESULT CALLBACK EndSessionWindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
    {
        if (uMsg == WM_QUERYENDSESSION || uMsg == WM_ENDSESSION)
        {
            const auto plugin = reinterpret_cast<OpenRGBAmbientPlugin *>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
            if (plugin != nullptr)
            {
                // A critical shutdown skips the query phase entirely and only sends WM_ENDSESSION, so
                // both messages have to turn the LEDs off. WM_ENDSESSION with wParam FALSE means the
                // session end was canceled and the machine keeps running.
                if (uMsg == WM_ENDSESSION && wParam == FALSE)
                    plugin->resumeCapture();
                else
                    plugin->turnOffLeds();
            }
        }

        return DefWindowProc(hwnd, uMsg, wParam, lParam);
    }
}

OpenRGBAmbientPlugin::~OpenRGBAmbientPlugin()
{
    destroyEndSessionWindow();
    stopCapture();
}

bool OpenRGBAmbientPlugin::event(QEvent *event)
{
    if (static_cast<int>(event->type()) == LedUpdateEvent::eventType)
    {
        processUpdate(*static_cast<LedUpdateEvent *>(event)); // NOLINT(cppcoreguidelines-pro-type-static-cast-downcast)
        return true;
    }

    return QObject::event(event);
}

OpenRGBPluginInfo OpenRGBAmbientPlugin::GetPluginInfo()
{
    return {
            pluginName,
            pluginDescription,
            pluginVersion,
            "",
            pluginUrl,
            {},
            OPENRGB_PLUGIN_LOCATION_TOP,
            "Ambient",
            "",
            {}
    };
}

unsigned int OpenRGBAmbientPlugin::GetPluginAPIVersion()
{
    return OPENRGB_PLUGIN_API_VERSION;
}

void OpenRGBAmbientPlugin::Load(OpenRGBPluginAPIInterface* plugin_api_ptr)
{
    pluginApiPtr = plugin_api_ptr;

    settings = new Settings{pluginApiPtr->GetConfigurationDirectory(), this};
    debounceTimer = new QTimer{this};
    debounceTimer->setSingleShot(true);
    debounceTimer->setInterval(150);
    connect(debounceTimer, &QTimer::timeout, this, &OpenRGBAmbientPlugin::updateProcessors);
    connect(settings, &Settings::settingsChanged, debounceTimer, qOverload<>(&QTimer::start));

    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, &OpenRGBAmbientPlugin::turnOffLeds, Qt::DirectConnection);

    // create a dummy window to capture WM_QUERYENDSESSION and turn off leds (it's not captured by Qt)

    WNDCLASSEX wx = {};
    wx.cbSize = sizeof(WNDCLASSEX);
    wx.lpfnWndProc = EndSessionWindowProc;
    wx.hInstance = GetModuleHandle(nullptr);
    wx.lpszClassName = END_SESSION_WND_CLASS;
    RegisterClassEx(&wx);

    endSessionWindow = CreateWindowEx(0, END_SESSION_WND_CLASS, TEXT(""), 0, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    if (endSessionWindow != nullptr)
        SetWindowLongPtr(endSessionWindow, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

    updateProcessors();
}

QWidget *OpenRGBAmbientPlugin::GetWidget()
{
    const auto ui = new SettingsTab{pluginApiPtr, *settings};
    connect(this, &OpenRGBAmbientPlugin::previewUpdated, ui, &SettingsTab::updatePreview);
    connect(this, &OpenRGBAmbientPlugin::ledColorsUpdated, ui, &SettingsTab::updateLedColors);
    connect(ui, &SettingsTab::previewChanged, this, &OpenRGBAmbientPlugin::setPreview);
    connect(ui, &SettingsTab::settingsVisibilityChanged, this, &OpenRGBAmbientPlugin::setPauseCapture);
    connect(settings, &Settings::settingsReloaded, ui, &SettingsTab::reloadSettings);

    emit ui->controllerListChanged();

    const auto refreshList = [](auto ui) {
        const auto list = static_cast<SettingsTab *>(ui);
        QMetaObject::invokeMethod(list, &SettingsTab::controllerListChanged, Qt::QueuedConnection);
    };

    return ui;
}

QMenu *OpenRGBAmbientPlugin::GetTrayMenu()
{
    return nullptr;
}

void OpenRGBAmbientPlugin::Unload()
{
    for (const auto controller : pluginApiPtr->GetRGBControllers())
        controller->UnregisterUpdateCallback(settings);

    settings->flush();

    turnOffLeds();
    destroyEndSessionWindow();
}

void OpenRGBAmbientPlugin::ResourceManagerUpdated(unsigned update_reason)
{
    if (update_reason == RESOURCEMANAGER_UPDATE_REASON_DEVICE_LIST_UPDATED || update_reason ==
        RESOURCEMANAGER_UPDATE_REASON_DETECTION_COMPLETE)
    {
        QMetaObject::invokeMethod(settings, &Settings::settingsChanged, Qt::QueuedConnection);
    }
}

void OpenRGBAmbientPlugin::OnProfileAboutToLoad()
{
}

// Profiles arrive on the GUI thread and, when the server pushes one, on a network thread. The
// settings drive widgets, so the work belongs to the thread owning them, and it is posted rather
// than waited on: a profile that lands once the event loop has stopped would otherwise block that
// thread for good.
void OpenRGBAmbientPlugin::OnProfileLoad(nlohmann::json profile_data)
{
    if (QThread::currentThread() == settings->thread())
    {
        settings->fromJson(profile_data);
        return;
    }

    QMetaObject::invokeMethod(settings, [this, profile_data]
    {
        settings->fromJson(profile_data);
    }, Qt::QueuedConnection);
}

nlohmann::json OpenRGBAmbientPlugin::OnProfileSave()
{
    if (QThread::currentThread() == settings->thread())
    {
        return settings->toJson();
    }

    nlohmann::json profile_data;

    const auto collected = QMetaObject::invokeMethod(settings, [this, &profile_data]
    {
        profile_data = settings->toJson();
    }, Qt::BlockingQueuedConnection);

    // Storing the null left behind by a refused call would put an entry in the profile that
    // restores nothing.
    if (!collected)
    {
        return settings->toJson();
    }

    return profile_data;
}

unsigned char* OpenRGBAmbientPlugin::OnSDKCommand(unsigned pkt_id, unsigned char* pkt_data, unsigned* pkt_size)
{
    return nullptr;
}

void OpenRGBAmbientPlugin::ProfileManagerUpdated(unsigned update_reason)
{
}

void OpenRGBAmbientPlugin::SettingsManagerUpdated(unsigned update_reason)
{
}

void OpenRGBAmbientPlugin::setPreview(bool enabled)
{
    preview = enabled;
}

void OpenRGBAmbientPlugin::setPauseCapture(bool enabled)
{
    pauseCapture = enabled;
}

// Per-channel gains applied to one controller's colors. Every term is resolved per location, so a
// setting can be moved from global to per controller by changing only the lookup it uses here.
std::array<float, 3> OpenRGBAmbientPlugin::colorFactorsFor(const std::string &location) const
{
    auto colorFactors = colorTemperatureFactors[settings->colorTemperatureFactorIndex()];

    // Cool white LEDs render white with a blue cast, which scaling blue down cancels.
    if (settings->compensateCoolWhite(location))
        colorFactors[2] *= coolWhiteBlueScale;

    if (settings->colorCorrectionEnabled())
    {
        const auto wall = settings->wallColor();
        const auto wallR = static_cast<float>(wall.red());
        const auto wallG = static_cast<float>(wall.green());
        const auto wallB = static_cast<float>(wall.blue());
        if (wallR > 0) colorFactors[0] *= 255.0f / wallR;
        if (wallG > 0) colorFactors[1] *= 255.0f / wallG;
        if (wallB > 0) colorFactors[2] *= 255.0f / wallB;
    }

    return colorFactors;
}

void OpenRGBAmbientPlugin::updateProcessors()
{
    // A device list update can arrive while the session is ending; rebuilding here would restart
    // capture after the LEDs have already been blacked out.
    if (ledsOff.load(std::memory_order::relaxed))
        return;

    stopCapture();

    processors.clear();

    const auto smoothTransitions = settings->smoothTransitions();
    const auto smoothTransitionsWeight = settings->smoothTransitionsWeight();

    const bool colorCorrectionOn = settings->colorCorrectionEnabled();

    const float saturation = colorCorrectionOn ? settings->saturationBoost() : 1.0f;
    const bool hasSaturation = saturation != 1.0f;

    const auto &controllers = pluginApiPtr->GetRGBControllers();
    for (const auto controller : controllers)
    {
        if (!settings->isControllerSelected(controller->GetLocation()))
            continue;

        // Reshaping a device - a zone resize, or device specific settings such as a segment count -
        // is only signaled to the controller's own callbacks, not to plugins. Without a rebuild the
        // processors keep writing the old LED count, leaving the added LEDs dark.
        controller->RegisterUpdateCallback([](void *settings, unsigned int reason, void *) {
            switch (reason)
            {
                case RGBCONTROLLER_UPDATE_REASON_CONFIGUREZONE:
                case RGBCONTROLLER_UPDATE_REASON_CONFIGUREDEVICE:
                case RGBCONTROLLER_UPDATE_REASON_SETDEVICESPECIFICCONFIGURATION:
                case RGBCONTROLLER_UPDATE_REASON_SETDEVICESPECIFICZONECONFIGURATION:
                case RGBCONTROLLER_UPDATE_REASON_DEVICE_CHANGED:
                    QMetaObject::invokeMethod(static_cast<Settings *>(settings), &Settings::settingsChanged, Qt::QueuedConnection);
                    break;

                default:
                    break;
            }
        }, settings);

        const auto colorFactors = colorFactorsFor(controller->GetLocation());

        const auto brightnessVal = settings->brightness(controller->GetLocation());
        const bool hasBrightness = brightnessVal != 1.0f;

        auto makeProcessor = [&](auto cpp) {
            if (hasBrightness)
                processors.emplace_back(createProcessor(controller, colorFactors,
                    BrightnessColorPostProcessor<decltype(cpp)>{brightnessVal, cpp}));
            else
                processors.emplace_back(createProcessor(controller, colorFactors, cpp));
        };

        if (hasSaturation && smoothTransitions)
            makeProcessor(SaturatingColorPostProcessor<SmoothingColorPostProcessor>{saturation, {smoothTransitionsWeight}});
        else if (hasSaturation)
            makeProcessor(SaturatingColorPostProcessor<IdentityColorPostProcessor>{saturation, {}});
        else if (smoothTransitions)
            makeProcessor(SmoothingColorPostProcessor{smoothTransitionsWeight});
        else
            makeProcessor(IdentityColorPostProcessor{});
    }

    stopFlag = false;
    startCapture();
}

void OpenRGBAmbientPlugin::startCapture()
{
    const auto adapterIdx = static_cast<UINT>(settings->monitorAdapter());
    const auto outputIdx  = settings->monitorOutput();
    captureThread = std::thread([=] {
        while (!stopFlag.load())
        try
        {
            ScreenCapture capture{adapterIdx, outputIdx};
            Limiter limiter{static_cast<float>(Settings::captureRate)};

            while (!stopFlag.load())
            {
                limiter.sleep();

                // Latched once so the frame that is copied and the frame that is read back are
                // decided by the same value; a toggle in between would preview a frame whose
                // middle was never brought across.
                const auto showPreview = preview.load();

                if (!capture.grabContent(showPreview))
                {
                    std::this_thread::sleep_for(1ms);
                    continue;
                }

                const auto image = capture.getScreen();
                processImage(image, capture.getSdrWhiteScale(), showPreview);
            }
        }
        catch (const std::exception &)
        {
            std::this_thread::sleep_for(1s);
        }
    });
}

void OpenRGBAmbientPlugin::stopCapture()
{
    if (captureThread.joinable())
    {
        stopFlag = true;
        captureThread.join();
    }
}

void OpenRGBAmbientPlugin::resumeCapture()
{
    if (!ledsOff.exchange(false))
        return;

    updateProcessors();
}

void OpenRGBAmbientPlugin::destroyEndSessionWindow()
{
    if (endSessionWindow != nullptr)
    {
        SetWindowLongPtr(endSessionWindow, GWLP_USERDATA, 0);
        DestroyWindow(endSessionWindow);
        endSessionWindow = nullptr;
    }

    // The window procedure lives in this module, so the class must not outlive it.
    UnregisterClass(END_SESSION_WND_CLASS, GetModuleHandle(nullptr));
}

void OpenRGBAmbientPlugin::turnOffLeds()
{
    // This can be reached after the plugin API is gone, so guard against nullptr access.
    if (pluginApiPtr == nullptr || settings == nullptr)
        return;

    // Latch before writing black. Capture posts LED updates to the event loop, and the ones already
    // queued when the capture thread stops would otherwise be delivered afterward and light the LEDs
    // back up. The latch also makes repeated shutdown notifications cheap.
    if (ledsOff.exchange(true))
        return;

    stopCapture();

    const auto &controllers = pluginApiPtr->GetRGBControllers();
    for (const auto controller : controllers)
    {
        if (settings->isControllerSelected(controller->GetLocation()))
        {
            controller->SetAllColors(0);
            controller->UpdateLEDs();
        }
    }

    // UpdateLEDs only raises a flag that the controller's own update thread polls on a 1 ms sleep,
    // which Windows' default timer granularity rounds up to roughly 16 ms. Allow a margin for the
    // write to be picked up before the process goes away.
    std::this_thread::sleep_for(100ms);
}

void OpenRGBAmbientPlugin::processImage(const std::shared_ptr<ID3D11Texture2D> &image, float sdrWhiteScale,
                                        bool showPreview)
{
    D3D11_TEXTURE2D_DESC desc;
    image->GetDesc(&desc);

    ID3D11Device *pDevice = nullptr;
    image->GetDevice(&pDevice);

    const auto device = releasing(pDevice);

    ID3D11DeviceContext *pContext = nullptr;
    device->GetImmediateContext(&pContext);

    const auto context = releasing(pContext);

    // A failed map leaves pData and RowPitch untouched, so there is nothing to read and nothing
    // to unmap.
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (FAILED(context->Map(image.get(), 0, D3D11_MAP_READ, 0, &mapped)))
        return;

    // If width = 1920 and bytesPerPixel = 4, a tightly packed buffer would have RowPitch = 7680 bytes.
    // But a GPU might align rows to 8192 bytes, so RowPitch = 8192. Then stridePixels = 8192 / 4 = 2048.
    // To index pixel (x, y), you must use data[y * stridePixels + x], not data[y * width + x].
    const int bytesPerPixel = desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4;
    const int stridePixels = static_cast<int>(mapped.RowPitch) / bytesPerPixel;

    const int width = static_cast<int>(desc.Width);
    const int height = static_cast<int>(desc.Height);

    // When preview is enabled, process frames in real-time even if settings tab is visible (pauseCapture set).
    if (!pauseCapture || showPreview)
    {
        // The surface format says how the pixels are encoded: floating point is scRGB, which only
        // an HDR output produces, and the unsigned normalized formats carry sRGB.
        switch (desc.Format)
        {
            case DXGI_FORMAT_R16G16B16A16_FLOAT:
                for (const auto &processor : processors)
                    processor->processScRgbImage(static_cast<const std::uint16_t *>(mapped.pData), width, height, stridePixels, sdrWhiteScale);
                break;

            case DXGI_FORMAT_R10G10B10A2_UNORM:
                for (const auto &processor : processors)
                    processor->processTenBitImage(static_cast<const std::uint32_t *>(mapped.pData), width, height, stridePixels);
                break;

            default:
                for (const auto &processor : processors)
                    processor->processSdrImage(static_cast<const uchar *>(mapped.pData), width, height, stridePixels);
                break;
        }
    }

    if (showPreview)
    {
        const int srcW = width;
        const int srcH = height;
        constexpr int dstW = 320;
        const int dstH = srcW > 0 ? dstW * srcH / srcW : 180;

        if (desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT)
        {
            const auto *table = halfToFloatTable();
            const auto *hdrData = static_cast<const std::uint16_t *>(mapped.pData);
            const auto inverse = sdrWhiteScale > 0.0f ? 1.0f / sdrWhiteScale : 1.0f;

            QImage previewImg{dstW, dstH, QImage::Format_RGB32};
            for (int y = 0; y < dstH; ++y)
            {
                const int srcY = y * srcH / dstH;
                auto *line = reinterpret_cast<QRgb *>(previewImg.scanLine(y));
                for (int x = 0; x < dstW; ++x)
                {
                    const int srcX = x * srcW / dstW;
                    const auto *pixel = hdrData + (static_cast<std::size_t>(srcY) * stridePixels + srcX) * 4;

                    auto red = table[pixel[0]] * inverse;
                    auto green = table[pixel[1]] * inverse;
                    auto blue = table[pixel[2]] * inverse;
                    normalizeHighlights(red, green, blue);

                    line[x] = qRgb(static_cast<int>(linearToSrgb255(red)),
                                   static_cast<int>(linearToSrgb255(green)),
                                   static_cast<int>(linearToSrgb255(blue)));
                }
            }
            emit previewUpdated(previewImg);
        }
        else if (desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM)
        {
            const auto *hdrData = static_cast<const std::uint32_t *>(mapped.pData);
            QImage previewImg{dstW, dstH, QImage::Format_RGB32};
            for (int y = 0; y < dstH; ++y)
            {
                const int srcY = y * srcH / dstH;
                auto *line = reinterpret_cast<QRgb *>(previewImg.scanLine(y));
                for (int x = 0; x < dstW; ++x)
                {
                    const int srcX = x * srcW / dstW;
                    const std::uint32_t pixel = hdrData[srcY * stridePixels + srcX];
                    line[x] = qRgb((pixel & 0x3ff) >> 2,
                                   ((pixel >> 10) & 0x3ff) >> 2,
                                   ((pixel >> 20) & 0x3ff) >> 2);
                }
            }
            emit previewUpdated(previewImg);
        }
        else
        {
            QImage previewImg{static_cast<const uchar *>(mapped.pData), srcW, srcH, static_cast<int>(mapped.RowPitch), QImage::Format_RGB32};
            emit previewUpdated(previewImg.copy());
        }
    }

    context->Unmap(image.get(), 0);
}

void OpenRGBAmbientPlugin::processUpdate(const LedUpdateEvent &event)
{
    if (ledsOff.load(std::memory_order::relaxed))
        return;

    const auto &location = event.getControllerLocation();

    const auto &controllers = pluginApiPtr->GetRGBControllers();
    const auto controller = std::ranges::find_if(controllers, [&](auto controller) {
        return controller->GetLocation() == location;
    });

    if (controller != std::end(controllers))
    {
        const auto &colors = event.getColors();

        if (settings->getMappingMode(location) == MappingMode::Standard)
        {
            const auto writeRange = [&](const LedRange &range) {
                const int lo = std::min(range.from, range.to);
                const int hi = std::max(range.from, range.to);
                for (int i = lo; i < hi && i < static_cast<int>(colors.size()); ++i)
                    (*controller)->SetColor(i, colors[i]);
            };
            writeRange(settings->getTopRegion(location));
            writeRange(settings->getBottomRegion(location));
            writeRange(settings->getLeftRegion(location));
            writeRange(settings->getRightRegion(location));
        }
        else
        {
            const auto zoneCount = (*controller)->GetZoneCount();
            for (auto i = 0u; i < zoneCount; ++i)
            {
                const auto zone = (*controller)->GetZone(i);
                if (!settings->isZoneEnabled(location, zone.name))
                    continue;

                for (const auto &part : settings->getZoneParts(location, zone.name))
                {
                    if (part.region == ScreenRegion::None)
                        continue;

                    const int absFrom = static_cast<int>(zone.start_idx) + part.from;
                    const int absTo   = static_cast<int>(zone.start_idx) + part.to;
                    const int lo      = std::min(absFrom, absTo);
                    const int hi      = std::max(absFrom, absTo);
                    for (int j = lo; j < hi && j < static_cast<int>(colors.size()); ++j)
                        (*controller)->SetColor(j, colors[j]);
                }
            }
        }

        (*controller)->UpdateLEDs();

        emit ledColorsUpdated(QString::fromStdString(location), colors);
    }
}

template<ColorPostProcessor CPP>
std::unique_ptr<ImageProcessorBase> OpenRGBAmbientPlugin::createProcessor(
    RGBControllerInterface* controller, std::array<float, 3> colorFactors, CPP colorPostProcessor)
{
    const auto location = controller->GetLocation();
    const auto zoneCount = controller->GetZoneCount();
    const auto ledCount = static_cast<int>(controller->GetLEDCount());

    std::vector<ZoneLedRange> zoneMappings;
    for (auto i = 0u; i < zoneCount; ++i)
    {
        const auto zone = controller->GetZone(i);
        if (!settings->isZoneEnabled(location, zone.name))
            continue;

        const auto parts = settings->getZoneParts(location, zone.name);
        for (const auto &part : parts)
        {
            if (part.region == ScreenRegion::None)
                continue;
            const auto local = LedRange{part.from, part.to}.clampedTo(static_cast<int>(zone.leds_count));
            const auto absFrom = static_cast<int>(zone.start_idx) + local.from;
            const auto absTo   = static_cast<int>(zone.start_idx) + local.to;
            zoneMappings.push_back({LedRange{absFrom, absTo}.clampedTo(ledCount), part.region, part.reversed});
        }
    }

    return std::make_unique<ImageProcessor<CPP>>(
            location,
            ledCount,
            settings->getTopRegion(location).clampedTo(ledCount),
            settings->getBottomRegion(location).clampedTo(ledCount),
            settings->getRightRegion(location).clampedTo(ledCount),
            settings->getLeftRegion(location).clampedTo(ledCount),
            std::move(zoneMappings),
            colorFactors,
            colorPostProcessor,
            settings->getMappingMode(location) == MappingMode::Zone,
            this,
            sendInterval(settings->updateRate(location))
    );
}
