#ifndef OPENRGB_AMBIENT_SETTINGSTAB_H
#define OPENRGB_AMBIENT_SETTINGSTAB_H

#include <functional>
#include <vector>

#include <QWidget>

#include <RGBController.h>

class OpenRGBPluginAPIInterface;
class Settings;
class LedPreviewWidget;
class QImage;

class SettingsTab
        : public QWidget
{
    Q_OBJECT

public:
    SettingsTab(OpenRGBPluginAPIInterface *pluginInterface, Settings &settings, QWidget *parent = nullptr);
    ~SettingsTab() override = default;

public slots:
    void updatePreview(const QImage &image) const;
    void updateLedColors(const QString &location, const std::vector<RGBColor> &colors) const;

    // Pulls every control back in line with the settings, after something other than this tab has
    // changed them.
    void reloadSettings();

signals:
    void controllerListChanged();
    void previewChanged(bool enabled);
    void settingsVisibilityChanged(bool visible);

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    LedPreviewWidget *preview = nullptr;

    std::vector<std::function<void()>> controlReloaders;
};

#endif //OPENRGB_AMBIENT_SETTINGSTAB_H
