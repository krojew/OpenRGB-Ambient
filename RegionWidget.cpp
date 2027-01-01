//
// Created by Kamil Rojewski on 16.07.2021.
//

#include <algorithm>

#include <QCheckBox>
#include <QGridLayout>
#include <QSlider>

#include "RegionWidget.h"

RegionWidget::RegionWidget(QWidget *parent)
    : QWidget{parent}
{
    const auto layout = new QGridLayout{this};
    layout->setColumnStretch(0, 1);
    layout->setColumnStretch(1, 1);

    const auto emitChange = [this]() {
        emit regionChanged(currentRange());
    };

    const auto rangeChanged = [this, emitChange]() {
        boundSampledSliders();
        emitChange();
    };

    fromSlider = new QSlider{Qt::Horizontal};
    connect(fromSlider, &QSlider::valueChanged, this, rangeChanged);
    connect(fromSlider, &QSlider::sliderReleased, this, [=]() {
        emit adjustmentFinished();
    });

    layout->addWidget(fromSlider, 0, 0);

    toSlider = new QSlider{Qt::Horizontal};
    connect(toSlider, &QSlider::valueChanged, this, rangeChanged);
    connect(toSlider, &QSlider::sliderReleased, this, [=]() {
        emit adjustmentFinished();
    });

    layout->addWidget(toSlider, 0, 1);

    remapCheck = new QCheckBox{"Remap"};
    remapCheck->setToolTip("Spreads the screen edge across part of the range only. The LEDs left "
                           "over on either side of that section repeat the color at its ends.");

    layout->addWidget(remapCheck, 0, 2);

    // The section the edge is sampled into, which can only ever be part of the range above it.
    sampledFromSlider = new QSlider{Qt::Horizontal};
    connect(sampledFromSlider, &QSlider::valueChanged, this, emitChange);
    connect(sampledFromSlider, &QSlider::sliderReleased, this, [=]() {
        emit adjustmentFinished();
    });

    layout->addWidget(sampledFromSlider, 1, 0);

    sampledToSlider = new QSlider{Qt::Horizontal};
    connect(sampledToSlider, &QSlider::valueChanged, this, emitChange);
    connect(sampledToSlider, &QSlider::sliderReleased, this, [=]() {
        emit adjustmentFinished();
    });

    layout->addWidget(sampledToSlider, 1, 1);

    connect(remapCheck, &QCheckBox::toggled, this, [this, emitChange](bool checked) {
        sampledFromSlider->setVisible(checked);
        sampledToSlider->setVisible(checked);
        emitChange();
    });

    sampledFromSlider->setVisible(false);
    sampledToSlider->setVisible(false);
}

LedRange RegionWidget::currentRange() const
{
    return {fromSlider->value(),
            toSlider->value(),
            remapCheck->isChecked(),
            sampledFromSlider->value(),
            sampledToSlider->value()};
}

void RegionWidget::boundSampledSliders()
{
    const QSignalBlocker fromBlocker{sampledFromSlider};
    const QSignalBlocker toBlocker{sampledToSlider};

    const auto first = std::min(fromSlider->value(), toSlider->value());
    const auto last  = std::max(fromSlider->value(), toSlider->value());

    sampledFromSlider->setRange(first, last);
    sampledToSlider->setRange(first, last);

    // While remapping is off the section follows the range, so switching it on picks up the
    // picture the device already shows rather than wherever the sliders were last left.
    if (!remapCheck->isChecked())
    {
        sampledFromSlider->setValue(first);
        sampledToSlider->setValue(last);
    }
}

void RegionWidget::setConfiguration(int max, const LedRange &range)
{
    // Showing a stored range must not report a change. A range can exceed the LED count of the
    // device in front of it, and letting the sliders announce the value they clamp it to would
    // write that truncation back over the stored one.
    const QSignalBlocker fromBlocker{fromSlider};
    const QSignalBlocker toBlocker{toSlider};
    const QSignalBlocker remapBlocker{remapCheck};

    fromSlider->setMaximum(max);
    toSlider->setMaximum(max);

    fromSlider->setValue(range.from);
    toSlider->setValue(range.to);

    remapCheck->setChecked(range.remapped);
    sampledFromSlider->setVisible(range.remapped);
    sampledToSlider->setVisible(range.remapped);

    // Bounds before values: a stored section is held inside the range it belongs to, which can
    // have been cut short by a device with fewer LEDs than the one it was configured on.
    boundSampledSliders();

    if (range.remapped)
    {
        const QSignalBlocker sampledFromBlocker{sampledFromSlider};
        const QSignalBlocker sampledToBlocker{sampledToSlider};

        sampledFromSlider->setValue(range.sampledFrom);
        sampledToSlider->setValue(range.sampledTo);
    }
}
