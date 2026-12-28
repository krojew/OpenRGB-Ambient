#ifndef OPENRGB_AMBIENT_SETTINGS_H
#define OPENRGB_AMBIENT_SETTINGS_H

#include <unordered_map>
#include <unordered_set>
#include <string>
#include <vector>

#include <QColor>
#include <QSettings>
#include <QObject>

#include "LedRange.h"
#include "ZoneMapping.h"

class ResourceManager;
class QString;

enum class MappingMode { Standard, Zone };

class Settings final
        : public QObject
{
    Q_OBJECT

public:
    explicit Settings(const QString &file, QObject *parent = nullptr);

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

    [[nodiscard]] bool brightnessEnabled() const noexcept;
    void setBrightnessEnabled(bool value);

    [[nodiscard]] float brightness() const noexcept;
    void setBrightness(float value);

signals:
    void settingsChanged();

private:
    static QString SELECTED_CONTROLLERS_KEY;
    static QString CONTROLLER_REGIONS_KEY;
    static QString COOL_WHITE_COMPENSATION_KEY;
    static QString COOL_WHITE_LOCATIONS_KEY;
    static QString COLOR_TEMPERATURE_KEY;
    static QString SMOOTHING_KEY;
    static QString SMOOTHING_WEIGHT_KEY;

    static QString TOP_SUFFIX;
    static QString BOTTOM_SUFFIX;
    static QString LEFT_SUFFIX;
    static QString RIGHT_SUFFIX;

    static QString ZONE_MAPPINGS_KEY;
    static QString DISABLED_ZONES_KEY;
    static QString ZONE_MAPPING_LOCATIONS_KEY;
    static QString MONITOR_ADAPTER_KEY;
    static QString MONITOR_OUTPUT_KEY;
    static QString COLOR_CORRECTION_ENABLED_KEY;
    static QString SATURATION_BOOST_KEY;
    static QString WALL_COLOR_KEY;
    static QString BRIGHTNESS_ENABLED_KEY;
    static QString BRIGHTNESS_VALUE_KEY;

    using RegionMap     = std::unordered_map<std::string, LedRange>;
    using ZonePartsMap  = std::unordered_map<std::string, std::vector<ZonePart>>; // key: "location|zoneName"

    QSettings settings;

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

    bool  brightnessEnabledValue = false;
    float brightnessValue        = 1.0f;

    void syncSelectedControllers();
    void syncDisabledZones();
    void syncMappingModes();
    void syncRegions(const RegionMap &map, const QString &key);
    void syncZoneMappings();
    void syncCoolWhiteLocations();
    void migrateCoolWhiteCompensation();

    static void fillRegions(RegionMap &map, const QVariantHash &data);
    [[nodiscard]] static LedRange findRange(const RegionMap &map, const std::string &location);
    static void fillZoneParts(ZonePartsMap &map, const QVariantHash &data);
};

#endif //OPENRGB_AMBIENT_SETTINGS_H
