#include <algorithm>
#include <cmath>

#include <QFormLayout>
#include <QComboBox>
#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QRadioButton>
#include <QSlider>
#include <QSpinBox>
#include <QPushButton>

#include <ResourceManager.h>

#include "RegionWidget.h"
#include "Settings.h"
#include "ZoneMapping.h"

#include "RegionsWidget.h"

#include <OpenRGBPluginInterface.h>

RegionsWidget::RegionsWidget(OpenRGBPluginAPIInterface *pluginInterface, Settings &settings, QWidget *parent)
    : QWidget{parent}
    , pluginInterface{pluginInterface}
    , settings{settings}
{
    const auto mainLayout = new QVBoxLayout{this};
    mainLayout->setContentsMargins(0, 0, 0, 0);

    // Mapping mode selector
    const auto radioLayout = new QHBoxLayout{};
    standardRadio = new QRadioButton{"Standard mapping"};
    zoneRadio     = new QRadioButton{"Zone mapping"};
    standardRadio->setChecked(true);
    radioLayout->addWidget(standardRadio);
    radioLayout->addWidget(zoneRadio);
    radioLayout->addStretch();
    mainLayout->addLayout(radioLayout);

    coolWhiteCheck = new QCheckBox{"Cool white LED compensation"};
    coolWhiteCheck->setToolTip("Scales blue down for devices whose LEDs render white with a blue cast.");
    coolWhiteCheck->setEnabled(false);
    connect(coolWhiteCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!currentLocation.empty())
            this->settings.setCoolWhiteCompensation(currentLocation, checked);
    });
    mainLayout->addWidget(coolWhiteCheck);

    // Brightness row, in percent of the sampled color
    const auto brightnessLayout = new QHBoxLayout{};

    brightnessLabel = new QLabel{"Brightness"};
    brightnessLabel->setEnabled(false);
    brightnessLayout->addWidget(brightnessLabel);

    brightnessValue = new QLabel{};
    brightnessValue->setMinimumWidth(45);
    brightnessLayout->addWidget(brightnessValue);

    brightnessSlider = new QSlider{Qt::Horizontal};
    brightnessSlider->setRange(0, static_cast<int>(Settings::maxBrightness * 100.0f));
    brightnessSlider->setValue(100);
    brightnessSlider->setEnabled(false);
    brightnessSlider->setToolTip("Scales the sampled color before it reaches this device. "
                                 "Above 100% the color is brightened and clipped at full scale.");
    connect(brightnessSlider, &QSlider::valueChanged, this, [this](int value) {
        brightnessValue->setText(QString("%1%").arg(value));

        if (!currentLocation.empty())
            this->settings.setBrightness(currentLocation, static_cast<float>(value) / 100.0f);
    });
    brightnessLayout->addWidget(brightnessSlider);

    brightnessValue->setText("100%");

    mainLayout->addLayout(brightnessLayout);

    // Update rate row, capping how often this device is written to
    const auto updateRateLayout = new QHBoxLayout{};

    updateRateLabel = new QLabel{"Max update rate"};
    updateRateLabel->setEnabled(false);
    updateRateLayout->addWidget(updateRateLabel);

    updateRateSpin = new QSpinBox{};
    updateRateSpin->setRange(Settings::minUpdateRate, Settings::maxUpdateRate);
    updateRateSpin->setSuffix(" FPS");
    updateRateSpin->setEnabled(false);
    updateRateSpin->setToolTip("Caps how many frames per second are sent to this device. "
                               "Network fixtures accept a limited rate, and sending faster makes "
                               "them fall behind the screen instead of looking smoother. "
                               "At the top of the range every captured frame is sent.");
    connect(updateRateSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) {
        if (!currentLocation.empty())
            this->settings.setUpdateRate(currentLocation, value);
    });
    updateRateLayout->addWidget(updateRateSpin);
    updateRateLayout->addStretch();

    mainLayout->addLayout(updateRateLayout);

    // Standard mapping container
    standardContainer = new QWidget{};
    const auto standardLayout = new QFormLayout{standardContainer};

    top = new RegionWidget{};
    connect(top, &RegionWidget::regionChanged, this, [this](const LedRange &range) {
        if (!currentLocation.empty())
        {
            this->settings.setTopRegion(currentLocation, range);
            if (!preview)
                showCurrentLeds(range);
        }
    });
    connect(top, &RegionWidget::adjustmentFinished, this, [this]() {
        if (!preview)
            clearCurrentLeds();
    });
    standardLayout->addRow("Top", top);

    bottom = new RegionWidget{};
    connect(bottom, &RegionWidget::regionChanged, this, [this](const LedRange &range) {
        if (!currentLocation.empty())
        {
            this->settings.setBottomRegion(currentLocation, range);
            if (!preview)
                showCurrentLeds(range);
        }
    });
    connect(bottom, &RegionWidget::adjustmentFinished, this, [this]() {
        if (!preview)
            clearCurrentLeds();
    });
    standardLayout->addRow("Bottom", bottom);

    right = new RegionWidget{};
    connect(right, &RegionWidget::regionChanged, this, [this](const LedRange &range) {
        if (!currentLocation.empty())
        {
            this->settings.setRightRegion(currentLocation, range);
            if (!preview)
                showCurrentLeds(range);
        }
    });
    connect(right, &RegionWidget::adjustmentFinished, this, [this]() {
        if (!preview)
            clearCurrentLeds();
    });
    standardLayout->addRow("Right", right);

    left = new RegionWidget{};
    connect(left, &RegionWidget::regionChanged, this, [this](const LedRange &range) {
        if (!currentLocation.empty())
        {
            this->settings.setLeftRegion(currentLocation, range);
            if (!preview)
                showCurrentLeds(range);
        }
    });
    connect(left, &RegionWidget::adjustmentFinished, this, [this]() {
        if (!preview)
            clearCurrentLeds();
    });
    standardLayout->addRow("Left", left);

    mainLayout->addWidget(standardContainer);

    // Zone mapping container
    zoneContainer = new QWidget{};
    const auto zoneLayout = new QVBoxLayout{zoneContainer};
    zoneLayout->setContentsMargins(0, 0, 0, 0);

    zonesContainer = new QWidget{};
    zonesLayout = new QFormLayout{zonesContainer};
    zonesLayout->setContentsMargins(0, 0, 0, 0);
    zoneLayout->addWidget(zonesContainer);

    zoneContainer->setVisible(false);
    mainLayout->addWidget(zoneContainer);

    // Toggle visibility and persist mode on radio button change
    connect(standardRadio, &QRadioButton::toggled, this, [this](bool checked) {
        standardContainer->setVisible(checked);
        zoneContainer->setVisible(!checked);
        if (!currentLocation.empty())
            this->settings.setMappingMode(currentLocation, checked ? MappingMode::Standard : MappingMode::Zone);
    });
}

