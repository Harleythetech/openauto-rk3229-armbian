/*
*  This file is part of openauto project.
*  Copyright (C) 2018 f1x.studio (Michal Szwaj)
*
*  openauto is free software: you can redistribute it and/or modify
*  it under the terms of the GNU General Public License as published by
*  the Free Software Foundation; either version 3 of the License, or
*  (at your option) any later version.

*  openauto is distributed in the hope that it will be useful,
*  but WITHOUT ANY WARRANTY; without even the implied warranty of
*  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
*  GNU General Public License for more details.
*
*  You should have received a copy of the GNU General Public License
*  along with openauto. If not, see <http://www.gnu.org/licenses/>.
*/

#include <algorithm>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QNetworkInterface>
#include <QAbstractSocket>
#include <QScreen>
#include <QStorageInfo>
#include <QSysInfo>
#include <QThread>
#include <QCursor>
#include <sys/sysinfo.h>
#include <f1x/openauto/autoapp/UI/UIBackend.hpp>
#include <f1x/openauto/autoapp/Common/FrameCounter.hpp>
#include <f1x/openauto/autoapp/Audio/SoftwareVolume.hpp>
#include <f1x/openauto/autoapp/Bluetooth/BluetoothManager.hpp>
#include <f1x/openauto/Common/Log.hpp>

#ifdef USE_FFMPEG_DRM
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/hwcontext.h>
}
#endif

namespace f1x
{
    namespace openauto
    {
        namespace autoapp
        {
            namespace ui
            {

                namespace
                {
                    using MediaKeyCode = aap_protobuf::service::media::sink::message::KeyCode;

                    // Names are shared with SettingsPage.qml. Keep both sides in
                    // sync when adding a code.
                    struct ButtonCodeEntry
                    {
                        const char *name;
                        MediaKeyCode code;
                    };

                    const ButtonCodeEntry kButtonCodes[] = {
                        {"media_play", MediaKeyCode::KEYCODE_MEDIA_PLAY},
                        {"media_pause", MediaKeyCode::KEYCODE_MEDIA_PAUSE},
                        {"media_play_pause", MediaKeyCode::KEYCODE_MEDIA_PLAY_PAUSE},
                        {"media_next", MediaKeyCode::KEYCODE_MEDIA_NEXT},
                        {"media_previous", MediaKeyCode::KEYCODE_MEDIA_PREVIOUS},
                        {"home", MediaKeyCode::KEYCODE_HOME},
                        {"call", MediaKeyCode::KEYCODE_CALL},
                        {"endcall", MediaKeyCode::KEYCODE_ENDCALL},
                        {"search", MediaKeyCode::KEYCODE_SEARCH},
                        {"navigation", MediaKeyCode::KEYCODE_NAVIGATION},
                        {"back", MediaKeyCode::KEYCODE_BACK},
                        {"enter", MediaKeyCode::KEYCODE_DPAD_CENTER},
                        {"left", MediaKeyCode::KEYCODE_DPAD_LEFT},
                        {"right", MediaKeyCode::KEYCODE_DPAD_RIGHT},
                        {"up", MediaKeyCode::KEYCODE_DPAD_UP},
                        {"down", MediaKeyCode::KEYCODE_DPAD_DOWN},
                        {"rotary", MediaKeyCode::KEYCODE_ROTARY_CONTROLLER},
                    };

                    const char *buttonCodeName(MediaKeyCode code)
                    {
                        for (const auto &entry : kButtonCodes)
                        {
                            if (entry.code == code)
                                return entry.name;
                        }
                        return nullptr;
                    }

                    bool buttonCodeFromName(const QString &name, MediaKeyCode &code)
                    {
                        for (const auto &entry : kButtonCodes)
                        {
                            if (name == QLatin1String(entry.name))
                            {
                                code = entry.code;
                                return true;
                            }
                        }
                        return false;
                    }

                    // Small helpers for the Debug page. All of these read the
                    // same sysfs/procfs files a shell session would, so the
                    // on-screen report matches what support sees over SSH.
                    QString readSystemFile(const QString &path, int maxBytes = 8192)
                    {
                        QFile file(path);
                        if (!file.open(QIODevice::ReadOnly))
                            return QString();

                        QByteArray data = file.read(maxBytes);
                        // device-tree strings are NUL terminated.
                        const int nul = data.indexOf('\0');
                        if (nul >= 0)
                            data.truncate(nul);
                        return QString::fromUtf8(data).trimmed();
                    }

                    QString firstProcValue(const QString &path, const QString &key)
                    {
                        const QStringList lines = readSystemFile(path).split('\n');
                        for (const QString &line : lines)
                        {
                            const int colon = line.indexOf(':');
                            if (colon < 0)
                                continue;
                            if (line.left(colon).trimmed() == key)
                                return line.mid(colon + 1).trimmed();
                        }
                        return QString();
                    }

                    QString formatBytes(quint64 bytes)
                    {
                        const double gb = bytes / 1024.0 / 1024.0 / 1024.0;
                        if (gb >= 1.0)
                            return QString::number(gb, 'f', 1) + " GB";
                        const double mb = bytes / 1024.0 / 1024.0;
                        return QString::number(mb, 'f', 0) + " MB";
                    }

                    QString formatDuration(quint64 seconds)
                    {
                        const quint64 days = seconds / 86400;
                        const quint64 hours = (seconds % 86400) / 3600;
                        const quint64 minutes = (seconds % 3600) / 60;
                        if (days > 0)
                            return QString("%1d %2h %3m").arg(days).arg(hours).arg(minutes);
                        if (hours > 0)
                            return QString("%1h %2m").arg(hours).arg(minutes);
                        return QString("%1m").arg(minutes);
                    }

                    QString environmentValue(const char *name)
                    {
                        const QString value = qEnvironmentVariable(name);
                        return value.isEmpty() ? QStringLiteral("unset") : value;
                    }

                    QString drmDriverName()
                    {
                        const QStringList lines =
                            readSystemFile("/sys/class/drm/card0/device/uevent").split('\n');
                        for (const QString &line : lines)
                        {
                            if (line.startsWith("DRIVER="))
                                return line.mid(7);
                        }
                        return QStringLiteral("unknown");
                    }

                    QString driverForInterface(const QString &name)
                    {
                        QFileInfo link(QString("/sys/class/net/%1/device/driver").arg(name));
                        const QString target = link.symLinkTarget();
                        return target.isEmpty() ? QString() : QFileInfo(target).fileName();
                    }

                    void addDiagnosticHeader(QVariantList &items, const QString &text)
                    {
                        QVariantMap item;
                        item["kind"] = "header";
                        item["text"] = text;
                        items.append(item);
                    }

                    void addDiagnosticRow(QVariantList &items, const QString &label,
                                          const QString &value)
                    {
                        QVariantMap item;
                        item["kind"] = "row";
                        item["label"] = label;
                        item["value"] = value.isEmpty() ? QStringLiteral("N/A") : value;
                        items.append(item);
                    }

                    void addDiagnosticNote(QVariantList &items, const QString &label,
                                           const QString &text)
                    {
                        QVariantMap item;
                        item["kind"] = "note";
                        item["label"] = label;
                        item["text"] = text.isEmpty() ? QStringLiteral("N/A") : text;
                        items.append(item);
                    }
                }

