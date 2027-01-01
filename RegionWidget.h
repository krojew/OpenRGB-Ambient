//
// Created by Kamil Rojewski on 16.07.2021.
//

#ifndef OPENRGB_AMBIENT_REGIONWIDGET_H
#define OPENRGB_AMBIENT_REGIONWIDGET_H

#include <QWidget>

#include "LedRange.h"

class QCheckBox;
class QSlider;

class RegionWidget
        : public QWidget
{
    Q_OBJECT

public:
    explicit RegionWidget(QWidget *parent = nullptr);
    ~RegionWidget() override = default;

    void setConfiguration(int max, const LedRange &range);

signals:
    void regionChanged(const LedRange &range);
    void adjustmentFinished();

private:
    QSlider   *fromSlider        = nullptr;
    QSlider   *toSlider          = nullptr;
    QCheckBox *remapCheck        = nullptr;
    QSlider   *sampledFromSlider = nullptr;
    QSlider   *sampledToSlider   = nullptr;

    [[nodiscard]] LedRange currentRange() const;

    // Keeps the sampled section inside the range it belongs to, without announcing the values it
    // brings in: the caller emits one change covering the whole range.
    void boundSampledSliders();
};

#endif //OPENRGB_AMBIENT_REGIONWIDGET_H