void RegionsWidget::selectController(const QString &location)
{
    currentLocation = location.toStdString();

    const auto &controllers = pluginInterface->GetRGBControllers();
    const auto controller = std::ranges::find_if(controllers, [&](auto c) {
        return c->GetLocation() == currentLocation;
    });

    // Restore this controller's settings without triggering a settings write
    {
        const QSignalBlocker b3{coolWhiteCheck};
        coolWhiteCheck->setEnabled(!currentLocation.empty());
        coolWhiteCheck->setChecked(settings.compensateCoolWhite(currentLocation));
    }

    {
        const QSignalBlocker b4{brightnessSlider};
        const auto percent = static_cast<int>(std::lround(settings.brightness(currentLocation) * 100.0f));

        brightnessSlider->setEnabled(!currentLocation.empty());
        brightnessSlider->setValue(percent);
        brightnessLabel->setEnabled(!currentLocation.empty());
        brightnessValue->setEnabled(!currentLocation.empty());
        brightnessValue->setText(QString("%1%").arg(percent));
    }

    {
        const QSignalBlocker b5{updateRateSpin};

        updateRateSpin->setEnabled(!currentLocation.empty());
        updateRateSpin->setValue(settings.updateRate(currentLocation));
        updateRateLabel->setEnabled(!currentLocation.empty());
    }

    {
        const QSignalBlocker b1{standardRadio};
        const QSignalBlocker b2{zoneRadio};
        const bool isZone = settings.getMappingMode(currentLocation) == MappingMode::Zone;
        zoneRadio->setChecked(isZone);
        standardRadio->setChecked(!isZone);
        standardContainer->setVisible(!isZone);
        zoneContainer->setVisible(isZone);
    }

    if (controller == std::end(controllers))
    {
        top->setConfiguration(0, {});
        bottom->setConfiguration(0, {});
        right->setConfiguration(0, {});
        left->setConfiguration(0, {});

        rebuildZoneRows();
        return;
    }

    const auto topRange = settings.getTopRegion(currentLocation);
    const auto bottomRange = settings.getBottomRegion(currentLocation);
    const auto rightRange = settings.getRightRegion(currentLocation);
    const auto leftRange = settings.getLeftRegion(currentLocation);

    const auto max = static_cast<int>((*controller)->GetLEDCount()) + 1;

    top->setConfiguration(max, topRange);
    bottom->setConfiguration(max, bottomRange);
    right->setConfiguration(max, rightRange);
    left->setConfiguration(max, leftRange);

    rebuildZoneRows();
}

