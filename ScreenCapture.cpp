#include <optional>
#include <stdexcept>

#include "ReleaseWrapper.h"
#include "SampleGeometry.h"

#include "ScreenCapture.h"

using namespace std::chrono_literals;

namespace
{
    // How often the SDR white level is re-read. The Windows "SDR content brightness" slider can
    // move at any time and does not invalidate the duplication, so it has to be polled.
    constexpr auto whiteScaleInterval = 500ms;

    // DISPLAYCONFIG_SDR_WHITE_LEVEL is a fixed point multiple of the 80 nit scRGB reference white,
    // scaled by 1000.
    constexpr float whiteLevelDenominator = 1000.0f;

    // How many times the display configuration is re-read when it changes between sizing the
    // buffers and filling them.
    constexpr int displayConfigAttempts = 4;

    // Empty when the white level could not be read, which leaves the caller on its last known
    // value rather than on a gain that would blow the picture out.
    std::optional<float> querySdrWhiteScale(const std::wstring &deviceName)
    {
        UINT32 pathCount = 0;
        UINT32 modeCount = 0;
        std::vector<DISPLAYCONFIG_PATH_INFO> paths;
        std::vector<DISPLAYCONFIG_MODE_INFO> modes;

        // QueryDisplayConfig reports ERROR_INSUFFICIENT_BUFFER when the configuration changes
        // after the sizes were taken, so the pair of calls is retried as a unit.
        auto configRead = false;
        for (auto attempt = 0; attempt < displayConfigAttempts && !configRead; ++attempt)
        {
            if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS)
                return {};

            paths.resize(pathCount);
            modes.resize(modeCount);

            const auto result = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(),
                                                   &modeCount, modes.data(), nullptr);
            if (result == ERROR_SUCCESS)
                configRead = true;
            else if (result != ERROR_INSUFFICIENT_BUFFER)
                return {};
        }

        if (!configRead)
            return {};

        for (UINT32 i = 0; i < pathCount; ++i)
        {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME source = {};
            source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            source.header.size = sizeof(source);
            source.header.adapterId = paths[i].sourceInfo.adapterId;
            source.header.id = paths[i].sourceInfo.id;

            if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS)
                continue;

            if (deviceName != source.viewGdiDeviceName)
                continue;

            DISPLAYCONFIG_SDR_WHITE_LEVEL whiteLevel = {};
            whiteLevel.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
            whiteLevel.header.size = sizeof(whiteLevel);
            whiteLevel.header.adapterId = paths[i].targetInfo.adapterId;
            whiteLevel.header.id = paths[i].targetInfo.id;

            if (DisplayConfigGetDeviceInfo(&whiteLevel.header) != ERROR_SUCCESS)
                return {};

            const auto scale = static_cast<float>(whiteLevel.SDRWhiteLevel) / whiteLevelDenominator;
            if (scale <= 0.0f)
                return {};

            return scale;
        }

        return {};
    }
}

std::vector<ScreenCapture::MonitorInfo> ScreenCapture::enumerateMonitors()
{
    std::vector<MonitorInfo> result;

    IDXGIFactory1 *pFactory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&pFactory))))
        return result;
    const auto factory = releasing(pFactory);

    IDXGIAdapter1 *pAdapter = nullptr;
    for (UINT adapterIdx = 0; factory->EnumAdapters1(adapterIdx, &pAdapter) == S_OK; ++adapterIdx)
    {
        const auto adapter = releasing(pAdapter);

        IDXGIOutput *pOutput = nullptr;
        for (int outputIdx = 0; adapter->EnumOutputs(static_cast<UINT>(outputIdx), &pOutput) == S_OK; ++outputIdx)
        {
            const auto output = releasing(pOutput);

            DXGI_OUTPUT_DESC desc;
            output->GetDesc(&desc);

            const int width  = desc.DesktopCoordinates.right  - desc.DesktopCoordinates.left;
            const int height = desc.DesktopCoordinates.bottom - desc.DesktopCoordinates.top;

            // DeviceName is always ASCII (e.g. "\\.\DISPLAY1")
            const std::wstring wname{desc.DeviceName};
            const std::string  name{wname.begin(), wname.end()};

            result.push_back({name + " (" + std::to_string(width) + "x" + std::to_string(height) + ")",
                              adapterIdx, outputIdx});
        }
    }
    return result;
}

ScreenCapture::ScreenCapture(UINT adapterIndex, int outputIndex)
    : adapterIndex{adapterIndex}
    , outputIndex{outputIndex}
{
    initAdapter();
    initOutput();
    initDevice();
    initDuplicator();
}

