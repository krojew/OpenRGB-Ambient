#ifndef OPENRGB_AMBIENT_SCREENCAPTURE_H
#define OPENRGB_AMBIENT_SCREENCAPTURE_H

#include <chrono>
#include <vector>
#include <memory>
#include <string>

#include <windows.h>
#include <dxgi1_6.h>
#include <d3d11.h>
#include <dxgi.h>

class ScreenCapture final
{
public:
    struct MonitorInfo
    {
        std::string displayName; // e.g. "\\.\DISPLAY1 (1920x1080)"
        UINT        adapterIndex;
        int         outputIndex;
    };

    static std::vector<MonitorInfo> enumerateMonitors();

    explicit ScreenCapture(UINT adapterIndex = 0, int outputIndex = 0);

    // Only the strips in SampleGeometry.h are brought across to the CPU, which is what the
    // processors read. copyWholeFrame additionally fills the middle of the frame, for the preview.
    bool grabContent(bool copyWholeFrame = false);

    [[nodiscard]] std::shared_ptr<ID3D11Texture2D> getScreen() const;

    [[nodiscard]] DXGI_COLOR_SPACE_TYPE getColorSpace() const noexcept;

    // SDR white as a multiple of the 80 nit scRGB reference white, tracking the Windows
    // "SDR content brightness" slider. 1.0 on an SDR output.
    [[nodiscard]] float getSdrWhiteScale() const noexcept;

private:
    UINT adapterIndex;
    int  outputIndex;

    std::shared_ptr<IDXGIFactory1> factory;
    std::shared_ptr<IDXGIAdapter1> adapter;
    std::shared_ptr<IDXGIOutput> adapterOutput;
    std::shared_ptr<ID3D11Device> device;
    std::shared_ptr<ID3D11DeviceContext> deviceContext;
    std::shared_ptr<IDXGIOutputDuplication> duplicator;
    std::shared_ptr<IDXGIOutput5> duplicatorOutput;
    std::shared_ptr<ID3D11Texture2D> image;

    std::wstring deviceName;
    DXGI_COLOR_SPACE_TYPE colorSpace = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    float sdrWhiteScale = 1.0f;
    std::chrono::steady_clock::time_point lastWhiteScaleCheck;

    void initAdapter();
    void initOutput();
    bool refreshOutputDescription();
    void initDevice();
    bool initDuplicator();

    [[nodiscard]] bool isHdrOutput() const noexcept;
    void refreshSdrWhiteScale(bool force);

    std::vector<std::shared_ptr<IDXGIOutput>> enumerateVideoOutputs();
};

#endif //OPENRGB_AMBIENT_SCREENCAPTURE_H