void RegionsWidget::showCurrentLeds(const LedRange &range)
{
    const auto &controllers = pluginInterface->GetRGBControllers();
    const auto controller = std::ranges::find_if(controllers, [&](auto controller) {
        return controller->GetLocation() == currentLocation;
    });

    if (controller == std::end(controllers))
        return;

    const auto len = static_cast<int>((*controller)->GetLEDCount());
    const auto span = range.clampedTo(len).sampledSpan();

    for (auto i = 0; i < len; ++i)
        (*controller)->SetColor(i, 0);

    // The section the screen is sampled into is lit fully and the LEDs that repeat its end colors
    // are dimmed, so a remapped range can be told apart from a plain one on the strip itself.
    const auto sampledStart = span.start + span.lead;
    const auto sampledEnd   = sampledStart + span.length;

    for (auto i = span.start; i < sampledStart; ++i)
        (*controller)->SetColor(i, ToRGBColor(40, 40, 40));

    for (auto i = sampledStart; i < sampledEnd; ++i)
        (*controller)->SetColor(i, ToRGBColor(255, 255, 255));

    for (auto i = sampledEnd; i < sampledEnd + span.trail; ++i)
        (*controller)->SetColor(i, ToRGBColor(40, 40, 40));

    (*controller)->UpdateLEDs();
}

void RegionsWidget::clearCurrentLeds()
{
    const auto &controllers = pluginInterface->GetRGBControllers();
    const auto controller = std::ranges::find_if(controllers, [&](auto controller) {
        return controller->GetLocation() == currentLocation;
    });

    if (controller == std::end(controllers))
        return;

    (*controller)->SetAllColors(0);
    (*controller)->UpdateLEDs();
}

void RegionsWidget::setPreview(bool enabled)
{
    preview = enabled;
}

