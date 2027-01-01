#include <algorithm>
#include <cmath>
#include <fstream>
#include <string_view>
#include <system_error>

#include <QSettings>
#include <QStringList>
#include <QTimer>
#include <QVariantHash>
#include <QVariantList>

#include "ColorConversion.h"

#include "Settings.h"

namespace
{
    // Stamped on every document so a later version can tell which layout it is reading. Absent and
    // unknown keys fall back to their defaults, and the one key whose meaning changed - brightness,
    // which moved from a single value to one per device - is converted on load.
    constexpr int SETTINGS_VERSION = 2;

    // Writes are coalesced, so dragging a slider does not rewrite the file once per step.
    constexpr int SAVE_DELAY_MS = 250;

    // Upper end of the saturation control.
    constexpr float MAX_SATURATION_BOOST = 3.0f;

    constexpr auto SETTINGS_FILE_NAME = "OpenRGBAmbientPlugin.json";
    constexpr auto LEGACY_FILE_NAME = "OpenRGBAmbientPlugin.ini";

    constexpr auto VERSION_KEY = "version";
    constexpr auto SELECTED_CONTROLLERS_KEY = "selected_controllers";
    constexpr auto DISABLED_ZONES_KEY = "disabled_zones";
    constexpr auto ZONE_MAPPING_LOCATIONS_KEY = "zone_mapping_locations";
    constexpr auto COOL_WHITE_LOCATIONS_KEY = "cool_white_locations";
    constexpr auto REGIONS_KEY = "regions";
    constexpr auto ZONE_MAPPINGS_KEY = "zone_mappings";
    constexpr auto MONITOR_ADAPTER_KEY = "monitor_adapter";
    constexpr auto MONITOR_OUTPUT_KEY = "monitor_output";
    constexpr auto COLOR_TEMPERATURE_KEY = "color_temperature";
    constexpr auto SMOOTHING_KEY = "smoothing";
    constexpr auto SMOOTHING_WEIGHT_KEY = "smoothing_weight";
    constexpr auto COLOR_CORRECTION_ENABLED_KEY = "color_correction_enabled";
    constexpr auto SATURATION_BOOST_KEY = "saturation_boost";
    constexpr auto WALL_COLOR_KEY = "wall_color";
    constexpr auto BRIGHTNESS_LEVELS_KEY = "brightness_levels";
    constexpr auto UPDATE_RATES_KEY = "update_rates";

    // OpenRGB builds the location of a network-attached controller from its address. Most drivers
    // prefix it, but some report a bare "<address>:<port>".
    bool isNetworkLocation(const std::string &key)
    {
        for (const auto prefix : {"ip:", "e1.31:", "dmx:"})
        {
            if (key.starts_with(prefix))
            {
                return true;
            }
        }

        const auto colon = key.find(':');
        if (colon == std::string::npos || colon == 0)
        {
            return false;
        }

        const auto host = std::string_view{key}.substr(0, colon);
        return host.find('.') != std::string_view::npos &&
               host.find_first_not_of("0123456789.") == std::string_view::npos;
    }

    // Brightness was one value for every device before it became per device.
    constexpr auto GLOBAL_BRIGHTNESS_ENABLED_KEY = "brightness_enabled";
    constexpr auto GLOBAL_BRIGHTNESS_VALUE_KEY = "brightness";

    constexpr auto TOP_KEY = "top";
    constexpr auto BOTTOM_KEY = "bottom";
    constexpr auto LEFT_KEY = "left";
    constexpr auto RIGHT_KEY = "right";

    constexpr auto PART_FROM_KEY = "from";
    constexpr auto PART_TO_KEY = "to";
    constexpr auto PART_REGION_KEY = "region";
    constexpr auto PART_REVERSED_KEY = "reversed";

    // Locations come from the controller, and the same device has been seen to report one in
    // different case across OpenRGB versions, which leaves everything configured for it stranded
    // under the old spelling. Keying on a folded copy keeps one entry per device. Only ASCII is
    // folded, so the result does not depend on the locale.
    std::string locationKey(const std::string &location)
    {
        auto key = location;

        for (auto &character : key)
        {
            if (character >= 'A' && character <= 'Z')
            {
                character = static_cast<char>(character - 'A' + 'a');
            }
        }

        return key;
    }