                UIBackend::UIBackend(configuration::IConfiguration::Pointer configuration,
                                     bluetooth::BluetoothManager *bluetoothManager,
                                     QObject *parent)
                    : QObject(parent), configuration_(std::move(configuration)), bluetoothManager_(bluetoothManager), clockTimer_(new QTimer(this)), systemInfoTimer_(new QTimer(this)), fpsTimer_(new QTimer(this)), notificationTimer_(new QTimer(this)), currentTime_("00:00"), networkSSID_(""), networkConnectionType_("Not Connected"), wifiIP_(""), bluetoothConnected_(false), wifiConnected_(false), volume_(80), use24HourFormat_(false), timeWithSeconds_("00:00:00"), amPm_(""), freeMemory_("N/A"), usedMemory_("N/A"), cpuFrequency_("N/A"), cpuTemperature_("N/A"), cpuUsage_("N/A"), uptime_("N/A"), disconnectTimeout_(60), shutdownTimeout_(0), disableShutdown_(false), disableScreenOff_(false), debugMode_(false), hotspotEnabled_(false), bluetoothAutoPair_(false), trackTitle_(""), albumName_(""), artistName_(""), albumArtPath_(""), isPlaying_(false)
                {
                    appStartSecs_ = QDateTime::currentSecsSinceEpoch();

                    // Live Bluetooth state feeds the same bluetoothChanged
                    // signal the settings page uses for every other row.
                    if (bluetoothManager_ != nullptr)
                    {
                        connect(bluetoothManager_, &bluetooth::BluetoothManager::adapterChanged,
                                this, &UIBackend::bluetoothChanged);
                        connect(bluetoothManager_, &bluetooth::BluetoothManager::devicesChanged,
                                this, &UIBackend::bluetoothChanged);
                        connect(bluetoothManager_, &bluetooth::BluetoothManager::devicesChanged,
                                this, &UIBackend::onBluetoothDevicesChanged);
                        connect(bluetoothManager_, &bluetooth::BluetoothManager::scanningChanged,
                                this, &UIBackend::bluetoothChanged);
                        connect(bluetoothManager_, &bluetooth::BluetoothManager::statusChanged,
                                this, &UIBackend::bluetoothChanged);
                        connect(bluetoothManager_, &bluetooth::BluetoothManager::mediaChanged,
                                this, &UIBackend::bluetoothMediaChanged);
                        connect(bluetoothManager_, &bluetooth::BluetoothManager::mediaChanged,
                                this, &UIBackend::onBluetoothMediaChanged);

                        // Seed the media state so the first "playing" after
                        // startup is a transition and not mistaken for the
                        // initial snapshot.
                        onBluetoothMediaChanged();
                    }

                    // Clock format and debug mode live in openauto.ini so they
                    // survive a reboot (/tmp is cleared on this image).
                    if (configuration_)
                    {
                        use24HourFormat_ = configuration_->use24HourFormat();
                        debugMode_ = configuration_->debugMode();
                        performanceMode_ = configuration_->performanceMode();
                        notifyBluetoothConnections_ =
                            configuration_->notifyBluetoothConnections();
                        notifyBluetoothMedia_ = configuration_->notifyBluetoothMedia();
                        notifyUsbDrives_ = configuration_->notifyUsbDrives();
                        notifyAndroidAuto_ = configuration_->notifyAndroidAuto();
                        notificationDuration_ = configuration_->notifyDuration();
                        notifyQueueDuringAndroidAuto_ =
                            configuration_->notifyQueueDuringAndroidAuto();
                    }

                    // Android Auto always wins the screen: its lifecycle both
                    // clears any visible line and gates new ones.
                    connect(this, &UIBackend::androidAutoStarted,
                            this, &UIBackend::onAndroidAutoStarted);
                    connect(this, &UIBackend::androidAutoStopped,
                            this, &UIBackend::onAndroidAutoStopped);

                    notificationTimer_->setSingleShot(true);
                    connect(notificationTimer_, &QTimer::timeout,
                            this, [this]()
                            {
                                notificationActive_ = false;
                                notificationText_.clear();
                                emit notificationChanged();
                            });

                    // Read initial system volume from amixer
                    QProcess amixerRead;
                    amixerRead.start("amixer", QStringList() << "get" << "Master");
                    if (amixerRead.waitForFinished(1000))
                    {
                        QString output = QString::fromUtf8(amixerRead.readAllStandardOutput());
                        // Parse "[XX%]" from output
                        int pctStart = output.indexOf('[');
                        int pctEnd = output.indexOf("%]");
                        if (pctStart >= 0 && pctEnd > pctStart)
                        {
                            QString pctStr = output.mid(pctStart + 1, pctEnd - pctStart - 1);
                            volume_ = pctStr.toInt();
                            OPENAUTO_LOG(info) << "[UIBackend] Initial system volume: " << volume_ << "%";
                        }
                    }
                    // Apply the cached volume to the software gain stage. The
                    // ALSA cards on this board expose no mixer controls, so
                    // this is what actually changes the loudness.
                    audio::SoftwareVolume::setPercent(volume_);
                    // Update clock every second
                    connect(clockTimer_, &QTimer::timeout, this, &UIBackend::updateClock);
                    clockTimer_->start(1000);
                    updateClock();

                    // Update system info every 5 seconds
                    connect(systemInfoTimer_, &QTimer::timeout, this, &UIBackend::updateSystemInfo);
                    systemInfoTimer_->start(5000);
                    updateSystemInfo();

                    // Sample the shared frame counters every second for the
                    // live UI / Android Auto FPS readout.
                    prevUiFrames_ = common::FrameCounter::instance().uiFrames();
                    prevVideoFrames_ = common::FrameCounter::instance().videoFrames();
                    prevFpsSampleMs_ = QDateTime::currentMSecsSinceEpoch();
                    connect(fpsTimer_, &QTimer::timeout, this, &UIBackend::updateFps);
                    fpsTimer_->start(1000);

                    // Load crankshaft environment values if available
                    if (configuration_)
                    {
                        QString discTimeout = configuration_->getCSValue("DISCONNECTION_SCREEN_POWEROFF_SECS");
                        if (!discTimeout.isEmpty())
                            disconnectTimeout_ = discTimeout.toInt();

                        QString shutTimeout = configuration_->getCSValue("DISCONNECTION_POWEROFF_MINS");
                        if (!shutTimeout.isEmpty())
                            shutdownTimeout_ = shutTimeout.toInt();

                        QString disShutdown = configuration_->getCSValue("DISCONNECTION_POWEROFF_DISABLE");
                        disableShutdown_ = (disShutdown == "1");

                        QString disScreen = configuration_->getCSValue("DISCONNECTION_SCREEN_POWEROFF_DISABLE");
                        disableScreenOff_ = (disScreen == "1");

                        QString hotspot = configuration_->getCSValue("ENABLE_HOTSPOT");
                        hotspotEnabled_ = (hotspot == "1");

                        QString autopair = configuration_->getCSValue("ENABLE_PAIRABLE");
                        bluetoothAutoPair_ = (autopair == "1");
                    }

                    OPENAUTO_LOG(info) << "[UIBackend] Initialized with full property support";
                    OPENAUTO_LOG(info) << "[UIBackend] Clock " << timeWithSeconds_.toStdString()
                                       << (amPm_.isEmpty() ? "" : " ") << amPm_.toStdString()
                                       << " (24h=" << (use24HourFormat_ ? "on" : "off") << ")";

                    // Enumerate audio devices
                    enumerateAudioDevices();

                    // Seed the Debug page snapshot so the first visit has data
                    // even before refreshDiagnostics() is called from QML.
                    buildDiagnosticItems();
                }

                UIBackend::~UIBackend()
                {
                    clockTimer_->stop();
                    systemInfoTimer_->stop();
                    fpsTimer_->stop();
                    notificationTimer_->stop();
                }

                // ========== Clock/Time Getters ==========
                QString UIBackend::currentTime() const
                {
                    return currentTime_;
                }

                QString UIBackend::currentTimeWithSeconds() const
                {
                    return timeWithSeconds_;
                }

                QString UIBackend::currentDate() const
                {
                    return QDateTime::currentDateTime().toString("MMMM d, yyyy");
                }

                QString UIBackend::amPm() const
                {
                    return amPm_;
                }

                bool UIBackend::use24HourFormat() const
                {
                    return use24HourFormat_;
                }

                // ========== Network/Status Getters ==========
                QString UIBackend::networkSSID() const
                {
                    return networkSSID_;
                }

                QString UIBackend::networkConnectionType() const
                {
                    return networkConnectionType_;
                }

                bool UIBackend::bluetoothConnected() const
                {
                    if (bluetoothManager_ != nullptr)
                    {
                        const QVariantList devices = bluetoothManager_->pairedDevices();
                        for (const QVariant &value : devices)
                        {
                            if (value.toMap().value(QStringLiteral("connected")).toBool())
                                return true;
                        }
                        return false;
                    }
                    return bluetoothConnected_;
                }

                bool UIBackend::wifiConnected() const
                {
                    return wifiConnected_;
                }

                QString UIBackend::wifiIP() const
                {
                    if (!wifiIP_.isEmpty())
                        return wifiIP_;

                    // Try to get IP from network interfaces
                    const QList<QHostAddress> addresses = QNetworkInterface::allAddresses();
                    for (const QHostAddress &address : addresses)
                    {
                        if (address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback())
                            return address.toString();
                    }
                    return "N/A";
                }

                // ========== General Settings Getters ==========
                bool UIBackend::showClock() const
                {
                    return configuration_ ? configuration_->showClock() : true;
                }

                bool UIBackend::showBigClock() const
                {
                    return configuration_ ? configuration_->showBigClock() : false;
                }

                bool UIBackend::showCursor() const
                {
                    return configuration_ ? configuration_->showCursor() : false;
                }

                bool UIBackend::hideWarning() const
                {
                    return configuration_ ? configuration_->hideWarning() : false;
                }

                bool UIBackend::hideMenuToggle() const
                {
                    return configuration_ ? configuration_->hideMenuToggle() : false;
                }

                bool UIBackend::showNetworkinfo() const
                {
                    return configuration_ ? configuration_->showNetworkinfo() : true;
                }

                bool UIBackend::showLux() const
                {
                    return configuration_ ? configuration_->showLux() : false;
                }

                int UIBackend::alphaTrans() const
                {
                    return configuration_ ? static_cast<int>(configuration_->getAlphaTrans()) : 100;
                }

                bool UIBackend::leftHandDrive() const
                {
                    if (!configuration_)
                        return true;
                    return configuration_->getHandednessOfTrafficType() == configuration::HandednessOfTrafficType::LEFT_HAND_DRIVE;
                }

                // ========== Video Settings Getters ==========
                QString UIBackend::videoResolution() const
                {
                    if (!configuration_)
                        return "1280x720";

                    auto resolution = configuration_->getVideoResolution();
                    switch (resolution)
                    {
                    case aap_protobuf::service::media::sink::message::VideoCodecResolutionType::VIDEO_800x480:
                        return "800x480";
                    case aap_protobuf::service::media::sink::message::VideoCodecResolutionType::VIDEO_1280x720:
                        return "1280x720";
                    case aap_protobuf::service::media::sink::message::VideoCodecResolutionType::VIDEO_1920x1080:
                        return "1920x1080";
                    default:
                        return "1280x720";
                    }
                }

                int UIBackend::videoFPS() const
                {
                    if (!configuration_)
                        return 30;

                    auto fps = configuration_->getVideoFPS();
                    switch (fps)
                    {
                    case aap_protobuf::service::media::sink::message::VideoFrameRateType::VIDEO_FPS_30:
                        return 30;
                    case aap_protobuf::service::media::sink::message::VideoFrameRateType::VIDEO_FPS_60:
                        return 60;
                    default:
                        return 30;
                    }
                }

                int UIBackend::screenDPI() const
                {
                    return configuration_ ? static_cast<int>(configuration_->getScreenDPI()) : 160;
                }

                int UIBackend::videoMarginWidth() const
                {
                    if (!configuration_)
                        return 0;
                    return configuration_->getVideoMargins().width();
                }