void ScreenCapture::initAdapter()
{
    IDXGIFactory1 *pFactory = nullptr;

    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&pFactory))))
        throw std::runtime_error{"Failed to create DXGIFactory"};

    const auto factoryHandle = releasing(pFactory);

    IDXGIAdapter1 *pAdapter = nullptr;
    UINT i = 0;

    while (pFactory->EnumAdapters1(i, &pAdapter) == S_OK)
    {
        DXGI_ADAPTER_DESC desc;
        if (FAILED(pAdapter->GetDesc(&desc)))
            throw std::runtime_error{"Failed to retrieve description of adapter."};

        if (i == adapterIndex)
        {
            adapter = releasing(pAdapter);
            factory = factoryHandle;
        }
        else
        {
            releasing(pAdapter);
        }

        ++i;
    }

    if (!adapter)
        throw std::runtime_error{"Adapter not found"};
}

void ScreenCapture::initOutput()
{
    auto outputs = enumerateVideoOutputs();
    const auto idx = static_cast<size_t>(outputIndex);
    if (idx >= outputs.size())
        throw std::runtime_error{"Output not found"};

    adapterOutput = std::move(outputs[idx]);

    refreshOutputDescription();
    refreshSdrWhiteScale(true);
}

// DXGI_OUTPUT_DESC1 carries the color space the output is running in, which decides whether the
// desktop arrives as scRGB or as an sRGB encoded surface. Turning HDR on or off changes it
// without the output being re-enumerated, so it is re-read whenever duplication is set up.
// Returns true when the color space moved, which is the point at which the white level has to be
// taken again rather than waiting for the next poll.
bool ScreenCapture::refreshOutputDescription()
{
    const auto previousColorSpace = colorSpace;

    IDXGIOutput6 *pOutput6 = nullptr;
    if (SUCCEEDED(adapterOutput->QueryInterface(__uuidof(IDXGIOutput6), reinterpret_cast<void **>(&pOutput6))))
    {
        const auto output6 = releasing(pOutput6);

        DXGI_OUTPUT_DESC1 desc;
        if (SUCCEEDED(output6->GetDesc1(&desc)))
        {
            colorSpace = desc.ColorSpace;
            deviceName = desc.DeviceName;
        }
    }
    else
    {
        DXGI_OUTPUT_DESC desc;
        if (SUCCEEDED(adapterOutput->GetDesc(&desc)))
            deviceName = desc.DeviceName;
    }

    return colorSpace != previousColorSpace;
}

bool ScreenCapture::isHdrOutput() const noexcept
{
    return colorSpace != DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
}

DXGI_COLOR_SPACE_TYPE ScreenCapture::getColorSpace() const noexcept
{
    return colorSpace;
}

float ScreenCapture::getSdrWhiteScale() const noexcept
{
    return sdrWhiteScale;
}

void ScreenCapture::refreshSdrWhiteScale(bool force)
{
    if (!isHdrOutput())
    {
        sdrWhiteScale = 1.0f;
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    if (!force && now - lastWhiteScaleCheck < whiteScaleInterval)
        return;

    lastWhiteScaleCheck = now;

    if (deviceName.empty())
        return;

    // A failed query leaves the last known scale in place; falling back to 1.0 would multiply
    // every sampled color by the full SDR white level and drive the LEDs to white.
    if (const auto scale = querySdrWhiteScale(deviceName))
        sdrWhiteScale = *scale;
}

std::vector<std::shared_ptr<IDXGIOutput>> ScreenCapture::enumerateVideoOutputs()
{
    auto i = 0;
    IDXGIOutput *output = nullptr;
    std::vector<std::shared_ptr<IDXGIOutput>> outputs;

    while (adapter->EnumOutputs(i, &output) != DXGI_ERROR_NOT_FOUND)
    {
        outputs.emplace_back(releasing(output));
        ++i;
    }

    return outputs;
}

void ScreenCapture::initDevice()
{
    const static D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
        D3D_FEATURE_LEVEL_9_3,
    };

    D3D_FEATURE_LEVEL levelUsed = D3D_FEATURE_LEVEL_9_3;

    ID3D11Device *pDevice = nullptr;
    ID3D11DeviceContext *pContext = nullptr;

    const auto hr = D3D11CreateDevice(adapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   featureLevels, sizeof(featureLevels) / sizeof(D3D_FEATURE_LEVEL), D3D11_SDK_VERSION,
                                   &pDevice, &levelUsed, &pContext);
    if (FAILED(hr))
        throw std::runtime_error("Failed to create device");

    device = releasing(pDevice);
    deviceContext = releasing(pContext);
}