    std::string zoneKey(const std::string &location, const std::string &zoneName)
    {
        return locationKey(location) + "|" + locationKey(zoneName);
    }

    // A value of the wrong type falls back to the default rather than aborting the rest of the
    // document, so one bad key cannot leave half of the previous configuration in place.
    template<typename T>
    T readValue(const nlohmann::json &data, const char *key, T fallback)
    {
        if (!data.contains(key))
        {
            return fallback;
        }

        try
        {
            return data.at(key).get<T>();
        }
        catch (const nlohmann::json::exception &)
        {
            return fallback;
        }
    }

    // Sorted, so that a document only changes when a setting does.
    nlohmann::json setToJson(const std::unordered_set<std::string> &values)
    {
        std::vector sorted(std::begin(values), std::end(values));
        std::sort(std::begin(sorted), std::end(sorted));

        return sorted;
    }

    // Every set holds location keys, so entries that differ only in case collapse into one.
    void fillSet(std::unordered_set<std::string> &values, const nlohmann::json &data)
    {
        values.clear();

        if (!data.is_array())
        {
            return;
        }

        for (const auto &value : data)
        {
            if (value.is_string())
            {
                values.insert(locationKey(value.get<std::string>()));
            }
        }
    }

    nlohmann::json regionsToJson(const std::unordered_map<std::string, LedRange> &regions)
    {
        auto result = nlohmann::json::object();

        for (const auto &[location, range] : regions)
        {
            // A remapped range carries the section it is sampled into as two further entries. One
            // that is not stays the pair every version has written, and is read by every version.
            if (range.remapped)
            {
                result[location] = {range.from, range.to, range.sampledFrom, range.sampledTo};
            }
            else
            {
                result[location] = {range.from, range.to};
            }
        }

        return result;
    }

    void fillRegions(std::unordered_map<std::string, LedRange> &regions, const nlohmann::json &data)
    {
        regions.clear();

        if (!data.is_object())
        {
            return;
        }

        for (const auto &[location, value] : data.items())
        {
            if (value.is_array() && value.size() >= 2 && value[0].is_number_integer() && value[1].is_number_integer())
            {
                auto range = LedRange{value[0].get<int>(), value[1].get<int>()};

                if (value.size() >= 4 && value[2].is_number_integer() && value[3].is_number_integer())
                {
                    range.remapped = true;
                    range.sampledFrom = value[2].get<int>();
                    range.sampledTo = value[3].get<int>();
                }

                regions[locationKey(location)] = range;
            }
        }
    }

    nlohmann::json brightnessToJson(const std::unordered_map<std::string, float> &levels)
    {
        auto result = nlohmann::json::object();

        for (const auto &[location, level] : levels)
        {
            result[location] = level;
        }

        return result;
    }

    void fillBrightness(std::unordered_map<std::string, float> &levels, const nlohmann::json &data, float maximum)
    {
        levels.clear();

        if (!data.is_object())
        {
            return;
        }

        for (const auto &[location, value] : data.items())
        {
            if (value.is_number())
            {
                levels[locationKey(location)] = std::clamp(value.get<float>(), 0.0f, maximum);
            }
        }
    }

    nlohmann::json updateRatesToJson(const std::unordered_map<std::string, int> &rates)
    {
        auto result = nlohmann::json::object();

        for (const auto &[location, hz] : rates)
        {
            result[location] = hz;
        }

        return result;
    }

    void fillUpdateRates(std::unordered_map<std::string, int> &rates, const nlohmann::json &data)
    {
        rates.clear();

        if (!data.is_object())
        {
            return;
        }

        for (const auto &[location, value] : data.items())
        {
            if (!value.is_number())
            {
                continue;
            }

            // A document holding a rate this build cannot produce is brought into range rather
            // than dropped, which would silently return the device to its default.
            const auto hz = static_cast<int>(std::lround(value.get<double>()));
            rates[locationKey(location)] = std::clamp(hz, Settings::minUpdateRate, Settings::maxUpdateRate);
        }
    }