                int UIBackend::videoMarginHeight() const
                {
                    if (!configuration_)
                        return 0;
                    return configuration_->getVideoMargins().height();
                }

                int UIBackend::omxLayerIndex() const
                {
                    return configuration_ ? configuration_->getOMXLayerIndex() : 0;
                }

                // ========== Audio Settings Getters ==========
                QString UIBackend::audioOutputDevice() const
                {
                    if (!configuration_)
                        return "Default";
                    std::string device = configuration_->getAudioOutputDeviceName();
                    return device.empty() ? "Default" : QString::fromStdString(device);
                }

                QString UIBackend::audioInputDevice() const
                {
                    if (!configuration_)
                        return "Default";
                    std::string device = configuration_->getAudioInputDeviceName();
                    return device.empty() ? "Default" : QString::fromStdString(device);
                }

                QStringList UIBackend::audioOutputDevices() const
                {
                    return audioOutputDevices_;
                }

                QStringList UIBackend::audioInputDevices() const
                {
                    return audioInputDevices_;
                }

                bool UIBackend::musicChannelEnabled() const
                {
                    return configuration_ ? configuration_->musicAudioChannelEnabled() : true;
                }

                bool UIBackend::guidanceChannelEnabled() const
                {
                    return configuration_ ? configuration_->guidanceAudioChannelEnabled() : true;
                }

                bool UIBackend::telephonyChannelEnabled() const
                {
                    return configuration_ ? configuration_->telephonyAudioChannelEnabled() : true;
                }

                int UIBackend::volume() const
                {
                    return volume_;
                }

                // ========== Input Settings Getters ==========
                bool UIBackend::touchscreenEnabled() const
                {
                    return configuration_ ? configuration_->getTouchscreenEnabled() : true;
                }

                bool UIBackend::playerButtonControl() const
                {
                    return configuration_ ? configuration_->playerButtonControl() : false;
                }

                QStringList UIBackend::enabledButtonCodes() const
                {
                    QStringList out;
                    if (!configuration_)
                        return out;

                    for (auto code : configuration_->getButtonCodes())
                    {
                        if (const char *name = buttonCodeName(code))
                            out.append(QString::fromLatin1(name));
                    }
                    return out;
                }

                // ========== Bluetooth Getters ==========
                QString UIBackend::bluetoothAdapter() const
                {
                    if (!configuration_)
                        return "None";
                    auto type = configuration_->getBluetoothAdapterType();
                    switch (type)
                    {
                    case configuration::BluetoothAdapterType::NONE:
                        return "None";
                    case configuration::BluetoothAdapterType::LOCAL:
                        return "Local";
                    case configuration::BluetoothAdapterType::EXTERNAL:
                        return "External";
                    default:
                        return "Unknown";
                    }
                }

                bool UIBackend::bluetoothAutoPair() const
                {
                    return bluetoothAutoPair_;
                }

                bool UIBackend::bluetoothAvailable() const
                {
                    return bluetoothManager_ != nullptr ? bluetoothManager_->isAvailable() : false;
                }

                bool UIBackend::bluetoothPowered() const
                {
                    return bluetoothManager_ != nullptr ? bluetoothManager_->isPowered() : false;
                }

                bool UIBackend::bluetoothDiscoverable() const
                {
                    return bluetoothManager_ != nullptr ? bluetoothManager_->isDiscoverable() : false;
                }

                bool UIBackend::bluetoothPairable() const
                {
                    return bluetoothManager_ != nullptr ? bluetoothManager_->isPairable() : false;
                }

                bool UIBackend::bluetoothScanning() const
                {
                    return bluetoothManager_ != nullptr ? bluetoothManager_->isScanning() : false;
                }

                QString UIBackend::bluetoothName() const
                {
                    if (bluetoothManager_ != nullptr)
                        return bluetoothManager_->adapterName();
                    return configuration_ ? QString::fromStdString(configuration_->getBluetoothAdapterName())
                                          : QStringLiteral("OpenAuto");
                }

                QString UIBackend::bluetoothAddress() const
                {
                    if (bluetoothManager_ != nullptr)
                        return bluetoothManager_->adapterAddress();
                    return QStringLiteral("N/A");
                }

                QString UIBackend::bluetoothStatusMessage() const
                {
                    return bluetoothManager_ != nullptr ? bluetoothManager_->statusMessage() : QString();
                }

                QVariantList UIBackend::bluetoothPairedDevices() const
                {
                    return bluetoothManager_ != nullptr ? bluetoothManager_->pairedDevices() : QVariantList();
                }

                QVariantList UIBackend::bluetoothDiscoveredDevices() const
                {
                    return bluetoothManager_ != nullptr ? bluetoothManager_->discoveredDevices() : QVariantList();
                }

                // ========== Bluetooth Media Getters ==========
                bool UIBackend::bluetoothMediaAvailable() const
                {
                    return bluetoothManager_ != nullptr && bluetoothManager_->mediaAvailable();
                }

                QString UIBackend::bluetoothMediaTitle() const
                {
                    return bluetoothManager_ != nullptr ? bluetoothManager_->mediaTitle() : QString();
                }

                QString UIBackend::bluetoothMediaArtist() const
                {
                    return bluetoothManager_ != nullptr ? bluetoothManager_->mediaArtist() : QString();
                }

                QString UIBackend::bluetoothMediaAlbum() const
                {
                    return bluetoothManager_ != nullptr ? bluetoothManager_->mediaAlbum() : QString();
                }

                QString UIBackend::bluetoothMediaArtUrl() const
                {
                    return bluetoothManager_ != nullptr ? bluetoothManager_->mediaArtUrl() : QString();
                }

                bool UIBackend::bluetoothMediaPlaying() const
                {
                    return bluetoothManager_ != nullptr && bluetoothManager_->mediaPlaying();
                }

                int UIBackend::bluetoothMediaPosition() const
                {
                    return bluetoothManager_ != nullptr ? bluetoothManager_->mediaPosition() : 0;
                }

                int UIBackend::bluetoothMediaDuration() const
                {
                    return bluetoothManager_ != nullptr ? bluetoothManager_->mediaDuration() : 0;
                }

                // ========== WiFi Getters ==========
                bool UIBackend::wirelessProjectionEnabled() const
                {
                    return configuration_ ? configuration_->getWirelessProjectionEnabled() : true;
                }

                bool UIBackend::hotspotEnabled() const
                {
                    return hotspotEnabled_;
                }

                // ========== System Info Getters ==========
                QString UIBackend::freeMemory() const
                {
                    return freeMemory_;
                }

                QString UIBackend::usedMemory() const
                {
                    return usedMemory_;
                }

                QString UIBackend::cpuFrequency() const
                {
                    return cpuFrequency_;
                }

                QString UIBackend::cpuTemperature() const
                {
                    return cpuTemperature_;
                }

                QString UIBackend::cpuUsage() const
                {
                    return cpuUsage_;
                }

                QString UIBackend::uptime() const
                {
                    return uptime_;
                }

                QString UIBackend::debugInfo() const
                {
                    if (!debugMode_)
                        return QString();
                    return QString("CPU %1 %2  RAM %3  UI %4fps  AA %5fps")
                        .arg(cpuTemperature_, cpuUsage_, usedMemory_)
                        .arg(uiFps_)
                        .arg(aaFps_);
                }

                int UIBackend::uiFps() const
                {
                    return uiFps_;
                }

                int UIBackend::aaFps() const
                {
                    return aaFps_;
                }

                QVariantList UIBackend::diagnosticItems() const
                {
                    return diagnosticItems_;
                }

                int UIBackend::disconnectTimeout() const
                {
                    return disconnectTimeout_;
                }

                int UIBackend::shutdownTimeout() const
                {
                    return shutdownTimeout_;
                }

                bool UIBackend::disableShutdown() const
                {
                    return disableShutdown_;
                }

                bool UIBackend::disableScreenOff() const
                {
                    return disableScreenOff_;
                }

                bool UIBackend::debugMode() const
                {
                    return debugMode_;
                }

                bool UIBackend::performanceMode() const
                {
                    return performanceMode_;
                }

                // ========== System Notification Getters ==========
                QString UIBackend::notificationText() const
                {
                    return notificationText_;
                }

                bool UIBackend::notificationActive() const
                {
                    return notificationActive_;
                }

                bool UIBackend::notifyBluetoothConnections() const
                {
                    return notifyBluetoothConnections_;
                }

                bool UIBackend::notifyBluetoothMedia() const
                {
                    return notifyBluetoothMedia_;
                }

                bool UIBackend::notifyUsbDrives() const
                {
                    return notifyUsbDrives_;
                }

                bool UIBackend::notifyAndroidAuto() const
                {
                    return notifyAndroidAuto_;
                }

                int UIBackend::notificationDuration() const
                {
                    return notificationDuration_;
                }

                bool UIBackend::notifyQueueDuringAndroidAuto() const
                {
                    return notifyQueueDuringAndroidAuto_;
                }

                // ========== About Getters ==========
                QString UIBackend::versionString() const
                {
                    return QString::fromStdString("OpenAuto 2026.02.02");
                }

                QString UIBackend::buildDate() const
                {
                    return QString(__DATE__) + " " + QString(__TIME__);
                }

                QString UIBackend::qtVersion() const
                {
                    return QString(qVersion());
                }

                // ========== Music Getters ==========
                QString UIBackend::trackTitle() const
                {
                    return trackTitle_;
                }

                QString UIBackend::albumName() const
                {
                    return albumName_;
                }

                QString UIBackend::artistName() const
                {
                    return artistName_;
                }

                QString UIBackend::albumArtPath() const
                {
                    return albumArtPath_;
                }