void RegionsWidget::rebuildZoneRows()
{
    while (zonesLayout->rowCount() > 0)
        zonesLayout->removeRow(0);

    if (currentLocation.empty())
        return;

    const auto &controllers = pluginInterface->GetRGBControllers();
    const auto controllerIt = std::ranges::find_if(controllers, [&](auto c) {
        return c->GetLocation() == currentLocation;
    });

    if (controllerIt == std::end(controllers))
        return;

    static const QStringList regionNames = {"None", "Top", "Bottom", "Left", "Right"};

    const auto loc = currentLocation;

    const auto zoneCount = (*controllerIt)->GetZoneCount();
    for (auto i = 0u; i < zoneCount; ++i)
    {
        const auto zone = (*controllerIt)->GetZone(i);

        const auto zoneName  = zone.name;
        const auto maxLeds   = static_cast<int>(zone.leds_count);
        const auto segsCopy  = zone.segments;

        // --- Zone header row ---
        const auto zoneEnabled = settings.isZoneEnabled(loc, zoneName);

        const auto headerWidget = new QWidget{};
        const auto headerLayout = new QHBoxLayout{headerWidget};
        headerLayout->setContentsMargins(0, 0, 0, 0);

        const auto enabledCheck = new QCheckBox{};
        enabledCheck->setChecked(zoneEnabled);
        headerLayout->addWidget(enabledCheck);

        // Controls after the checkbox — grayed out when zone is disabled
        const auto zoneControlsWidget = new QWidget{};
        const auto zoneControlsLayout = new QHBoxLayout{zoneControlsWidget};
        zoneControlsLayout->setContentsMargins(0, 0, 0, 0);
        zoneControlsLayout->addWidget(new QLabel{QString("<b>%1</b>").arg(QString::fromStdString(zoneName))});

        if (!segsCopy.empty())
        {
            const auto loadBtn = new QPushButton{"Load segments"};
            connect(loadBtn, &QPushButton::clicked, this, [=]() {
                std::vector<ZonePart> parts;
                for (const auto &seg : segsCopy)
                    parts.push_back({static_cast<int>(seg.start_idx),
                                     static_cast<int>(seg.start_idx + seg.leds_count),
                                     ScreenRegion::None, false});
                this->settings.setZoneParts(loc, zoneName, parts);
                QMetaObject::invokeMethod(this, &RegionsWidget::rebuildZoneRows, Qt::QueuedConnection);
            });
            zoneControlsLayout->addWidget(loadBtn);
        }

        const auto addBtn = new QPushButton{"+"};
        addBtn->setMaximumWidth(28);
        connect(addBtn, &QPushButton::clicked, this, [=]() {
            auto parts = this->settings.getZoneParts(loc, zoneName);
            parts.push_back({0, maxLeds, ScreenRegion::None, false});
            this->settings.setZoneParts(loc, zoneName, parts);
            QMetaObject::invokeMethod(this, &RegionsWidget::rebuildZoneRows, Qt::QueuedConnection);
        });
        zoneControlsLayout->addWidget(addBtn);
        zoneControlsLayout->addStretch();

        zoneControlsWidget->setEnabled(zoneEnabled);
        headerLayout->addWidget(zoneControlsWidget);

        zonesLayout->addRow(headerWidget);

        // --- Part rows container — grayed out when zone is disabled ---
        const auto partsContainer = new QWidget{};
        const auto partsLayout    = new QVBoxLayout{partsContainer};
        partsLayout->setContentsMargins(0, 0, 0, 0);
        partsContainer->setEnabled(zoneEnabled);

        connect(enabledCheck, &QCheckBox::toggled, this, [=](bool checked) {
            this->settings.setZoneEnabled(loc, zoneName, checked);
            zoneControlsWidget->setEnabled(checked);
            partsContainer->setEnabled(checked);
        });

        // --- One row per part ---
        const auto parts = settings.getZoneParts(loc, zoneName);
        for (int partIdx = 0; partIdx < static_cast<int>(parts.size()); ++partIdx)
        {
            const auto &part = parts[partIdx];

            const auto fromSpin = new QSpinBox{};
            fromSpin->setRange(0, maxLeds);
            fromSpin->setValue(part.from);
            fromSpin->setPrefix("from ");

            const auto toSpin = new QSpinBox{};
            toSpin->setRange(0, maxLeds);
            toSpin->setValue(part.to);
            toSpin->setPrefix("to ");

            const auto regionCombo = new QComboBox{};
            for (int i = 0; i < regionNames.size(); ++i)
                regionCombo->addItem(regionNames[i], i);
            regionCombo->setCurrentIndex(static_cast<int>(part.region));

            const auto reversedCheck = new QCheckBox{"Reverse"};
            reversedCheck->setChecked(part.reversed);
            reversedCheck->setEnabled(part.region != ScreenRegion::None);

            const auto removeBtn = new QPushButton{"×"};
            removeBtn->setMaximumWidth(25);

            // Save current values of this part back to settings (no rebuild)
            auto savePart = [=]() {
                auto current = this->settings.getZoneParts(loc, zoneName);
                if (partIdx < static_cast<int>(current.size()))
                {
                    current[partIdx] = {
                        fromSpin->value(),
                        toSpin->value(),
                        static_cast<ScreenRegion>(regionCombo->currentData().toInt()),
                        reversedCheck->isChecked()
                    };
                    this->settings.setZoneParts(loc, zoneName, current);
                }
            };

            connect(fromSpin,     QOverload<int>::of(&QSpinBox::valueChanged),  this, savePart);
            connect(toSpin,       QOverload<int>::of(&QSpinBox::valueChanged),  this, savePart);
            connect(regionCombo,  QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
                reversedCheck->setEnabled(static_cast<ScreenRegion>(idx) != ScreenRegion::None);
                savePart();
            });
            connect(reversedCheck, &QCheckBox::toggled, this, savePart);
            connect(removeBtn, &QPushButton::clicked, this, [=]() {
                auto current = this->settings.getZoneParts(loc, zoneName);
                if (partIdx < static_cast<int>(current.size()))
                    current.erase(current.begin() + partIdx);
                this->settings.setZoneParts(loc, zoneName, current);
                QMetaObject::invokeMethod(this, &RegionsWidget::rebuildZoneRows, Qt::QueuedConnection);
            });

            const auto partWidget = new QWidget{};
            const auto partLayout = new QHBoxLayout{partWidget};
            partLayout->setContentsMargins(16, 0, 0, 0);
            partLayout->addWidget(fromSpin);
            partLayout->addWidget(toSpin);
            partLayout->addWidget(regionCombo);
            partLayout->addWidget(reversedCheck);
            partLayout->addWidget(removeBtn);

            partsLayout->addWidget(partWidget);
        }

        zonesLayout->addRow(partsContainer);
    }
}