    nlohmann::json zonePartsToJson(const std::vector<ZonePart> &parts)
    {
        auto result = nlohmann::json::array();

        for (const auto &part : parts)
        {
            result.push_back({
                    {PART_FROM_KEY, part.from},
                    {PART_TO_KEY, part.to},
                    {PART_REGION_KEY, static_cast<int>(part.region)},
                    {PART_REVERSED_KEY, part.reversed},
            });
        }

        return result;
    }

    std::vector<ZonePart> zonePartsFromJson(const nlohmann::json &data)
    {
        std::vector<ZonePart> parts;

        if (!data.is_array())
        {
            return parts;
        }

        for (const auto &entry : data)
        {
            if (!entry.is_object())
            {
                continue;
            }

            ZonePart part;
            part.from = readValue(entry, PART_FROM_KEY, 0);
            part.to = readValue(entry, PART_TO_KEY, 0);
            part.region = static_cast<ScreenRegion>(readValue(entry, PART_REGION_KEY, static_cast<int>(ScreenRegion::None)));
            part.reversed = readValue(entry, PART_REVERSED_KEY, false);

            parts.push_back(part);
        }

        return parts;
    }
}

Settings::Settings(const filesystem::path &configDirectory, QObject *parent)
    : QObject{parent}
    , settingsFile{configDirectory / "plugins" / "settings" / SETTINGS_FILE_NAME}
{
    saveTimer = new QTimer{this};
    saveTimer->setSingleShot(true);
    saveTimer->setInterval(SAVE_DELAY_MS);
    connect(saveTimer, &QTimer::timeout, this, [this]
    {
        save();
    });

    if (load())
    {
        return;
    }

    // Settings used to live in a QSettings file beside the OpenRGB configuration. Take them over
    // once and move that file aside, so a later run cannot pick it up again and undo changes made
    // since the migration.
    const auto legacyFile = configDirectory / LEGACY_FILE_NAME;

    // The legacy file is only moved aside once its contents are safely on disk, or a failed write
    // would leave the configuration in neither place.
    if (importLegacySettings(legacyFile) && save())
    {
        std::error_code error;

        auto backupFile = legacyFile;
        backupFile.concat(".bak");

        // Earlier backups are kept: the file being moved aside is the only copy of a configuration
        // that can span years of tuning.
        for (auto attempt = 2; filesystem::exists(backupFile, error); ++attempt)
        {
            backupFile = legacyFile;
            backupFile.concat(".bak" + std::to_string(attempt));
        }

        filesystem::rename(legacyFile, backupFile, error);
    }
}

Settings::~Settings()
{
    flush();
}

bool Settings::isControllerSelected(const std::string &location) const {
    return selectedControllers.find(locationKey(location)) != std::end(selectedControllers);
}

bool Settings::isZoneEnabled(const std::string &location, const std::string &zoneName) const
{
    return disabledZones.find(zoneKey(location, zoneName)) == std::end(disabledZones);
}

void Settings::setZoneEnabled(const std::string &location, const std::string &zoneName, bool enabled)
{
    const auto key = zoneKey(location, zoneName);
    if (enabled)
        disabledZones.erase(key);
    else
        disabledZones.insert(key);
    sync();
}

MappingMode Settings::getMappingMode(const std::string &location) const
{
    return zoneMappingLocations.count(locationKey(location)) ? MappingMode::Zone : MappingMode::Standard;
}

void Settings::setMappingMode(const std::string &location, MappingMode mode)
{
    if (mode == MappingMode::Zone)
        zoneMappingLocations.insert(locationKey(location));
    else
        zoneMappingLocations.erase(locationKey(location));
    sync();
}

void Settings::selectController(const std::string &location) {
    selectedControllers.insert(locationKey(location));
    sync();
}

void Settings::unselectController(const std::string &location) {
    selectedControllers.erase(locationKey(location));
    sync();
}

LedRange Settings::getTopRegion(const std::string &location) const
{
    return findRange(topRegions, locationKey(location));
}

