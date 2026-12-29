#ifndef OPENRGB_AMBIENT_SETTINGS_H
#define OPENRGB_AMBIENT_SETTINGS_H

#include <unordered_map>
#include <unordered_set>
#include <string>
#include <vector>

#include <QColor>
#include <QObject>

#include <nlohmann/json.hpp>

#include "filesystem.h"

#include "LedRange.h"
#include "ZoneMapping.h"

class QTimer;

enum class MappingMode { Standard, Zone };

// Plugin configuration. The current set is kept in the plugin settings folder, and the same
// document is handed to OpenRGB when a profile is saved, so a profile carries a complete ambient
// setup.
class Settings final
        : public QObject
{
    Q_OBJECT

public:
    explicit Settings(const filesystem::path &configDirectory, QObject *parent = nullptr);
    ~Settings() override;

    [[nodiscard]] bool isControllerSelected(const std::string &location) const;
    void selectController(const std::string &location);
    void unselectController(const std::string &location);

    [[nodiscard]] bool isZoneEnabled(const std::string &location, const std::string &zoneName) const;
    void setZoneEnabled(const std::string &location, const std::string &zoneName, bool enabled);

    [[nodiscard]] MappingMode getMappingMode(const std::string &location) const;
    void setMappingMode(const std::string &location, MappingMode mode);

    [[nodiscard]] LedRange getTopRegion(const std::string &location) const;
    [[nodiscard]] LedRange getBottomRegion(const std::string &location) const;
    [[nodiscard]] LedRange getRightRegion(const std::string &location) const;
    [[nodiscard]] LedRange getLeftRegion(const std::string &location) const;

    void setTopRegion(const std::string &location, LedRange range);
    void setBottomRegion(const std::string &location, LedRange range);
    void setRightRegion(const std::string &location, LedRange range);
    void setLeftRegion(const std::string &location, LedRange range);

    [[nodiscard]] std::vector<ZonePart> getZoneParts(const std::string &location, const std::string &zoneName) const;
    void setZoneParts(const std::string &location, const std::string &zoneName, std::vector<ZonePart> parts);

    [[nodiscard]] int monitorAdapter() const noexcept;
    [[nodiscard]] int monitorOutput() const noexcept;
    void setMonitorAdapter(int index);
    void setMonitorOutput(int index);

    [[nodiscard]] bool compensateCoolWhite(const std::string &location) const;
    void setCoolWhiteCompensation(const std::string &location, bool value);

    [[nodiscard]] int colorTemperatureFactorIndex() const noexcept;
    void setColorTemperatureFactorIndex(int index);

    [[nodiscard]] bool smoothTransitions() const noexcept;
    void setSmoothTransitions(bool value);

    [[nodiscard]] float smoothTransitionsWeight() const noexcept;
    void setSmoothTransitionsWeight(float value);

    [[nodiscard]] bool colorCorrectionEnabled() const noexcept;
    void setColorCorrectionEnabled(bool value);

    [[nodiscard]] float saturationBoost() const noexcept;
    void setSaturationBoost(float value);

    [[nodiscard]] QColor wallColor() const noexcept;
    void setWallColor(QColor color);

    // Scales the sampled color on its way to one device. 1.0 leaves it alone; above 1.0 brightens
    // and clips, which is how screen sync apps reach full output on mid-bright content.
    static constexpr float maxBrightness = 2.0f;

    [[nodiscard]] float brightness(const std::string &location) const;
    void setBrightness(const std::string &location, float value);

    // Caps how often one device is written to, in frames per second. Capture still runs at its own
    // rate; frames beyond the cap are dropped for that device rather than queued, so the newest
    // sample is always the one that goes out.
    //
    // Network-attached fixtures accept far fewer frames per second than the link can carry, and
    // overshooting their limit costs latency instead of buying smoothness: the surplus sits in the
    // fixture's receive queue, so the light runs behind the screen by however deep that queue is.
    // A wired device has no such ceiling.
    //
    // Frames are captured at a fixed rate and nothing can be sent faster than they arrive, so the
    // capture rate is also the ceiling for a device, and a device set to it is not held back at all.
    static constexpr int captureRate   = 60;
    static constexpr int minUpdateRate = 1;
    static constexpr int maxUpdateRate = captureRate;

    // Defaults, in Hz: a fixture reached over the network is capped, a wired one takes every frame.
    static constexpr int networkUpdateRate = 30;
    static constexpr int wiredUpdateRate   = captureRate;

    [[nodiscard]] int updateRate(const std::string &location) const;
    void setUpdateRate(const std::string &location, int hz);

    // The whole configuration, as written to the settings file and stored in an OpenRGB profile.
    [[nodiscard]] nlohmann::json toJson() const;

    // Replaces the whole configuration, as when a profile is loaded. Keys that are absent fall back
    // to their defaults, so a document written by an older version still applies cleanly.
    void fromJson(const nlohmann::json &data);

    // Writes a pending change to disk instead of waiting for the write to be coalesced.
    void flush();

signals:
    void settingsChanged();

    // The whole configuration was replaced, so open widgets have to re-read every value.
    void settingsReloaded();

private:
    using RegionMap     = std::unordered_map<std::string, LedRange>;
    using ZonePartsMap  = std::unordered_map<std::string, std::vector<ZonePart>>; // key: "location|zoneName"
    using BrightnessMap = std::unordered_map<std::string, float>;
    using UpdateRateMap = std::unordered_map<std::string, int>;

    filesystem::path settingsFile;

    QTimer *saveTimer = nullptr;

    std::unordered_set<std::string> selectedControllers;
    std::unordered_set<std::string> disabledZones;         // key: "location|zoneName"
    std::unordered_set<std::string> zoneMappingLocations;  // locations using zone mapping mode
    std::unordered_set<std::string> coolWhiteLocations;    // locations with cool white compensation on

    RegionMap topRegions;
    RegionMap bottomRegions;
    RegionMap rightRegions;
    RegionMap leftRegions;

    ZonePartsMap zoneParts;

    int monitorAdapterIndex = 0;
    int monitorOutputIndex  = 0;

    int colorTemperatureIndex = 55; // 6500K

    bool smoothing = false;
    float smoothingWeight = 0.5f;

    bool  colorCorrectionEnabledValue = false;
    float saturationBoostValue        = 1.0f;
    QColor wallColorValue             = Qt::white;

    BrightnessMap brightnessLevels;
    UpdateRateMap updateRates;

    void sync();

    // Returns false when the configuration could not be put on disk.
    bool save() const;

    [[nodiscard]] bool load();

    void applyJson(const nlohmann::json &data);

    // Reads the QSettings file written by earlier versions. Returns false when there is none.
    bool importLegacySettings(const filesystem::path &legacyFile);

    [[nodiscard]] static LedRange findRange(const RegionMap &map, const std::string &location);
};

#endif //OPENRGB_AMBIENT_SETTINGS_H