bool ScreenCapture::initDuplicator()
{
    IDXGIOutput5 *pOutput = nullptr;

    if (FAILED(adapterOutput->QueryInterface(__uuidof(IDXGIOutput5), reinterpret_cast<void **>(&pOutput))))
        throw std::runtime_error("Failed to query IDXGIOutput5");

    // Taken before any early return below, which is reached once per frame while duplication is
    // denied.
    auto output = releasing(pOutput);

    duplicator.reset();
    duplicatorOutput.reset();

    // Duplication is re-created when the output changes mode, so the surface format and the white
    // level are chosen from the color space the output is in now, not the one it started in. This
    // runs once per frame while duplication is refused, so the white level is only re-read out of
    // turn when the color space actually moved.
    const auto colorSpaceChanged = refreshOutputDescription();
    refreshSdrWhiteScale(colorSpaceChanged);

    IDXGIOutputDuplication *pDuplicator = nullptr;

    // On an HDR output the desktop is composed in floating point, and an unsigned normalized
    // surface can only carry it by clipping everything brighter than the scRGB reference white -
    // which, with SDR white above 80 nits, is most of the picture. Such a surface also holds
    // linear light rather than the sRGB encoding the eight and ten bit decodes assume, so it has
    // no correct reader here and is left out of the list entirely. The list for an SDR output is
    // unchanged, so that path behaves exactly as before.
    const DXGI_FORMAT hdrFormats[] = {DXGI_FORMAT_R16G16B16A16_FLOAT};
    const DXGI_FORMAT sdrFormats[] = {DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM};

    const auto *captureFormats = isHdrOutput() ? hdrFormats : sdrFormats;
    const auto formatCount = isHdrOutput() ? static_cast<UINT>(std::size(hdrFormats))
                                           : static_cast<UINT>(std::size(sdrFormats));

    const auto hr = output->DuplicateOutput1(device.get(), 0, formatCount, captureFormats, &pDuplicator);
    if (hr == E_ACCESSDENIED || hr == DXGI_ERROR_SESSION_DISCONNECTED)
        return false;

    if (FAILED(hr))
        throw std::runtime_error("Failed to duplicate output");

    duplicator = releasing(pDuplicator);
    duplicatorOutput = std::move(output);

    return true;
}

bool ScreenCapture::grabContent(bool copyWholeFrame)
{
    if (!duplicator)
    {
        if (!initDuplicator())
        {
            return static_cast<bool>(image);
        }
    }

    refreshSdrWhiteScale(false);

    DXGI_OUTDUPL_FRAME_INFO info;
    ID3D11Texture2D *frame = nullptr;
    IDXGIResource *res = nullptr;

    auto hr = duplicator->AcquireNextFrame(10, &info, &res);
    if (hr == DXGI_ERROR_ACCESS_LOST)
    {
        try
        {
            initDuplicator();
        }
        catch (const std::exception &)
        {
            duplicator.reset();
        }

        return static_cast<bool>(image);
    }

    // A timeout means no frame was handed over, so there is nothing to release.
    if (hr == DXGI_ERROR_WAIT_TIMEOUT)
        return static_cast<bool>(image);

    if (FAILED(hr))
    {
        initDuplicator();
        return false;
    }

    // The acquired resource and the texture interface each hold a reference that has to be given
    // back before the frame is released, or every captured frame leaks one.
    auto resource = releasing(res);

    hr = res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&frame));
    if (FAILED(hr))
    {
        resource.reset();
        duplicator->ReleaseFrame();
        return false;
    }

    auto frameTexture = releasing(frame);

    D3D11_TEXTURE2D_DESC texDesc;
    frame->GetDesc(&texDesc);

    D3D11_TEXTURE2D_DESC imgDesc;
    if (image)
        image->GetDesc(&imgDesc);

    const auto formatChanged = image && imgDesc.Format != texDesc.Format;

    if (!image || imgDesc.Width != texDesc.Width || imgDesc.Height != texDesc.Height || formatChanged)
    {
        ID3D11Texture2D *img = nullptr;

        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = texDesc.Width;
        desc.Height = texDesc.Height;
        desc.Format = texDesc.Format;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

        if (FAILED(device->CreateTexture2D(&desc, nullptr, &img)))
        {
            image.reset();

            frameTexture.reset();
            resource.reset();
            duplicator->ReleaseFrame();

            return false;
        }

        image = releasing(img);

        // A partial copy would leave the rest of a fresh texture undefined, and the preview reads
        // the whole frame.
        copyWholeFrame = true;
    }

    if (copyWholeFrame)
    {
        deviceContext->CopyResource(image.get(), frame);
    }
    else
    {
        // Only the sampled strips are transferred, into the place they occupy in the full frame,
        // so every reader keeps the same addressing and row pitch.
        const auto width = static_cast<int>(texDesc.Width);
        const auto height = static_cast<int>(texDesc.Height);

        for (const auto &strip : sampleStrips(width, height))
        {
            if (strip.width <= 0 || strip.height <= 0)
                continue;

            const D3D11_BOX box{
                static_cast<UINT>(strip.x),
                static_cast<UINT>(strip.y),
                0,
                static_cast<UINT>(strip.x + strip.width),
                static_cast<UINT>(strip.y + strip.height),
                1
            };

            deviceContext->CopySubresourceRegion(image.get(), 0, static_cast<UINT>(strip.x),
                                                 static_cast<UINT>(strip.y), 0, frame, 0, &box);
        }
    }

    frameTexture.reset();
    resource.reset();
    duplicator->ReleaseFrame();

    return true;
}

std::shared_ptr<ID3D11Texture2D> ScreenCapture::getScreen() const
{
    return image;
}