LedRange Settings::getBottomRegion(const std::string &location) const
{
    return findRange(bottomRegions, locationKey(location));
}

LedRange Settings::getRightRegion(const std::string &location) const
{
    return findRange(rightRegions, locationKey(location));
}

LedRange Settings::getLeftRegion(const std::string &location) const
{
    return findRange(leftRegions, locationKey(location));
}

void Settings::setTopRegion(const std::string &location, LedRange range)
{
    topRegions[locationKey(location)] = range;
    sync();
}

void Settings::setBottomRegion(const std::string &location, LedRange range)
{
    bottomRegions[locationKey(location)] = range;
    sync();
}

void Settings::setRightRegion(const std::string &location, LedRange range)
{
    rightRegions[locationKey(location)] = range;
    sync();
}

void Settings::setLeftRegion(const std::string &location, LedRange range)
{
    leftRegions[locationKey(location)] = range;
    sync();
}

int Settings::monitorAdapter() const noexcept
{
    return monitorAdapterIndex;
}

int Settings::monitorOutput() const noexcept
{
    return monitorOutputIndex;
}

void Settings::setMonitorAdapter(int index)
{
    monitorAdapterIndex = index;
    sync();
}

void Settings::setMonitorOutput(int index)
{
    monitorOutputIndex = index;
    sync();
}

std::vector<ZonePart> Settings::getZoneParts(const std::string &location, const std::string &zoneName) const
{
    const auto entry = zoneParts.find(zoneKey(location, zoneName));
    return (entry != std::end(zoneParts)) ? entry->second : std::vector<ZonePart>{};
}

void Settings::setZoneParts(const std::string &location, const std::string &zoneName, std::vector<ZonePart> parts)
{
    zoneParts[zoneKey(location, zoneName)] = std::move(parts);
    sync();
}

LedRange Settings::findRange(const RegionMap &map, const std::string &location)
{
    const auto entry = map.find(location);
    return (entry != std::end(map)) ? (entry->second) : (LedRange{});
}

bool Settings::compensateCoolWhite(const std::string &location) const
{
    return coolWhiteLocations.count(locationKey(location)) != 0;
}

void Settings::setCoolWhiteCompensation(const std::string &location, bool value)
{
    if (value)
        coolWhiteLocations.insert(locationKey(location));
    else
        coolWhiteLocations.erase(locationKey(location));

    sync();
}

int Settings::colorTemperatureFactorIndex() const noexcept
{
    return colorTemperatureIndex;
}

void Settings::setColorTemperatureFactorIndex(int index)
{
    colorTemperatureIndex = index;
    sync();
}

bool Settings::smoothTransitions() const noexcept
{
    return smoothing;
}

void Settings::setSmoothTransitions(bool value)
{
    smoothing = value;
    sync();
}

float Settings::smoothTransitionsWeight() const noexcept
{
    return smoothingWeight;
}

void Settings::setSmoothTransitionsWeight(float value)
{
    smoothingWeight = value;
    sync();
}

bool Settings::colorCorrectionEnabled() const noexcept
{
    return colorCorrectionEnabledValue;
}

void Settings::setColorCorrectionEnabled(bool value)
{
    colorCorrectionEnabledValue = value;
    sync();
}

float Settings::saturationBoost() const noexcept
{
    return saturationBoostValue;
}

void Settings::setSaturationBoost(float value)
{
    saturationBoostValue = value;
    sync();
}

QColor Settings::wallColor() const noexcept
{
    return wallColorValue;
}

void Settings::setWallColor(QColor color)
{
    wallColorValue = color;
    sync();
}

float Settings::brightness(const std::string &location) const
{
    const auto entry = brightnessLevels.find(locationKey(location));
    return (entry != std::end(brightnessLevels)) ? (entry->second) : (1.0f);
}

void Settings::setBrightness(const std::string &location, float value)
{
    brightnessLevels[locationKey(location)] = std::clamp(value, 0.0f, maxBrightness);
    sync();
}

int Settings::updateRate(const std::string &location) const
{
    const auto key = locationKey(location);
    const auto entry = updateRates.find(key);
    if (entry != std::end(updateRates))
    {
        return entry->second;
    }

    return isNetworkLocation(key) ? networkUpdateRate : wiredUpdateRate;
}