                bool UIBackend::isPlaying() const
                {
                    return isPlaying_;
                }

                // ========== Setters ==========
                void UIBackend::setUse24HourFormat(bool value)
                {
                    if (use24HourFormat_ != value)
                    {
                        use24HourFormat_ = value;

                        // Persist in openauto.ini, not /tmp: the board clears
                        // /tmp on every reboot.
                        if (configuration_)
                        {
                            configuration_->use24HourFormat(value);
                            configuration_->save();
                        }

                        updateClock();
                        emit use24HourFormatChanged();
                        emit currentTimeChanged();
                        emit currentTimeWithSecondsChanged();
                        OPENAUTO_LOG(info) << "[UIBackend] Clock format set to "
                                           << (value ? "24h" : "12h")
                                           << ", now " << (timeWithSeconds_ + " " + amPm_).toStdString();
                    }
                }

                void UIBackend::setShowClock(bool value)
                {
                    if (configuration_)
                    {
                        configuration_->showClock(value);
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setShowBigClock(bool value)
                {
                    if (configuration_)
                    {
                        configuration_->showBigClock(value);
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setShowCursor(bool value)
                {
                    if (configuration_)
                    {
                        configuration_->showCursor(value);
                        configuration_->save();

                        // Apply cursor visibility at runtime
                        if (value)
                            QGuiApplication::restoreOverrideCursor();
                        else
                            QGuiApplication::setOverrideCursor(QCursor(Qt::BlankCursor));

                        emit settingsChanged();
                    }
                }

                void UIBackend::setHideWarning(bool value)
                {
                    if (configuration_)
                    {
                        configuration_->hideWarning(value);
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setHideMenuToggle(bool value)
                {
                    if (configuration_)
                    {
                        configuration_->hideMenuToggle(value);
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setShowNetworkinfo(bool value)
                {
                    if (configuration_)
                    {
                        configuration_->showNetworkinfo(value);
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setShowLux(bool value)
                {
                    if (configuration_)
                    {
                        configuration_->showLux(value);
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setAlphaTrans(int value)
                {
                    if (configuration_)
                    {
                        configuration_->setAlphaTrans(static_cast<size_t>(value));
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setLeftHandDrive(bool value)
                {
                    if (configuration_)
                    {
                        configuration_->setHandednessOfTrafficType(
                            value ? configuration::HandednessOfTrafficType::LEFT_HAND_DRIVE
                                  : configuration::HandednessOfTrafficType::RIGHT_HAND_DRIVE);
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setVideoResolution(const QString &value)
                {
                    if (configuration_)
                    {
                        aap_protobuf::service::media::sink::message::VideoCodecResolutionType res;
                        if (value == "800x480")
                            res = aap_protobuf::service::media::sink::message::VideoCodecResolutionType::VIDEO_800x480;
                        else if (value == "1920x1080")
                            res = aap_protobuf::service::media::sink::message::VideoCodecResolutionType::VIDEO_1920x1080;
                        else
                            res = aap_protobuf::service::media::sink::message::VideoCodecResolutionType::VIDEO_1280x720;

                        configuration_->setVideoResolution(res);
                        configuration_->save();
                        emit videoResolutionChanged();
                    }
                }

                void UIBackend::setVideoFPS(int value)
                {
                    if (configuration_)
                    {
                        auto fps = (value == 60)
                                       ? aap_protobuf::service::media::sink::message::VideoFrameRateType::VIDEO_FPS_60
                                       : aap_protobuf::service::media::sink::message::VideoFrameRateType::VIDEO_FPS_30;
                        configuration_->setVideoFPS(fps);
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setScreenDPI(int value)
                {
                    if (configuration_)
                    {
                        configuration_->setScreenDPI(static_cast<size_t>(value));
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setMusicChannelEnabled(bool value)
                {
                    if (configuration_)
                    {
                        configuration_->setMusicAudioChannelEnabled(value);
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setGuidanceChannelEnabled(bool value)
                {
                    if (configuration_)
                    {
                        configuration_->setGuidanceAudioChannelEnabled(value);
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setTelephonyChannelEnabled(bool value)
                {
                    if (configuration_)
                    {
                        configuration_->setTelephonyAudioChannelEnabled(value);
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setAudioOutputDevice(const QString &device)
                {
                    if (configuration_)
                    {
                        configuration_->setAudioOutputDeviceName(device.toStdString());
                        configuration_->save();
                        emit settingsChanged();
                        OPENAUTO_LOG(info) << "[UIBackend] Audio output device set to: " << device.toStdString();
                    }
                }

                void UIBackend::setAudioInputDevice(const QString &device)
                {
                    if (configuration_)
                    {
                        configuration_->setAudioInputDeviceName(device.toStdString());
                        configuration_->save();
                        emit settingsChanged();
                        OPENAUTO_LOG(info) << "[UIBackend] Audio input device set to: " << device.toStdString();
                    }
                }

                void UIBackend::setTouchscreenEnabled(bool value)
                {
                    if (configuration_)
                    {
                        configuration_->setTouchscreenEnabled(value);
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setPlayerButtonControl(bool value)
                {
                    if (configuration_)
                    {
                        configuration_->playerButtonControl(value);
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setButtonCodeEnabled(const QString &code, bool enabled)
                {
                    if (!configuration_)
                        return;

                    MediaKeyCode key;
                    if (!buttonCodeFromName(code, key))
                        return;

                    auto codes = configuration_->getButtonCodes();
                    auto it = std::find(codes.begin(), codes.end(), key);
                    const bool present = it != codes.end();

                    if (enabled == present)
                        return;

                    if (enabled)
                        codes.push_back(key);
                    else
                        codes.erase(it);

                    configuration_->setButtonCodes(codes);
                    configuration_->save();
                    emit settingsChanged();
                }

                void UIBackend::setBluetoothAutoPair(bool value)
                {
                    bluetoothAutoPair_ = value;
                    emit settingsChanged();
                }

                void UIBackend::setWirelessProjectionEnabled(bool value)
                {
                    if (configuration_)
                    {
                        configuration_->setWirelessProjectionEnabled(value);
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::setHotspotEnabled(bool value)
                {
                    hotspotEnabled_ = value;
                    emit settingsChanged();
                }

                void UIBackend::setDisconnectTimeout(int value)
                {
                    disconnectTimeout_ = value;
                    emit settingsChanged();
                }

                void UIBackend::setShutdownTimeout(int value)
                {
                    shutdownTimeout_ = value;
                    emit settingsChanged();
                }

                void UIBackend::setDisableShutdown(bool value)
                {
                    disableShutdown_ = value;
                    emit settingsChanged();
                }

                void UIBackend::setDisableScreenOff(bool value)
                {
                    disableScreenOff_ = value;
                    emit settingsChanged();
                }

                void UIBackend::setDebugMode(bool value)
                {
                    if (debugMode_ == value)
                        return;

                    debugMode_ = value;
                    if (configuration_)
                    {
                        configuration_->debugMode(value);
                        configuration_->save();
                    }

                    // Refresh the cached readings so a page opened right after
                    // the switch flips shows real values instead of "N/A".
                    updateSystemInfo();
                    if (debugMode_)
                    {
                        buildDiagnosticItems();
                        emit diagnosticItemsChanged();
                    }
                    emit settingsChanged();
                }

                void UIBackend::setPerformanceMode(bool value)
                {
                    if (performanceMode_ == value)
                        return;

                    performanceMode_ = value;
                    if (configuration_)
                    {
                        configuration_->performanceMode(value);
                        configuration_->save();
                    }

                    // Theme.animationsEnabled binds to this property, so the
                    // new durations apply to the next interaction immediately.
                    emit settingsChanged();
                }

                void UIBackend::setVolume(int value)
                {
                    value = std::clamp(value, 0, 100);
                    if (volume_ != value)
                    {
                        volume_ = value;

                        // The RK3229 cards expose no ALSA mixer controls, so
                        // amixer is a no-op here. Every PCM path multiplies
                        // its samples by this gain instead.
                        audio::SoftwareVolume::setPercent(value);

                        emit volumeChanged();
                    }
                }

                void UIBackend::persistNotificationSettings()
                {
                    if (!configuration_)
                        return;
                    configuration_->notifyBluetoothConnections(
                        notifyBluetoothConnections_);
                    configuration_->notifyBluetoothMedia(notifyBluetoothMedia_);
                    configuration_->notifyUsbDrives(notifyUsbDrives_);
                    configuration_->notifyAndroidAuto(notifyAndroidAuto_);
                    configuration_->notifyDuration(notificationDuration_);
                    configuration_->notifyQueueDuringAndroidAuto(
                        notifyQueueDuringAndroidAuto_);
                    configuration_->save();
                }

                void UIBackend::setNotifyBluetoothConnections(bool value)
                {
                    if (notifyBluetoothConnections_ == value)
                        return;
                    notifyBluetoothConnections_ = value;
                    persistNotificationSettings();
                    emit settingsChanged();
                }

                void UIBackend::setNotifyBluetoothMedia(bool value)
                {
                    if (notifyBluetoothMedia_ == value)
                        return;
                    notifyBluetoothMedia_ = value;
                    persistNotificationSettings();
                    emit settingsChanged();
                }

                void UIBackend::setNotifyUsbDrives(bool value)
                {
                    if (notifyUsbDrives_ == value)
                        return;
                    notifyUsbDrives_ = value;
                    persistNotificationSettings();
                    emit settingsChanged();
                }

                void UIBackend::setNotifyAndroidAuto(bool value)
                {
                    if (notifyAndroidAuto_ == value)
                        return;
                    notifyAndroidAuto_ = value;
                    persistNotificationSettings();
                    emit settingsChanged();
                }

                void UIBackend::setNotificationDuration(int value)
                {
                    value = std::clamp(value, 2, 15);
                    if (notificationDuration_ == value)
                        return;
                    notificationDuration_ = value;
                    persistNotificationSettings();
                    emit settingsChanged();
                }

                void UIBackend::setNotifyQueueDuringAndroidAuto(bool value)
                {
                    if (notifyQueueDuringAndroidAuto_ == value)
                        return;
                    notifyQueueDuringAndroidAuto_ = value;
                    persistNotificationSettings();
                    emit settingsChanged();
                }

                void UIBackend::testNotification()
                {
                    showNotification(QStringLiteral("Notifications: this is a test"));
                }

                void UIBackend::showNotification(const QString &text)
                {
                    if (text.isEmpty())
                        return;

                    // The QML window is hidden while Android Auto projects, so
                    // nothing can be shown. Optionally keep the latest one for
                    // the moment projection ends.
                    if (androidAutoActive_)
                    {
                        if (notifyQueueDuringAndroidAuto_)
                            pendingAndroidAutoNotification_ = text;
                        OPENAUTO_LOG(debug) << "[UIBackend] notification suppressed during Android Auto: "
                                           << text.toStdString();
                        return;
                    }

                    OPENAUTO_LOG(info) << "[UIBackend] notification: " << text.toStdString()
                                       << " (" << notificationDuration_ << " s)";
                    notificationText_ = text;
                    notificationActive_ = true;
                    emit notificationChanged();
                    notificationTimer_->start(notificationDuration_ * 1000);
                }

                void UIBackend::onBluetoothDevicesChanged()
                {
                    if (bluetoothManager_ == nullptr)
                        return;

                    QHash<QString, QString> now;
                    const QVariantList devices =
                        bluetoothManager_->pairedDevices();
                    for (const QVariant &value : devices)
                    {
                        const QVariantMap device = value.toMap();
                        if (!device.value(QStringLiteral("connected")).toBool())
                            continue;
                        now.insert(device.value(QStringLiteral("address")).toString(),
                                   device.value(QStringLiteral("name")).toString());
                    }

                    // The first snapshot is the state at startup, not a change.
                    if (!bluetoothStateInitialised_)
                    {
                        bluetoothStateInitialised_ = true;
                        connectedBluetoothDevices_ = now;
                        return;
                    }

                    if (notifyBluetoothConnections_)
                    {
                        // Disconnects first so a device that reconnects in the
                        // same refresh ends on the more useful "connected".
                        for (auto it = connectedBluetoothDevices_.constBegin();
                             it != connectedBluetoothDevices_.constEnd(); ++it)
                        {
                            if (!now.contains(it.key()))
                                showNotification(
                                    QStringLiteral("Bluetooth: %1 disconnected")
                                        .arg(it.value()));
                        }
                        for (auto it = now.constBegin(); it != now.constEnd(); ++it)
                        {
                            if (!connectedBluetoothDevices_.contains(it.key()))
                                showNotification(
                                    QStringLiteral("Bluetooth: %1 connected")
                                        .arg(it.value()));
                        }
                    }

                    connectedBluetoothDevices_ = now;
                }

                void UIBackend::onBluetoothMediaChanged()
                {
                    if (bluetoothManager_ == nullptr)
                        return;

                    const bool playing = bluetoothManager_->mediaPlaying();
                    if (!mediaStateInitialised_)
                    {
                        mediaStateInitialised_ = true;
                        lastMediaPlaying_ = playing;
                        return;
                    }
                    if (playing == lastMediaPlaying_)
                        return;

                    lastMediaPlaying_ = playing;
                    if (!notifyBluetoothMedia_)
                        return;

                    if (playing)
                    {
                        const QString title =
                            bluetoothManager_->mediaTitle().trimmed();
                        showNotification(title.isEmpty()
                                             ? QStringLiteral("Bluetooth: Playing")
                                             : QStringLiteral("Bluetooth: Playing %1")
                                                   .arg(title));
                    }
                    // A missing player means the phone disconnected; the
                    // disconnect notification already covers that.
                    else if (bluetoothManager_->mediaAvailable())
                    {
                        showNotification(QStringLiteral("Bluetooth: Paused"));
                    }
                }

                void UIBackend::onAndroidAutoStarted()
                {
                    androidAutoActive_ = true;
                    pendingAndroidAutoNotification_.clear();
                    // The UI is hidden from here on; do not leave a line
                    // running behind a screen that cannot show it.
                    notificationTimer_->stop();
                    if (notificationActive_)
                    {
                        notificationActive_ = false;
                        notificationText_.clear();
                        emit notificationChanged();
                    }
                }

                void UIBackend::onAndroidAutoStopped()
                {
                    androidAutoActive_ = false;

                    if (!pendingAndroidAutoNotification_.isEmpty())
                    {
                        const QString pending = pendingAndroidAutoNotification_;
                        pendingAndroidAutoNotification_.clear();
                        showNotification(pending);
                    }
                    else if (notifyAndroidAuto_)
                    {
                        showNotification(
                            QStringLiteral("Android Auto disconnected"));
                    }
                }

                // ========== Action Methods ==========
                void UIBackend::startAndroidAutoUSB()
                {
                    OPENAUTO_LOG(info) << "[UIBackend] Start Android Auto USB requested";
                    emit requestAndroidAuto(true);
                }

                void UIBackend::startAndroidAutoWiFi()
                {
                    OPENAUTO_LOG(info) << "[UIBackend] Start Android Auto WiFi requested";
                    emit requestAndroidAuto(false);
                }

                void UIBackend::openSettings()
                {
                    OPENAUTO_LOG(info) << "[UIBackend] Open settings requested";
                    emit showSettings();
                }

                void UIBackend::openMediaPlayer()
                {
                    OPENAUTO_LOG(info) << "[UIBackend] Open media player requested";
                    emit requestOpenMediaPlayer();
                }

                void UIBackend::toggleDayNight()
                {
                    OPENAUTO_LOG(info) << "[UIBackend] Toggle day/night requested";
                    emit requestToggleDayNight();
                }

                void UIBackend::exitApp()
                {
                    OPENAUTO_LOG(info) << "[UIBackend] Exit app requested";
                    emit exitRequested();
                }

                void UIBackend::goBack()
                {
                    OPENAUTO_LOG(info) << "[UIBackend] Go back requested";
                    emit requestGoBack();
                }

                void UIBackend::saveSettings()
                {
                    OPENAUTO_LOG(info) << "[UIBackend] Save settings requested";
                    if (configuration_)
                        configuration_->save();
                }

                void UIBackend::resetSettings()
                {
                    OPENAUTO_LOG(info) << "[UIBackend] Reset settings requested";
                    if (configuration_)
                    {
                        configuration_->reset();
                        // Reset only mutates the in-memory configuration; persist
                        // it so the change survives a reboot.
                        configuration_->save();
                        emit settingsChanged();
                    }
                }

                void UIBackend::unpairAll()
                {
                    OPENAUTO_LOG(info) << "[UIBackend] Unpair all Bluetooth devices requested";
                    if (bluetoothManager_ != nullptr)
                        bluetoothManager_->unpairAll();
                    else
                        emit requestUnpairAll();
                }

                void UIBackend::setBluetoothPowered(bool value)
                {
                    if (bluetoothManager_ != nullptr)
                        bluetoothManager_->setPowered(value);
                }

                void UIBackend::setBluetoothDiscoverable(bool value)
                {
                    if (bluetoothManager_ != nullptr)
                        bluetoothManager_->setDiscoverable(value);
                }

                void UIBackend::setBluetoothPairable(bool value)
                {
                    if (bluetoothManager_ != nullptr)
                        bluetoothManager_->setPairable(value);
                }

                void UIBackend::setBluetoothAdapterName(const QString &value)
                {
                    if (bluetoothManager_ != nullptr)
                        bluetoothManager_->setAdapterName(value);
                }

                void UIBackend::startBluetoothScan()
                {
                    if (bluetoothManager_ != nullptr)
                        bluetoothManager_->startDiscovery();
                }

                void UIBackend::stopBluetoothScan()
                {
                    if (bluetoothManager_ != nullptr)
                        bluetoothManager_->stopDiscovery();
                }

                void UIBackend::pairBluetoothDevice(const QString &address)
                {
                    if (bluetoothManager_ != nullptr)
                        bluetoothManager_->pairDevice(address);
                }

                void UIBackend::connectBluetoothDevice(const QString &address)
                {
                    if (bluetoothManager_ != nullptr)
                        bluetoothManager_->connectDevice(address);
                }

                void UIBackend::disconnectBluetoothDevice(const QString &address)
                {
                    if (bluetoothManager_ != nullptr)
                        bluetoothManager_->disconnectDevice(address);
                }

                void UIBackend::removeBluetoothDevice(const QString &address)
                {
                    if (bluetoothManager_ != nullptr)
                        bluetoothManager_->removeDevice(address);
                }

                void UIBackend::refreshBluetooth()
                {
                    if (bluetoothManager_ != nullptr)
                        bluetoothManager_->refresh();
                }

                void UIBackend::bluetoothMediaPlayPause()
                {
                    if (bluetoothManager_ != nullptr)
                        bluetoothManager_->mediaPlayPause();
                }

                void UIBackend::bluetoothMediaNext()
                {
                    if (bluetoothManager_ != nullptr)
                        bluetoothManager_->mediaNext();
                }

                void UIBackend::bluetoothMediaPrevious()
                {
                    if (bluetoothManager_ != nullptr)
                        bluetoothManager_->mediaPrevious();
                }

                // ========== Music Control Methods ==========
                void UIBackend::previousTrack()
                {
                    OPENAUTO_LOG(info) << "[UIBackend] Previous track requested";
                    emit requestPreviousTrack();
                }

                void UIBackend::togglePlayPause()
                {
                    OPENAUTO_LOG(info) << "[UIBackend] Toggle play/pause requested";
                    emit requestTogglePlayPause();
                }

                void UIBackend::nextTrack()
                {
                    OPENAUTO_LOG(info) << "[UIBackend] Next track requested";
                    emit requestNextTrack();
                }

                // ========== Status Update Methods ==========
                void UIBackend::setNetworkSSID(const QString &ssid)
                {
                    if (networkSSID_ != ssid)
                    {
                        networkSSID_ = ssid;
                        emit networkChanged();
                    }
                }

                void UIBackend::setBluetoothConnected(bool connected)
                {
                    if (bluetoothConnected_ != connected)
                    {
                        bluetoothConnected_ = connected;
                        emit bluetoothChanged();
                    }
                }

                void UIBackend::setWifiConnected(bool connected)
                {
                    if (wifiConnected_ != connected)
                    {
                        wifiConnected_ = connected;
                        emit networkChanged();
                    }
                }

                void UIBackend::setWifiIP(const QString &ip)
                {
                    if (wifiIP_ != ip)
                    {
                        wifiIP_ = ip;
                        emit networkChanged();
                    }
                }

                void UIBackend::updateUsbVolumes(const QVariantList &volumes)
                {
                    QHash<QString, QString> now;
                    for (const QVariant &value : volumes)
                    {
                        const QVariantMap volume = value.toMap();
                        const QString path = volume.value(QStringLiteral("path")).toString();
                        if (path.isEmpty())
                            continue;
                        QString name = volume.value(QStringLiteral("name")).toString();
                        if (name.isEmpty())
                            name = path;
                        now.insert(path, name);
                    }

                    // Seed on the first call: an already-mounted stick at
                    // startup is not an insertion the user just performed.
                    if (!usbStateInitialised_)
                    {
                        usbStateInitialised_ = true;
                        usbVolumes_ = now;
                        return;
                    }

                    if (notifyUsbDrives_)
                    {
                        for (auto it = usbVolumes_.constBegin();
                             it != usbVolumes_.constEnd(); ++it)
                        {
                            if (!now.contains(it.key()))
                                showNotification(QStringLiteral("USB: %1 removed")
                                                     .arg(it.value()));
                        }
                        for (auto it = now.constBegin(); it != now.constEnd(); ++it)
                        {
                            if (!usbVolumes_.contains(it.key()))
                                showNotification(QStringLiteral("USB: %1 connected")
                                                     .arg(it.value()));
                        }
                    }

                    usbVolumes_ = now;
                }

                // ========== Music Update Methods ==========
                void UIBackend::setTrackTitle(const QString &title)
                {
                    if (trackTitle_ != title)
                    {
                        trackTitle_ = title;
                        emit musicChanged();
                    }
                }

                void UIBackend::setAlbumName(const QString &album)
                {
                    if (albumName_ != album)
                    {
                        albumName_ = album;
                        emit musicChanged();
                    }
                }

                void UIBackend::setArtistName(const QString &artist)
                {
                    if (artistName_ != artist)
                    {
                        artistName_ = artist;
                        emit musicChanged();
                    }
                }

                void UIBackend::setAlbumArtPath(const QString &path)
                {
                    if (albumArtPath_ != path)
                    {
                        albumArtPath_ = path;
                        emit musicChanged();
                    }
                }

                void UIBackend::setIsPlaying(bool playing)
                {
                    if (isPlaying_ != playing)
                    {
                        isPlaying_ = playing;
                        emit musicChanged();
                    }
                }

                // ========== Timer Slots ==========
                void UIBackend::updateClock()
                {
                    // Compute every clock string from one reading so the hour
                    // digits and the AM/PM suffix can never disagree.
                    //
                    // NOTE: Qt only uses a 12-hour clock for "h"/"hh" when the
                    // *same* format string also contains "AP"/"A". Formatting
                    // "h:mm:ss" on its own renders 24-hour digits (this is why
                    // the clock used to read "14:41 PM"). Build the 12-hour
                    // strings explicitly instead.
                    const QDateTime now = QDateTime::currentDateTime();
                    const QTime time = now.time();

                    QString newTime;
                    QString newTimeWithSeconds;
                    QString newAmPm;
                    if (use24HourFormat_)
                    {
                        newTime = time.toString("HH:mm");
                        newTimeWithSeconds = time.toString("HH:mm:ss");
                    }
                    else
                    {
                        int hour12 = time.hour() % 12;
                        if (hour12 == 0)
                            hour12 = 12;
                        const QString minute = QString("%1").arg(time.minute(), 2, 10, QChar('0'));
                        const QString second = QString("%1").arg(time.second(), 2, 10, QChar('0'));
                        newTime = QString("%1:%2").arg(hour12).arg(minute);
                        newTimeWithSeconds = newTime + ":" + second;
                        newAmPm = time.toString("AP");
                    }

                    const bool minuteChanged = currentTime_ != newTime;
                    if (minuteChanged)
                        currentTime_ = newTime;
                    // amPm uses currentTimeChanged as its notify signal, so a
                    // midnight/noon rollover has to be signalled too.
                    const bool amPmChanged = amPm_ != newAmPm;
                    amPm_ = newAmPm;
                    // The home clock shows seconds, so refresh it on every
                    // one-second tick instead of waiting for the minute to change.
                    timeWithSeconds_ = newTimeWithSeconds;
                    if (minuteChanged || amPmChanged)
                        emit currentTimeChanged();
                    emit currentTimeWithSecondsChanged();

                    // While the phone is playing, the progress bar interpolates
                    // its position locally; repaint it on the one-second tick.
                    if (bluetoothManager_ != nullptr && bluetoothManager_->mediaPlaying())
                        emit bluetoothMediaChanged();
                }

                void UIBackend::updateSystemInfo()
                {
                    // Memory. sysinfo reports values in mem_unit-sized blocks.
                    struct sysinfo info;
                    if (sysinfo(&info) == 0)
                    {
                        const quint64 unit = info.mem_unit ? info.mem_unit : 1;
                        const quint64 totalBytes = static_cast<quint64>(info.totalram) * unit;
                        const quint64 freeBytes = static_cast<quint64>(info.freeram) * unit;
                        const quint64 totalMB = totalBytes / 1024 / 1024;
                        const quint64 freeMB = freeBytes / 1024 / 1024;
                        freeMemory_ = QString::number(freeMB) + " MB";
                        usedMemory_ = QString::number(totalMB - freeMB) + " MB";

                        const quint64 seconds = info.uptime;
                        const quint64 days = seconds / 86400;
                        const quint64 hours = (seconds % 86400) / 3600;
                        const quint64 minutes = (seconds % 3600) / 60;
                        if (days > 0)
                            uptime_ = QString("%1d %2h %3m").arg(days).arg(hours).arg(minutes);
                        else if (hours > 0)
                            uptime_ = QString("%1h %2m").arg(hours).arg(minutes);
                        else
                            uptime_ = QString("%1m").arg(minutes);
                    }

                    // CPU load, derived from the delta between two /proc/stat
                    // samples. The first call only seeds the counters.
                    QFile statFile("/proc/stat");
                    if (statFile.open(QIODevice::ReadOnly))
                    {
                        const QByteArray line = statFile.readLine();
                        statFile.close();
                        const QList<QByteArray> fields = line.simplified().split(' ');
                        if (fields.size() >= 5 && fields.at(0) == "cpu")
                        {
                            quint64 total = 0;
                            for (int i = 1; i < fields.size(); ++i)
                                total += fields.at(i).toULongLong();
                            const quint64 idle = fields.at(4).toULongLong();
                            if (prevCpuTotal_ > 0 && total > prevCpuTotal_)
                            {
                                const quint64 deltaTotal = total - prevCpuTotal_;
                                const quint64 deltaIdle = idle - prevCpuIdle_;
                                const int percent = static_cast<int>(
                                    (100.0 * (deltaTotal - deltaIdle)) / deltaTotal + 0.5);
                                cpuUsage_ = QString::number(percent) + "%";
                            }
                            else if (cpuUsage_ == "N/A")
                            {
                                cpuUsage_ = "0%";
                            }
                            prevCpuTotal_ = total;
                            prevCpuIdle_ = idle;
                        }
                    }

                    // CPU frequency
                    QFile freqFile("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_cur_freq");
                    if (freqFile.open(QIODevice::ReadOnly))
                    {
                        QString freqStr = QString::fromUtf8(freqFile.readAll()).trimmed();
                        int freqKHz = freqStr.toInt();
                        cpuFrequency_ = QString::number(freqKHz / 1000) + " MHz";
                        freqFile.close();
                    }

                    // CPU temperature
                    QFile tempFile("/sys/class/thermal/thermal_zone0/temp");
                    if (tempFile.open(QIODevice::ReadOnly))
                    {
                        QString tempStr = QString::fromUtf8(tempFile.readAll()).trimmed();
                        int tempMilliC = tempStr.toInt();
                        cpuTemperature_ = QString::number(tempMilliC / 1000) + " °C";
                        tempFile.close();
                    }

                    // Network status polling
                    QString newConnectionType = "Not Connected";
                    QString newIP = "N/A";
                    QString newSSID = "";
                    bool newWifiConnected = false;

                    // Check eth0 first
                    QNetworkInterface eth0 = QNetworkInterface::interfaceFromName("eth0");
                    if (eth0.isValid() && (eth0.flags() & QNetworkInterface::IsUp) && (eth0.flags() & QNetworkInterface::IsRunning))
                    {
                        const auto entries = eth0.addressEntries();
                        for (const auto &entry : entries)
                        {
                            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && !entry.ip().isLoopback())
                            {
                                newConnectionType = "Ethernet";
                                newIP = entry.ip().toString();
                                break;
                            }
                        }
                    }

                    // Check wlan0
                    QNetworkInterface wlan0 = QNetworkInterface::interfaceFromName("wlan0");
                    if (wlan0.isValid() && (wlan0.flags() & QNetworkInterface::IsUp) && (wlan0.flags() & QNetworkInterface::IsRunning))
                    {
                        const auto entries = wlan0.addressEntries();
                        for (const auto &entry : entries)
                        {
                            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && !entry.ip().isLoopback())
                            {
                                if (newConnectionType == "Not Connected")
                                {
                                    newConnectionType = "WiFi";
                                    newIP = entry.ip().toString();
                                }
                                else
                                {
                                    newConnectionType = "Ethernet + WiFi";
                                }
                                newWifiConnected = true;
                                break;
                            }
                        }

                        // Try to read WiFi SSID
                        QFile ssidFile("/tmp/wifi_ssid");
                        if (ssidFile.open(QIODevice::ReadOnly))
                        {
                            newSSID = QString::fromUtf8(ssidFile.readAll()).trimmed();
                            ssidFile.close();
                        }
                        if (newSSID.isEmpty())
                        {
                            QProcess iwgetid;
                            iwgetid.start("iwgetid", QStringList() << "-r");
                            if (iwgetid.waitForFinished(500))
                                newSSID = QString::fromUtf8(iwgetid.readAllStandardOutput()).trimmed();
                        }
                    }

                    bool networkChanged = false;
                    if (networkConnectionType_ != newConnectionType)
                    {
                        networkConnectionType_ = newConnectionType;
                        networkChanged = true;
                    }
                    if (wifiIP_ != newIP)
                    {
                        wifiIP_ = newIP;
                        networkChanged = true;
                    }
                    if (networkSSID_ != newSSID)
                    {
                        networkSSID_ = newSSID;
                        networkChanged = true;
                    }
                    if (wifiConnected_ != newWifiConnected)
                    {
                        wifiConnected_ = newWifiConnected;
                        networkChanged = true;
                    }

                    emit systemInfoChanged();
                    // debugInfo aggregates the readings above, but it has its
                    // own notify signal so the live FPS timer can refresh the
                    // header without resetting the diagnostics model.
                    emit debugInfoChanged();
                    if (networkChanged)
                        emit this->networkChanged();
                }

                void UIBackend::updateFps()
                {
                    const qint64 now = QDateTime::currentMSecsSinceEpoch();
                    const quint64 uiFrames = common::FrameCounter::instance().uiFrames();
                    const quint64 videoFrames = common::FrameCounter::instance().videoFrames();

                    const qint64 elapsedMs = now - prevFpsSampleMs_;
                    if (prevFpsSampleMs_ > 0 && elapsedMs > 0)
                    {
                        const double seconds = static_cast<double>(elapsedMs) / 1000.0;
                        const int uiFps = qRound(static_cast<double>(uiFrames - prevUiFrames_) / seconds);
                        const int aaFps = qRound(static_cast<double>(videoFrames - prevVideoFrames_) / seconds);

                        if (uiFps != uiFps_ || aaFps != aaFps_)
                        {
                            uiFps_ = uiFps;
                            aaFps_ = aaFps;
                            emit fpsChanged();
                            emit debugInfoChanged();
                        }
                    }

                    prevFpsSampleMs_ = now;
                    prevUiFrames_ = uiFrames;
                    prevVideoFrames_ = videoFrames;
                }

                void UIBackend::refreshDiagnostics()
                {
                    buildDiagnosticItems();
                    // Own signal: the 5-second system tick must not reset the
                    // Repeater and throw away the user's scroll position.
                    emit diagnosticItemsChanged();
                    emit systemInfoChanged();
                }

                // Builds the grouped snapshot shown in Settings -> Debug. This is
                // deliberately a pull, not part of the 5-second timer: rebuilding
                // the model would reset the Flickable and the remote focus list
                // while someone is reading it.
                void UIBackend::buildDiagnosticItems()
                {
                    QVariantList items;

                    // ---------- Build ----------
                    addDiagnosticHeader(items, "Build");
                    addDiagnosticRow(items, "Version", versionString());
                    addDiagnosticRow(items, "Build date", buildDate());
                    addDiagnosticRow(items, "Qt runtime", QString::fromLatin1(qVersion()));
                    addDiagnosticRow(items, "Qt headers", QString::fromLatin1(QT_VERSION_STR));
                    addDiagnosticRow(items, "Compiler", QString::fromLatin1(__VERSION__));
                    addDiagnosticRow(items, "Android Auto",
                                     androidAutoActive_ ? "Projecting" : "Idle");
                    addDiagnosticRow(items, "Performance mode",
                                     performanceMode_ ? "on (animations off)" : "off");

                    // ---------- System ----------
                    addDiagnosticHeader(items, "System");

                    QString board = readSystemFile("/proc/device-tree/model");
                    if (board.isEmpty())
                        board = QSysInfo::prettyProductName();
                    addDiagnosticRow(items, "Board", board);
                    addDiagnosticRow(items, "Kernel",
                                     QSysInfo::kernelType() + " " + QSysInfo::kernelVersion());
                    addDiagnosticRow(items, "Architecture", QSysInfo::currentCpuArchitecture());
                    addDiagnosticRow(items, "Hostname", QSysInfo::machineHostName());

                    QString cpuModel = firstProcValue("/proc/cpuinfo", "model name");
                    if (cpuModel.isEmpty())
                        cpuModel = firstProcValue("/proc/cpuinfo", "Hardware");
                    if (cpuModel.isEmpty())
                        cpuModel = firstProcValue("/proc/cpuinfo", "Processor");
                    addDiagnosticRow(items, "CPU", cpuModel);
                    addDiagnosticRow(items, "Cores", QString::number(QThread::idealThreadCount()));
                    addDiagnosticRow(items, "Governor",
                                     readSystemFile("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"));

                    struct sysinfo memInfo;
                    if (sysinfo(&memInfo) == 0)
                    {
                        const quint64 unit = memInfo.mem_unit ? memInfo.mem_unit : 1;
                        addDiagnosticRow(items, "RAM total",
                                         formatBytes(static_cast<quint64>(memInfo.totalram) * unit));
                    }

                    addDiagnosticRow(items, "Load average",
                                     readSystemFile("/proc/loadavg").section(' ', 0, 2));

                    const qint64 appSeconds = QDateTime::currentSecsSinceEpoch() - appStartSecs_;
                    addDiagnosticRow(items, "App uptime",
                                     formatDuration(appSeconds > 0 ? appSeconds : 0));

                    addDiagnosticNote(items, "Kernel cmdline", readSystemFile("/proc/cmdline"));

                    QString overlays;
                    const QStringList armbianEnv =
                        readSystemFile("/boot/armbianEnv.txt").split('\n');
                    for (const QString &line : armbianEnv)
                    {
                        if (line.startsWith("overlays=") || line.startsWith("user_overlays="))
                            overlays += (overlays.isEmpty() ? "" : "\n") + line;
                    }
                    addDiagnosticNote(items, "Armbian overlays",
                                      overlays.isEmpty() ? "not found" : overlays);

                    // ---------- Display / GPU ----------
                    addDiagnosticHeader(items, "Display / GPU");
                    if (QScreen *screen = QGuiApplication::primaryScreen())
                    {
                        addDiagnosticRow(items, "Resolution",
                                         QString("%1x%2")
                                             .arg(screen->geometry().width())
                                             .arg(screen->geometry().height()));
                        addDiagnosticRow(items, "Refresh rate",
                                         QString::number(screen->refreshRate(), 'f', 1) + " Hz");
                        addDiagnosticRow(items, "Pixel ratio",
                                         QString::number(screen->devicePixelRatio(), 'f', 2));
                        addDiagnosticRow(items, "Physical size",
                                         QString("%1 x %2 mm")
                                             .arg(screen->physicalSize().width(), 0, 'f', 0)
                                             .arg(screen->physicalSize().height(), 0, 'f', 0));
                        addDiagnosticRow(items, "Connector", screen->name());
                    }

                    addDiagnosticRow(items, "Qt platform", environmentValue("QT_QPA_PLATFORM"));
                    addDiagnosticRow(items, "EGLFS integration",
                                     environmentValue("QT_QPA_EGLFS_INTEGRATION"));
                    addDiagnosticRow(items, "KMS atomic",
                                     environmentValue("QT_QPA_EGLFS_KMS_ATOMIC"));
                    addDiagnosticRow(items, "KMS config",
                                     environmentValue("QT_QPA_EGLFS_KMS_CONFIG"));
                    addDiagnosticRow(items, "DRM driver", drmDriverName());

                    const QString drmVendor =
                        readSystemFile("/sys/class/drm/card0/device/vendor");
                    const QString drmDevice =
                        readSystemFile("/sys/class/drm/card0/device/device");
                    addDiagnosticRow(items, "DRM ID",
                                     (drmVendor.isEmpty() && drmDevice.isEmpty())
                                         ? QString()
                                         : drmVendor + ":" + drmDevice);

                    QStringList drmNodes;
                    const QStringList drmEntries = QDir("/dev/dri").entryList(
                        QDir::AllEntries | QDir::System | QDir::NoDotAndDotDot);
                    for (const QString &entry : drmEntries)
                        drmNodes << entry;
                    addDiagnosticNote(items, "DRM nodes", drmNodes.join(", "));
                    addDiagnosticRow(items, "Render node",
                                     QFileInfo::exists("/dev/dri/renderD128") ? "present"
                                                                              : "missing");
                    addDiagnosticRow(items, "Video config",
                                     videoResolution() + " @ " +
                                         QString::number(videoFPS()) + " fps");

                    // ---------- Video ----------
#ifdef USE_FFMPEG_DRM
                    addDiagnosticHeader(items, "Video");
                    addDiagnosticRow(items, "FFmpeg", QString::fromLatin1(av_version_info()));
                    addDiagnosticRow(items, "h264_v4l2request",
                                     avcodec_find_decoder_by_name("h264_v4l2request") != nullptr
                                         ? "available"
                                         : "missing");

                    QStringList hwDevices;
                    AVHWDeviceType type = AV_HWDEVICE_TYPE_NONE;
                    while ((type = av_hwdevice_iterate_types(type)) != AV_HWDEVICE_TYPE_NONE)
                    {
                        const char *name = av_hwdevice_get_type_name(type);
                        if (name != nullptr)
                            hwDevices << QString::fromLatin1(name);
                    }
                    addDiagnosticNote(items, "FFmpeg hw devices", hwDevices.join(", "));
#else
                    addDiagnosticHeader(items, "Video");
                    addDiagnosticRow(items, "FFmpeg DRM", "not built in");
#endif

                    // ---------- Audio ----------
                    addDiagnosticHeader(items, "Audio");
                    addDiagnosticRow(items, "Output", audioOutputDevice());
                    addDiagnosticRow(items, "Input", audioInputDevice());
                    addDiagnosticRow(items, "Volume", QString::number(volume_) + "%");
                    addDiagnosticNote(items, "ALSA cards", readSystemFile("/proc/asound/cards"));

                    // ---------- Network ----------
                    addDiagnosticHeader(items, "Network");
                    addDiagnosticRow(items, "Connection", networkConnectionType_);
                    addDiagnosticRow(items, "SSID", networkSSID_);
                    addDiagnosticRow(items, "IPv4", wifiIP_);
                    addDiagnosticRow(items, "Hotspot", hotspotEnabled_ ? "on" : "off");

                    QStringList interfaces;
                    const auto allInterfaces = QNetworkInterface::allInterfaces();
                    for (const QNetworkInterface &iface : allInterfaces)
                    {
                        if (iface.flags().testFlag(QNetworkInterface::IsLoopBack))
                            continue;

                        QString address;
                        const auto entries = iface.addressEntries();
                        for (const QNetworkAddressEntry &entry : entries)
                        {
                            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol &&
                                !entry.ip().isLoopback())
                            {
                                address = entry.ip().toString() + "/" +
                                          QString::number(entry.prefixLength());
                                break;
                            }
                        }
                        if (address.isEmpty())
                            continue;

                        interfaces << QString("%1  %2  %3  %4")
                                          .arg(iface.name())
                                          .arg(address)
                                          .arg(iface.flags().testFlag(QNetworkInterface::IsUp)
                                                   ? "up"
                                                   : "down")
                                          .arg(iface.hardwareAddress());
                    }
                    addDiagnosticNote(items, "Interfaces", interfaces.join("\n"));

                    const QString wifiDriver = driverForInterface("wlan0");
                    addDiagnosticRow(items, "WiFi driver",
                                     wifiDriver.isEmpty() ? "not present" : wifiDriver);
                    const QString ethDriver = driverForInterface("eth0");
                    addDiagnosticRow(items, "Ethernet driver",
                                     ethDriver.isEmpty() ? "not present" : ethDriver);

                    // ---------- Bluetooth ----------
                    addDiagnosticHeader(items, "Bluetooth");
                    addDiagnosticRow(items, "Adapter", bluetoothAdapter());
                    addDiagnosticRow(items, "Address", bluetoothAddress());
                    addDiagnosticRow(items, "Powered", bluetoothPowered() ? "yes" : "no");
                    addDiagnosticRow(items, "Connected", bluetoothConnected_ ? "yes" : "no");
                    addDiagnosticRow(items, "Discoverable",
                                     bluetoothDiscoverable() ? "yes" : "no");
                    addDiagnosticRow(items, "Pairable", bluetoothPairable() ? "yes" : "no");
                    addDiagnosticRow(items, "Scanning", bluetoothScanning() ? "yes" : "no");
                    addDiagnosticRow(items, "Paired devices",
                                     QString::number(bluetoothPairedDevices().size()));
                    addDiagnosticRow(items, "Status", bluetoothStatusMessage());

                    // ---------- Storage ----------
                    addDiagnosticHeader(items, "Storage");
                    const QStorageInfo root("/");
                    if (root.isValid())
                    {
                        addDiagnosticRow(
                            items, "Root used",
                            formatBytes(static_cast<quint64>(
                                qMax<qint64>(0, root.bytesTotal() - root.bytesAvailable()))) +
                                " / " + formatBytes(static_cast<quint64>(root.bytesTotal())));
                        addDiagnosticRow(items, "Root free",
                                         formatBytes(static_cast<quint64>(root.bytesAvailable())));
                    }

                    QStringList usbMounts;
                    const auto volumes = QStorageInfo::mountedVolumes();
                    for (const QStorageInfo &volume : volumes)
                    {
                        if (!volume.isValid() || !volume.isReady())
                            continue;
                        const QString path = volume.rootPath();
                        if (!path.startsWith("/media") && !path.startsWith("/run/media"))
                            continue;
                        usbMounts << QString("%1  %2 free of %3")
                                         .arg(path)
                                         .arg(formatBytes(static_cast<quint64>(
                                             volume.bytesAvailable())))
                                         .arg(formatBytes(static_cast<quint64>(
                                             volume.bytesTotal())));
                    }
                    addDiagnosticRow(items, "USB volumes", QString::number(usbMounts.size()));
                    if (!usbMounts.isEmpty())
                        addDiagnosticNote(items, "USB mounts", usbMounts.join("\n"));

                    // ---------- Hardware ----------
                    addDiagnosticHeader(items, "Hardware");
                    addDiagnosticRow(items, "IR receiver",
                                     QFileInfo::exists("/dev/lirc0") ? "present (/dev/lirc0)"
                                                                    : "missing");
                    QString irName;
                    const QStringList rcUevent =
                        readSystemFile("/sys/class/rc/rc0/uevent").split('\n');
                    for (const QString &line : rcUevent)
                    {
                        if (line.startsWith("NAME="))
                        {
                            irName = line.mid(5);
                            break;
                        }
                    }
                    addDiagnosticRow(items, "IR device", irName);
                    addDiagnosticRow(items, "Thermal sensor",
                                     QFileInfo::exists("/sys/class/thermal/thermal_zone0/temp")
                                         ? "present"
                                         : "missing");

                    // ---------- Configuration ----------
                    addDiagnosticHeader(items, "Configuration");
                    const QFileInfo configFile("openauto.ini");
                    addDiagnosticRow(items, "Config file", configFile.absoluteFilePath());
                    addDiagnosticRow(items, "Config exists", configFile.exists() ? "yes" : "no");
                    if (configFile.exists())
                    {
                        addDiagnosticRow(items, "Config modified",
                                         configFile.lastModified().toString(
                                             "yyyy-MM-dd HH:mm:ss"));
                    }
                    const QFileInfo logConfig("openauto-logs.ini");
                    addDiagnosticRow(items, "Log config",
                                     logConfig.exists() ? logConfig.absoluteFilePath()
                                                        : "not present");
                    addDiagnosticRow(items, "Service log", "journalctl -u openauto-app");

                    diagnosticItems_ = items;
                }

                void UIBackend::enumerateAudioDevices()
                {
                    audioOutputDevices_.clear();
                    audioInputDevices_.clear();
                    audioOutputDevices_ << "Default";
                    audioInputDevices_ << "Default";

                    // Parse aplay -l for output devices
                    QProcess aplay;
                    aplay.start("aplay", QStringList() << "-l");
                    if (aplay.waitForFinished(2000))
                    {
                        QString output = QString::fromUtf8(aplay.readAllStandardOutput());
                        const QStringList lines = output.split('\n');
                        for (const QString &line : lines)
                        {
                            if (line.startsWith("card "))
                            {
                                // Extract "card N: NAME [DESC], device M: ..."
                                int colonPos = line.indexOf(':');
                                int commaPos = line.indexOf(',');
                                if (colonPos > 0 && commaPos > colonPos)
                                {
                                    QString cardName = line.mid(colonPos + 2, commaPos - colonPos - 2).trimmed();
                                    if (!audioOutputDevices_.contains(cardName))
                                        audioOutputDevices_ << cardName;
                                }
                            }
                        }
                    }

                    // Parse arecord -l for input devices
                    QProcess arecord;
                    arecord.start("arecord", QStringList() << "-l");
                    if (arecord.waitForFinished(2000))
                    {
                        QString output = QString::fromUtf8(arecord.readAllStandardOutput());
                        const QStringList lines = output.split('\n');
                        for (const QString &line : lines)
                        {
                            if (line.startsWith("card "))
                            {
                                int colonPos = line.indexOf(':');
                                int commaPos = line.indexOf(',');
                                if (colonPos > 0 && commaPos > colonPos)
                                {
                                    QString cardName = line.mid(colonPos + 2, commaPos - colonPos - 2).trimmed();
                                    if (!audioInputDevices_.contains(cardName))
                                        audioInputDevices_ << cardName;
                                }
                            }
                        }
                    }

                    OPENAUTO_LOG(info) << "[UIBackend] Found " << audioOutputDevices_.size() << " output devices, " << audioInputDevices_.size() << " input devices";
                    emit audioDevicesChanged();
                }

            } // namespace ui
        } // namespace autoapp
    } // namespace openauto
} // namespace f1x