void Settings::setUpdateRate(const std::string &location, int hz)
{
    updateRates[locationKey(location)] = std::clamp(hz, minUpdateRate, maxUpdateRate);
    sync();
}

nlohmann::json Settings::toJson() const
{
    nlohmann::json data;

    data[VERSION_KEY] = SETTINGS_VERSION;
    data[SELECTED_CONTROLLERS_KEY] = setToJson(selectedControllers);
    data[DISABLED_ZONES_KEY] = setToJson(disabledZones);
    data[ZONE_MAPPING_LOCATIONS_KEY] = setToJson(zoneMappingLocations);
    data[COOL_WHITE_LOCATIONS_KEY] = setToJson(coolWhiteLocations);

    data[REGIONS_KEY][TOP_KEY] = regionsToJson(topRegions);
    data[REGIONS_KEY][BOTTOM_KEY] = regionsToJson(bottomRegions);
    data[REGIONS_KEY][LEFT_KEY] = regionsToJson(leftRegions);
    data[REGIONS_KEY][RIGHT_KEY] = regionsToJson(rightRegions);

    auto mappings = nlohmann::json::object();

    for (const auto &[key, parts] : zoneParts)
    {
        mappings[key] = zonePartsToJson(parts);
    }

    data[ZONE_MAPPINGS_KEY] = std::move(mappings);

    data[MONITOR_ADAPTER_KEY] = monitorAdapterIndex;
    data[MONITOR_OUTPUT_KEY] = monitorOutputIndex;
    data[COLOR_TEMPERATURE_KEY] = colorTemperatureIndex;
    data[SMOOTHING_KEY] = smoothing;
    data[SMOOTHING_WEIGHT_KEY] = smoothingWeight;
    data[COLOR_CORRECTION_ENABLED_KEY] = colorCorrectionEnabledValue;
    data[SATURATION_BOOST_KEY] = saturationBoostValue;
    data[WALL_COLOR_KEY] = static_cast<unsigned>(wallColorValue.rgb());
    data[BRIGHTNESS_LEVELS_KEY] = brightnessToJson(brightnessLevels);
    data[UPDATE_RATES_KEY] = updateRatesToJson(updateRates);

    return data;
}

void Settings::fromJson(const nlohmann::json &data)
{
    applyJson(data);

    emit settingsReloaded();

    sync();
}

// A document can come from a profile written by another machine or by hand, so a value of the wrong
// type has to leave the plugin running rather than propagate out of the profile load.
void Settings::applyJson(const nlohmann::json &data)
{
    if (!data.is_object())
    {
        return;
    }

    try
    {
        fillSet(selectedControllers, data.value(SELECTED_CONTROLLERS_KEY, nlohmann::json::array()));
        fillSet(disabledZones, data.value(DISABLED_ZONES_KEY, nlohmann::json::array()));
        fillSet(zoneMappingLocations, data.value(ZONE_MAPPING_LOCATIONS_KEY, nlohmann::json::array()));
        fillSet(coolWhiteLocations, data.value(COOL_WHITE_LOCATIONS_KEY, nlohmann::json::array()));

        const auto regions = data.value(REGIONS_KEY, nlohmann::json::object());
        const auto regionsObject = regions.is_object() ? regions : nlohmann::json::object();

        fillRegions(topRegions, regionsObject.value(TOP_KEY, nlohmann::json::object()));
        fillRegions(bottomRegions, regionsObject.value(BOTTOM_KEY, nlohmann::json::object()));
        fillRegions(leftRegions, regionsObject.value(LEFT_KEY, nlohmann::json::object()));
        fillRegions(rightRegions, regionsObject.value(RIGHT_KEY, nlohmann::json::object()));

        zoneParts.clear();

        const auto mappings = data.value(ZONE_MAPPINGS_KEY, nlohmann::json::object());

        if (mappings.is_object())
        {
            for (const auto &[key, parts] : mappings.items())
            {
                zoneParts[locationKey(key)] = zonePartsFromJson(parts);
            }
        }

        monitorAdapterIndex = readValue(data, MONITOR_ADAPTER_KEY, 0);
        monitorOutputIndex = readValue(data, MONITOR_OUTPUT_KEY, 0);

        colorTemperatureIndex = std::clamp(
                readValue(data, COLOR_TEMPERATURE_KEY, 55),
                0,
                static_cast<int>(std::extent_v<decltype(colorTemperatureFactors)>) - 1
        );

        // Every value the capture thread uses as a factor is held to the range the controls offer:
        // a document can be written by hand or by another machine.
        smoothing = readValue(data, SMOOTHING_KEY, false);
        smoothingWeight = std::clamp(readValue(data, SMOOTHING_WEIGHT_KEY, 0.5f), 0.0f, 1.0f);

        const auto defaultWallColor = static_cast<unsigned>(QColor{Qt::white}.rgb());

        colorCorrectionEnabledValue = readValue(data, COLOR_CORRECTION_ENABLED_KEY, false);
        saturationBoostValue = std::clamp(readValue(data, SATURATION_BOOST_KEY, 1.0f), 0.0f, MAX_SATURATION_BOOST);
        wallColorValue = QColor::fromRgb(readValue(data, WALL_COLOR_KEY, defaultWallColor));

        fillBrightness(brightnessLevels, data.value(BRIGHTNESS_LEVELS_KEY, nlohmann::json::object()), maxBrightness);
        fillUpdateRates(updateRates, data.value(UPDATE_RATES_KEY, nlohmann::json::object()));

        // A document from before the setting moved onto each device carries a single level, which
        // only applied when its own switch was on. Every device in use at the time gets that level.
        if (!data.contains(BRIGHTNESS_LEVELS_KEY) && readValue(data, GLOBAL_BRIGHTNESS_ENABLED_KEY, false))
        {
            const auto level = std::clamp(readValue(data, GLOBAL_BRIGHTNESS_VALUE_KEY, 1.0f), 0.0f, maxBrightness);

            for (const auto &location : selectedControllers)
            {
                brightnessLevels[location] = level;
            }
        }
    }
    catch (const nlohmann::json::exception &)
    {
    }
}

void Settings::sync()
{
    saveTimer->start();

    emit settingsChanged();
}

void Settings::flush()
{
    if (!saveTimer->isActive())
    {
        return;
    }

    saveTimer->stop();
    save();
}

// Serializing can fail on a string that is not valid UTF-8, and a device location is whatever the
// controller reported, so a failure here must not escape: it reaches a QTimer slot and the
// destructor.
bool Settings::save() const
{
    std::error_code error;
    filesystem::create_directories(settingsFile.parent_path(), error);

    auto temporaryFile = settingsFile;
    temporaryFile.concat(".tmp");

    try
    {
        std::ofstream file{temporaryFile, std::ios::out | std::ios::binary | std::ios::trunc};

        if (!file)
        {
            return false;
        }

        file << toJson().dump(4);
        file.close();

        if (!file)
        {
            return false;
        }
    }
    catch (const std::exception &)
    {
        filesystem::remove(temporaryFile, error);
        return false;
    }

    // Swapping the finished file into place keeps a complete configuration on disk even when the
    // write stops partway.
    filesystem::rename(temporaryFile, settingsFile, error);

    if (error)
    {
        filesystem::remove(temporaryFile, error);
        return false;
    }

    return true;
}

bool Settings::load()
{
    nlohmann::json data;

    // The stream is closed before anything below can write the file: replacing a file that is
    // still open for reading fails on Windows.
    {
        std::ifstream file{settingsFile};

        if (!file)
        {
            return false;
        }

        try
        {
            file >> data;
        }
        catch (const std::exception &)
        {
            return false;
        }
    }

    // A document that is not an object carries nothing to apply. Reporting it as read would also
    // count as migrated and leave a legacy file sitting unread next to it.
    if (!data.is_object())
    {
        return false;
    }

    applyJson(data);

    // A document holding anything the current layout no longer writes - keys that needed folding,
    // or a shape from an earlier version - is put back in canonical form, so what was just
    // collapsed does not stay in the file.
    if (toJson() != data)
    {
        save();
    }

    return true;
}

bool Settings::importLegacySettings(const filesystem::path &legacyFile)
{
    std::error_code error;

    if (!filesystem::exists(legacyFile, error))
    {
        return false;
    }

    static const QString LEGACY_SELECTED_CONTROLLERS_KEY = "SelectedControllers";
    static const QString LEGACY_CONTROLLER_REGIONS_KEY = "ControllerRegions";
    static const QString LEGACY_COOL_WHITE_COMPENSATION_KEY = "CoolWhiteCompensation";
    static const QString LEGACY_COOL_WHITE_LOCATIONS_KEY = "CoolWhiteCompensationLocations";
    static const QString LEGACY_COLOR_TEMPERATURE_KEY = "ColorTemperature";
    static const QString LEGACY_SMOOTHING_KEY = "Smoothing";
    static const QString LEGACY_SMOOTHING_WEIGHT_KEY = "SmoothingWeight";
    static const QString LEGACY_ZONE_MAPPINGS_KEY = "ZoneMappings";
    static const QString LEGACY_DISABLED_ZONES_KEY = "DisabledZones";
    static const QString LEGACY_ZONE_MAPPING_LOCATIONS_KEY = "ZoneMappingLocations";
    static const QString LEGACY_MONITOR_ADAPTER_KEY = "MonitorAdapter";
    static const QString LEGACY_MONITOR_OUTPUT_KEY = "MonitorOutput";
    static const QString LEGACY_COLOR_CORRECTION_ENABLED_KEY = "ColorCorrectionEnabled";
    static const QString LEGACY_SATURATION_BOOST_KEY = "SaturationBoost";
    static const QString LEGACY_WALL_COLOR_KEY = "WallColor";
    static const QString LEGACY_BRIGHTNESS_ENABLED_KEY = "BrightnessEnabled";
    static const QString LEGACY_BRIGHTNESS_VALUE_KEY = "BrightnessValue";

    static const QString LEGACY_TOP_SUFFIX = "_Top";
    static const QString LEGACY_BOTTOM_SUFFIX = "_Bottom";
    static const QString LEGACY_LEFT_SUFFIX = "_Left";
    static const QString LEGACY_RIGHT_SUFFIX = "_Right";

    const auto fillLegacyRegions = [](RegionMap &map, const QVariantHash &data)
    {
        QHashIterator i{data};

        while (i.hasNext())
        {
            i.next();

            const auto list = i.value().toList();

            if (list.size() < 2)
            {
                continue;
            }

            map[locationKey(i.key().toStdString())] = LedRange{list[0].toInt(), list[1].toInt()};
        }
    };

    QSettings legacy{QString::fromStdString(legacyFile.string()), QSettings::IniFormat};

    const auto selectedList = legacy.value(LEGACY_SELECTED_CONTROLLERS_KEY).toStringList();

    for (const auto &selected : selectedList)
    {
        selectedControllers.insert(locationKey(selected.toStdString()));
    }

    fillLegacyRegions(topRegions, legacy.value(LEGACY_CONTROLLER_REGIONS_KEY + LEGACY_TOP_SUFFIX).toHash());
    fillLegacyRegions(bottomRegions, legacy.value(LEGACY_CONTROLLER_REGIONS_KEY + LEGACY_BOTTOM_SUFFIX).toHash());
    fillLegacyRegions(leftRegions, legacy.value(LEGACY_CONTROLLER_REGIONS_KEY + LEGACY_LEFT_SUFFIX).toHash());
    fillLegacyRegions(rightRegions, legacy.value(LEGACY_CONTROLLER_REGIONS_KEY + LEGACY_RIGHT_SUFFIX).toHash());

    const auto zoneMappingData = legacy.value(LEGACY_ZONE_MAPPINGS_KEY).toHash();
    QHashIterator zoneMappingIterator{zoneMappingData};

    while (zoneMappingIterator.hasNext())
    {
        zoneMappingIterator.next();

        std::vector<ZonePart> parts;

        for (const auto &item : zoneMappingIterator.value().toList())
        {
            const auto entry = item.toList();

            if (entry.size() < 4)
            {
                continue;
            }

            ZonePart part;
            part.from = entry[0].toInt();
            part.to = entry[1].toInt();
            part.region = static_cast<ScreenRegion>(entry[2].toInt());
            part.reversed = entry[3].toBool();

            parts.push_back(part);
        }

        zoneParts[locationKey(zoneMappingIterator.key().toStdString())] = std::move(parts);
    }

    const auto disabledList = legacy.value(LEGACY_DISABLED_ZONES_KEY).toStringList();

    for (const auto &key : disabledList)
    {
        disabledZones.insert(locationKey(key.toStdString()));
    }

    const auto zoneModeList = legacy.value(LEGACY_ZONE_MAPPING_LOCATIONS_KEY).toStringList();

    for (const auto &location : zoneModeList)
    {
        zoneMappingLocations.insert(locationKey(location.toStdString()));
    }

    const auto coolWhiteList = legacy.value(LEGACY_COOL_WHITE_LOCATIONS_KEY).toStringList();

    for (const auto &location : coolWhiteList)
    {
        coolWhiteLocations.insert(locationKey(location.toStdString()));
    }

    // Cool white compensation was one global flag before it became a per controller list. The flag
    // defaulted to on and was only written once it had been toggled, so a file that carries neither
    // the flag nor the list was running with compensation on and has to keep it. Every location
    // carrying configuration gets an entry, not just the selected ones: an unselected controller
    // keeps its regions and must look the same when it is selected again.
    const auto hasLegacyFlag = legacy.contains(LEGACY_COOL_WHITE_COMPENSATION_KEY);

    if ((hasLegacyFlag || !legacy.contains(LEGACY_COOL_WHITE_LOCATIONS_KEY)) &&
        (!hasLegacyFlag || legacy.value(LEGACY_COOL_WHITE_COMPENSATION_KEY).toBool()))
    {
        coolWhiteLocations.insert(std::begin(selectedControllers), std::end(selectedControllers));
        coolWhiteLocations.insert(std::begin(zoneMappingLocations), std::end(zoneMappingLocations));

        for (const auto map : {&topRegions, &bottomRegions, &leftRegions, &rightRegions})
        {
            for (const auto &region : *map)
            {
                coolWhiteLocations.insert(region.first);
            }
        }
    }

    colorTemperatureIndex = std::clamp(
            legacy.value(LEGACY_COLOR_TEMPERATURE_KEY, colorTemperatureIndex).toInt(),
            0,
            static_cast<int>(std::extent_v<decltype(colorTemperatureFactors)>) - 1
    );

    smoothing = legacy.value(LEGACY_SMOOTHING_KEY, false).toBool();
    smoothingWeight = std::clamp(legacy.value(LEGACY_SMOOTHING_WEIGHT_KEY, 0.5).toFloat(), 0.0f, 1.0f);

    monitorAdapterIndex = legacy.value(LEGACY_MONITOR_ADAPTER_KEY, 0).toInt();
    monitorOutputIndex = legacy.value(LEGACY_MONITOR_OUTPUT_KEY, 0).toInt();

    colorCorrectionEnabledValue = legacy.value(LEGACY_COLOR_CORRECTION_ENABLED_KEY, false).toBool();
    saturationBoostValue = std::clamp(legacy.value(LEGACY_SATURATION_BOOST_KEY, 1.0f).toFloat(), 0.0f, MAX_SATURATION_BOOST);
    wallColorValue = QColor::fromRgb(legacy.value(LEGACY_WALL_COLOR_KEY, QColor{Qt::white}.rgb()).toUInt());

    if (legacy.value(LEGACY_BRIGHTNESS_ENABLED_KEY, false).toBool())
    {
        const auto level = std::clamp(legacy.value(LEGACY_BRIGHTNESS_VALUE_KEY, 1.0f).toFloat(), 0.0f, maxBrightness);

        for (const auto &location : selectedControllers)
        {
            brightnessLevels[location] = level;
        }
    }

    return true;
}
