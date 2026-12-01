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

#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QHash>
#include <memory>
#include <f1x/openauto/autoapp/Configuration/IConfiguration.hpp>

namespace f1x
{
    namespace openauto
    {
        namespace autoapp
        {
            namespace bluetooth
            {
                class BluetoothManager;
            }

            namespace ui
            {

                /**
                 * @brief UIBackend - Bridge between QML UI and C++ backend
                 *
                 * Exposes properties and methods to QML for the Automotive HMI interface.
                 * Handles clock updates, system status, and UI actions.
                 */
                class UIBackend : public QObject
                {
                    Q_OBJECT

                    // ========== Clock/Time Properties ==========
                    Q_PROPERTY(QString currentTime READ currentTime NOTIFY currentTimeChanged)
                    Q_PROPERTY(QString currentTimeWithSeconds READ currentTimeWithSeconds NOTIFY currentTimeWithSecondsChanged)
                    Q_PROPERTY(QString currentDate READ currentDate NOTIFY currentTimeChanged)
                    Q_PROPERTY(QString amPm READ amPm NOTIFY currentTimeChanged)
                    Q_PROPERTY(bool use24HourFormat READ use24HourFormat WRITE setUse24HourFormat NOTIFY use24HourFormatChanged)

                    // ========== Network/Status Properties ==========
                    Q_PROPERTY(QString networkSSID READ networkSSID NOTIFY networkChanged)
                    Q_PROPERTY(QString networkConnectionType READ networkConnectionType NOTIFY networkChanged)
                    Q_PROPERTY(bool bluetoothConnected READ bluetoothConnected NOTIFY bluetoothChanged)
                    Q_PROPERTY(bool wifiConnected READ wifiConnected NOTIFY networkChanged)
                    Q_PROPERTY(QString wifiIP READ wifiIP NOTIFY networkChanged)

                    // ========== General Settings ==========
                    Q_PROPERTY(bool showClock READ showClock WRITE setShowClock NOTIFY settingsChanged)
                    Q_PROPERTY(bool showBigClock READ showBigClock WRITE setShowBigClock NOTIFY settingsChanged)
                    Q_PROPERTY(bool showCursor READ showCursor WRITE setShowCursor NOTIFY settingsChanged)
                    Q_PROPERTY(bool hideWarning READ hideWarning WRITE setHideWarning NOTIFY settingsChanged)
                    Q_PROPERTY(bool hideMenuToggle READ hideMenuToggle WRITE setHideMenuToggle NOTIFY settingsChanged)
                    Q_PROPERTY(bool showNetworkinfo READ showNetworkinfo WRITE setShowNetworkinfo NOTIFY settingsChanged)
                    Q_PROPERTY(bool showLux READ showLux WRITE setShowLux NOTIFY settingsChanged)
                    Q_PROPERTY(int alphaTrans READ alphaTrans WRITE setAlphaTrans NOTIFY settingsChanged)
                    Q_PROPERTY(bool leftHandDrive READ leftHandDrive WRITE setLeftHandDrive NOTIFY settingsChanged)

                    // ========== Video Settings ==========
                    Q_PROPERTY(QString videoResolution READ videoResolution NOTIFY videoResolutionChanged)
                    Q_PROPERTY(int videoFPS READ videoFPS WRITE setVideoFPS NOTIFY settingsChanged)
                    Q_PROPERTY(int screenDPI READ screenDPI WRITE setScreenDPI NOTIFY settingsChanged)
                    Q_PROPERTY(int videoMarginWidth READ videoMarginWidth NOTIFY settingsChanged)
                    Q_PROPERTY(int videoMarginHeight READ videoMarginHeight NOTIFY settingsChanged)
                    Q_PROPERTY(int omxLayerIndex READ omxLayerIndex NOTIFY settingsChanged)

                    // ========== Audio Settings ==========
                    Q_PROPERTY(QString audioOutputDevice READ audioOutputDevice NOTIFY settingsChanged)
                    Q_PROPERTY(QString audioInputDevice READ audioInputDevice NOTIFY settingsChanged)
                    Q_PROPERTY(QStringList audioOutputDevices READ audioOutputDevices NOTIFY audioDevicesChanged)
                    Q_PROPERTY(QStringList audioInputDevices READ audioInputDevices NOTIFY audioDevicesChanged)
                    Q_PROPERTY(bool musicChannelEnabled READ musicChannelEnabled WRITE setMusicChannelEnabled NOTIFY settingsChanged)
                    Q_PROPERTY(bool guidanceChannelEnabled READ guidanceChannelEnabled WRITE setGuidanceChannelEnabled NOTIFY settingsChanged)
                    Q_PROPERTY(bool telephonyChannelEnabled READ telephonyChannelEnabled WRITE setTelephonyChannelEnabled NOTIFY settingsChanged)
                    Q_PROPERTY(int volume READ volume WRITE setVolume NOTIFY volumeChanged)

                    // ========== Input Settings ==========
                    Q_PROPERTY(bool touchscreenEnabled READ touchscreenEnabled WRITE setTouchscreenEnabled NOTIFY settingsChanged)
                    Q_PROPERTY(bool playerButtonControl READ playerButtonControl WRITE setPlayerButtonControl NOTIFY settingsChanged)
                    Q_PROPERTY(QStringList enabledButtonCodes READ enabledButtonCodes NOTIFY settingsChanged)

                    // ========== Bluetooth Settings ==========
                    Q_PROPERTY(QString bluetoothAdapter READ bluetoothAdapter NOTIFY settingsChanged)
                    Q_PROPERTY(bool bluetoothAutoPair READ bluetoothAutoPair WRITE setBluetoothAutoPair NOTIFY settingsChanged)
                    Q_PROPERTY(bool bluetoothAvailable READ bluetoothAvailable NOTIFY bluetoothChanged)
                    Q_PROPERTY(bool bluetoothPowered READ bluetoothPowered NOTIFY bluetoothChanged)
                    Q_PROPERTY(bool bluetoothDiscoverable READ bluetoothDiscoverable NOTIFY bluetoothChanged)
                    Q_PROPERTY(bool bluetoothPairable READ bluetoothPairable NOTIFY bluetoothChanged)
                    Q_PROPERTY(bool bluetoothScanning READ bluetoothScanning NOTIFY bluetoothChanged)
                    Q_PROPERTY(QString bluetoothName READ bluetoothName NOTIFY bluetoothChanged)
                    Q_PROPERTY(QString bluetoothAddress READ bluetoothAddress NOTIFY bluetoothChanged)
                    Q_PROPERTY(QString bluetoothStatusMessage READ bluetoothStatusMessage NOTIFY bluetoothChanged)
                    Q_PROPERTY(QVariantList bluetoothPairedDevices READ bluetoothPairedDevices NOTIFY bluetoothChanged)
                    Q_PROPERTY(QVariantList bluetoothDiscoveredDevices READ bluetoothDiscoveredDevices NOTIFY bluetoothChanged)

                    // ========== Bluetooth Media (AVRCP) ==========
                    Q_PROPERTY(bool bluetoothMediaAvailable READ bluetoothMediaAvailable NOTIFY bluetoothMediaChanged)
                    Q_PROPERTY(QString bluetoothMediaTitle READ bluetoothMediaTitle NOTIFY bluetoothMediaChanged)
                    Q_PROPERTY(QString bluetoothMediaArtist READ bluetoothMediaArtist NOTIFY bluetoothMediaChanged)
                    Q_PROPERTY(QString bluetoothMediaAlbum READ bluetoothMediaAlbum NOTIFY bluetoothMediaChanged)
                    Q_PROPERTY(QString bluetoothMediaArtUrl READ bluetoothMediaArtUrl NOTIFY bluetoothMediaChanged)
                    Q_PROPERTY(bool bluetoothMediaPlaying READ bluetoothMediaPlaying NOTIFY bluetoothMediaChanged)
                    Q_PROPERTY(int bluetoothMediaPosition READ bluetoothMediaPosition NOTIFY bluetoothMediaChanged)
                    Q_PROPERTY(int bluetoothMediaDuration READ bluetoothMediaDuration NOTIFY bluetoothMediaChanged)

                    // ========== WiFi Settings ==========
                    Q_PROPERTY(bool wirelessProjectionEnabled READ wirelessProjectionEnabled WRITE setWirelessProjectionEnabled NOTIFY settingsChanged)
                    Q_PROPERTY(bool hotspotEnabled READ hotspotEnabled WRITE setHotspotEnabled NOTIFY settingsChanged)

                    // ========== System Info (read-only, updated by timer) ==========
                    Q_PROPERTY(QString freeMemory READ freeMemory NOTIFY systemInfoChanged)
                    Q_PROPERTY(QString usedMemory READ usedMemory NOTIFY systemInfoChanged)
                    Q_PROPERTY(QString cpuFrequency READ cpuFrequency NOTIFY systemInfoChanged)
                    Q_PROPERTY(QString cpuTemperature READ cpuTemperature NOTIFY systemInfoChanged)
                    Q_PROPERTY(QString cpuUsage READ cpuUsage NOTIFY systemInfoChanged)
                    Q_PROPERTY(QString uptime READ uptime NOTIFY systemInfoChanged)
                    // Compact one-line summary for the top-right debug readout.
                    // Empty when debug mode is off so pages can simply append it.
                    Q_PROPERTY(QString debugInfo READ debugInfo NOTIFY debugInfoChanged)
                    // Live frame rates: Qt UI swaps and presented AA video frames.
                    Q_PROPERTY(int uiFps READ uiFps NOTIFY fpsChanged)
                    Q_PROPERTY(int aaFps READ aaFps NOTIFY fpsChanged)
                    // Grouped rows for Settings -> Debug: {kind, label, value/text}.
                    Q_PROPERTY(QVariantList diagnosticItems READ diagnosticItems NOTIFY diagnosticItemsChanged)
                    Q_PROPERTY(int disconnectTimeout READ disconnectTimeout WRITE setDisconnectTimeout NOTIFY settingsChanged)
                    Q_PROPERTY(int shutdownTimeout READ shutdownTimeout WRITE setShutdownTimeout NOTIFY settingsChanged)
                    Q_PROPERTY(bool disableShutdown READ disableShutdown WRITE setDisableShutdown NOTIFY settingsChanged)
                    Q_PROPERTY(bool disableScreenOff READ disableScreenOff WRITE setDisableScreenOff NOTIFY settingsChanged)
                    Q_PROPERTY(bool debugMode READ debugMode WRITE setDebugMode NOTIFY settingsChanged)
                    Q_PROPERTY(bool performanceMode READ performanceMode WRITE setPerformanceMode NOTIFY settingsChanged)

                    // ========== System Notifications ==========
                    // One line of text shown in the page's top-right corner for
                    // a few seconds, replacing the clock there while it lasts.
                    Q_PROPERTY(QString notificationText READ notificationText NOTIFY notificationChanged)
                    Q_PROPERTY(bool notificationActive READ notificationActive NOTIFY notificationChanged)
                    Q_PROPERTY(bool notifyBluetoothConnections READ notifyBluetoothConnections WRITE setNotifyBluetoothConnections NOTIFY settingsChanged)
                    Q_PROPERTY(bool notifyBluetoothMedia READ notifyBluetoothMedia WRITE setNotifyBluetoothMedia NOTIFY settingsChanged)
                    Q_PROPERTY(bool notifyUsbDrives READ notifyUsbDrives WRITE setNotifyUsbDrives NOTIFY settingsChanged)
                    Q_PROPERTY(bool notifyAndroidAuto READ notifyAndroidAuto WRITE setNotifyAndroidAuto NOTIFY settingsChanged)
                    Q_PROPERTY(int notificationDuration READ notificationDuration WRITE setNotificationDuration NOTIFY settingsChanged)
                    Q_PROPERTY(bool notifyQueueDuringAndroidAuto READ notifyQueueDuringAndroidAuto WRITE setNotifyQueueDuringAndroidAuto NOTIFY settingsChanged)

                    // ========== About Info ==========
                    Q_PROPERTY(QString versionString READ versionString CONSTANT)
                    Q_PROPERTY(QString buildDate READ buildDate CONSTANT)
                    Q_PROPERTY(QString qtVersion READ qtVersion CONSTANT)

                    // ========== Music Player ==========
                    Q_PROPERTY(QString trackTitle READ trackTitle NOTIFY musicChanged)
                    Q_PROPERTY(QString albumName READ albumName NOTIFY musicChanged)
                    Q_PROPERTY(QString artistName READ artistName NOTIFY musicChanged)
                    Q_PROPERTY(QString albumArtPath READ albumArtPath NOTIFY musicChanged)
                    Q_PROPERTY(bool isPlaying READ isPlaying NOTIFY musicChanged)

                public:
                    explicit UIBackend(configuration::IConfiguration::Pointer configuration,
                                       bluetooth::BluetoothManager *bluetoothManager = nullptr,
                                       QObject *parent = nullptr);
                    ~UIBackend() override;

                    // ========== Clock/Time Getters ==========
                    QString currentTime() const;
                    QString currentTimeWithSeconds() const;
                    QString currentDate() const;
                    QString amPm() const;
                    bool use24HourFormat() const;

                    // ========== Network/Status Getters ==========
                    QString networkSSID() const;
                    QString networkConnectionType() const;
                    bool bluetoothConnected() const;
                    bool wifiConnected() const;
                    QString wifiIP() const;

                    // ========== General Settings Getters ==========
                    bool showClock() const;
                    bool showBigClock() const;
                    bool showCursor() const;
                    bool hideWarning() const;
                    bool hideMenuToggle() const;
                    bool showNetworkinfo() const;
                    bool showLux() const;
                    int alphaTrans() const;
                    bool leftHandDrive() const;

                    // ========== Video Settings Getters ==========
                    QString videoResolution() const;
                    int videoFPS() const;
                    int screenDPI() const;
                    int videoMarginWidth() const;
                    int videoMarginHeight() const;
                    int omxLayerIndex() const;

                    // ========== Audio Settings Getters ==========
                    QString audioOutputDevice() const;
                    QString audioInputDevice() const;
                    QStringList audioOutputDevices() const;
                    QStringList audioInputDevices() const;
                    bool musicChannelEnabled() const;
                    bool guidanceChannelEnabled() const;
                    bool telephonyChannelEnabled() const;
                    int volume() const;

                    // ========== Input Settings Getters ==========
                    bool touchscreenEnabled() const;
                    bool playerButtonControl() const;
                    QStringList enabledButtonCodes() const;

                    // ========== Bluetooth Getters ==========
                    QString bluetoothAdapter() const;
                    bool bluetoothAutoPair() const;
                    bool bluetoothAvailable() const;
                    bool bluetoothPowered() const;
                    bool bluetoothDiscoverable() const;
                    bool bluetoothPairable() const;
                    bool bluetoothScanning() const;
                    QString bluetoothName() const;
                    QString bluetoothAddress() const;
                    QString bluetoothStatusMessage() const;
                    QVariantList bluetoothPairedDevices() const;
                    QVariantList bluetoothDiscoveredDevices() const;

                    // ========== Bluetooth Media Getters ==========
                    bool bluetoothMediaAvailable() const;
                    QString bluetoothMediaTitle() const;
                    QString bluetoothMediaArtist() const;
                    QString bluetoothMediaAlbum() const;
                    QString bluetoothMediaArtUrl() const;
                    bool bluetoothMediaPlaying() const;
                    int bluetoothMediaPosition() const;
                    int bluetoothMediaDuration() const;

                    // ========== WiFi Getters ==========
                    bool wirelessProjectionEnabled() const;
                    bool hotspotEnabled() const;

                    // ========== System Info Getters ==========
                    QString freeMemory() const;
                    QString usedMemory() const;
                    QString cpuFrequency() const;
                    QString cpuTemperature() const;
                    QString cpuUsage() const;
                    QString uptime() const;
                    QString debugInfo() const;
                    int uiFps() const;
                    int aaFps() const;
                    QVariantList diagnosticItems() const;
                    int disconnectTimeout() const;
                    int shutdownTimeout() const;
                    bool disableShutdown() const;
                    bool disableScreenOff() const;
                    bool debugMode() const;
                    bool performanceMode() const;

                    // ========== System Notification Getters ==========
                    QString notificationText() const;
                    bool notificationActive() const;
                    bool notifyBluetoothConnections() const;
                    bool notifyBluetoothMedia() const;
                    bool notifyUsbDrives() const;
                    bool notifyAndroidAuto() const;
                    int notificationDuration() const;
                    bool notifyQueueDuringAndroidAuto() const;

                    // ========== About Getters ==========
                    QString versionString() const;
                    QString buildDate() const;
                    QString qtVersion() const;

                    // ========== Music Getters ==========
                    QString trackTitle() const;
                    QString albumName() const;
                    QString artistName() const;
                    QString albumArtPath() const;
                    bool isPlaying() const;

                    // ========== Setters (Q_INVOKABLE for QML) ==========
                    Q_INVOKABLE void setUse24HourFormat(bool value);
                    Q_INVOKABLE void setShowClock(bool value);
                    Q_INVOKABLE void setShowBigClock(bool value);
                    Q_INVOKABLE void setShowCursor(bool value);
                    Q_INVOKABLE void setHideWarning(bool value);
                    Q_INVOKABLE void setHideMenuToggle(bool value);
                    Q_INVOKABLE void setShowNetworkinfo(bool value);
                    Q_INVOKABLE void setShowLux(bool value);
                    Q_INVOKABLE void setAlphaTrans(int value);
                    Q_INVOKABLE void setLeftHandDrive(bool value);
                    Q_INVOKABLE void setVideoResolution(const QString &value);
                    Q_INVOKABLE void setVideoFPS(int value);
                    Q_INVOKABLE void setScreenDPI(int value);
                    Q_INVOKABLE void setMusicChannelEnabled(bool value);
                    Q_INVOKABLE void setGuidanceChannelEnabled(bool value);
                    Q_INVOKABLE void setTelephonyChannelEnabled(bool value);
                    Q_INVOKABLE void setAudioOutputDevice(const QString &device);
                    Q_INVOKABLE void setAudioInputDevice(const QString &device);
                    Q_INVOKABLE void setTouchscreenEnabled(bool value);
                    Q_INVOKABLE void setPlayerButtonControl(bool value);
                    Q_INVOKABLE void setButtonCodeEnabled(const QString &code, bool enabled);
                    Q_INVOKABLE void setBluetoothAutoPair(bool value);
                    Q_INVOKABLE void setWirelessProjectionEnabled(bool value);
                    Q_INVOKABLE void setHotspotEnabled(bool value);
                    Q_INVOKABLE void setDisconnectTimeout(int value);
                    Q_INVOKABLE void setShutdownTimeout(int value);
                    Q_INVOKABLE void setDisableShutdown(bool value);
                    Q_INVOKABLE void setDisableScreenOff(bool value);
                    Q_INVOKABLE void setDebugMode(bool value);
                    Q_INVOKABLE void setPerformanceMode(bool value);
                    Q_INVOKABLE void setVolume(int value);

                    // ========== System Notification Setters ==========
                    Q_INVOKABLE void setNotifyBluetoothConnections(bool value);
                    Q_INVOKABLE void setNotifyBluetoothMedia(bool value);
                    Q_INVOKABLE void setNotifyUsbDrives(bool value);
                    Q_INVOKABLE void setNotifyAndroidAuto(bool value);
                    Q_INVOKABLE void setNotificationDuration(int value);
                    Q_INVOKABLE void setNotifyQueueDuringAndroidAuto(bool value);
                    // Shows a sample line so the duration can be previewed.
                    Q_INVOKABLE void testNotification();
                    // Rebuilds the Debug page snapshot (system, display, video,
                    // audio, network, Bluetooth, storage, config).
                    Q_INVOKABLE void refreshDiagnostics();

                    // ========== Action Methods ==========
                    Q_INVOKABLE void startAndroidAutoUSB();
                    Q_INVOKABLE void startAndroidAutoWiFi();
                    Q_INVOKABLE void openSettings();
                    Q_INVOKABLE void openMediaPlayer();
                    Q_INVOKABLE void toggleDayNight();
                    Q_INVOKABLE void exitApp();
                    Q_INVOKABLE void goBack();
                    Q_INVOKABLE void saveSettings();
                    Q_INVOKABLE void resetSettings();
                    Q_INVOKABLE void unpairAll();
                    Q_INVOKABLE void setBluetoothPowered(bool value);
                    Q_INVOKABLE void setBluetoothDiscoverable(bool value);
                    Q_INVOKABLE void setBluetoothPairable(bool value);
                    Q_INVOKABLE void setBluetoothAdapterName(const QString &value);
                    Q_INVOKABLE void startBluetoothScan();
                    Q_INVOKABLE void stopBluetoothScan();
                    Q_INVOKABLE void pairBluetoothDevice(const QString &address);
                    Q_INVOKABLE void connectBluetoothDevice(const QString &address);
                    Q_INVOKABLE void disconnectBluetoothDevice(const QString &address);
                    Q_INVOKABLE void removeBluetoothDevice(const QString &address);
                    Q_INVOKABLE void refreshBluetooth();
                    Q_INVOKABLE void bluetoothMediaPlayPause();
                    Q_INVOKABLE void bluetoothMediaNext();
                    Q_INVOKABLE void bluetoothMediaPrevious();

                    // ========== Music Control Methods ==========
                    Q_INVOKABLE void previousTrack();
                    Q_INVOKABLE void togglePlayPause();
                    Q_INVOKABLE void nextTrack();

                    // ========== Status Update Methods (called from main app) ==========
                    void setNetworkSSID(const QString &ssid);
                    void setBluetoothConnected(bool connected);
                    void setWifiConnected(bool connected);
                    void setWifiIP(const QString &ip);

                    // Called by the file browser whenever the mounted volume
                    // list changes. The backend diffs it to find USB ins/outs.
                    void updateUsbVolumes(const QVariantList &volumes);

                    // ========== Music Update Methods (called from media player) ==========
                    void setTrackTitle(const QString &title);
                    void setAlbumName(const QString &album);
                    void setArtistName(const QString &artist);
                    void setAlbumArtPath(const QString &path);
                    void setIsPlaying(bool playing);

                signals:
                    // Property change signals
                    void currentTimeChanged();
                    void currentTimeWithSecondsChanged();
                    void use24HourFormatChanged();
                    void networkChanged();
                    void bluetoothChanged();
                    void bluetoothMediaChanged();
                    void videoResolutionChanged();
                    void volumeChanged();
                    void settingsChanged();
                    void systemInfoChanged();
                    void debugInfoChanged();
                    void fpsChanged();
                    void diagnosticItemsChanged();
                    void audioDevicesChanged();
                    void musicChanged();
                    void notificationChanged();

                    // Navigation signals
                    void showSettings();
                    void showHome();

                    // Android Auto lifecycle signals
                    void androidAutoStarted();
                    void androidAutoStopped();

                    // Action requests (handled by main app)
                    void requestAndroidAuto(bool usb);
                    void requestStartAndroidAutoUSB();
                    void requestStartAndroidAutoWiFi();
                    void requestOpenMediaPlayer();
                    void requestToggleDayNight();
                    void exitRequested();
                    void requestGoBack();
                    void requestPreviousTrack();
                    void requestTogglePlayPause();
                    void requestNextTrack();
                    void requestUnpairAll();

                private slots:
                    void updateClock();
                    void updateSystemInfo();
                    void updateFps();
                    void buildDiagnosticItems();
                    void enumerateAudioDevices();

                    // Event hooks for the one-line notifications.
                    void onBluetoothDevicesChanged();
                    void onBluetoothMediaChanged();
                    void onAndroidAutoStarted();
                    void onAndroidAutoStopped();

                private:
                    // Replaces whatever line is showing and restarts the timer.
                    // Silently dropped while Android Auto is projecting.
                    void showNotification(const QString &text);
                    void persistNotificationSettings();

                    configuration::IConfiguration::Pointer configuration_;
                    bluetooth::BluetoothManager *bluetoothManager_;
                    QTimer *clockTimer_;
                    QTimer *systemInfoTimer_;
                    QTimer *fpsTimer_;
                    QTimer *notificationTimer_;

                    // Cached values
                    QString currentTime_;
                    QString networkSSID_;
                    QString networkConnectionType_;
                    QString wifiIP_;
                    bool bluetoothConnected_;
                    bool wifiConnected_;
                    int volume_;
                    bool use24HourFormat_;

                    // Clock cache. The hour string and the AM/PM suffix are
                    // computed together so they can never disagree.
                    QString timeWithSeconds_;
                    QString amPm_;

                    // Audio device lists
                    QStringList audioOutputDevices_;
                    QStringList audioInputDevices_;

                    // System info cache
                    QString freeMemory_;
                    QString usedMemory_;
                    QString cpuFrequency_;
                    QString cpuTemperature_;
                    QString cpuUsage_;
                    QString uptime_;

                    // Live frame rates sampled once a second from FrameCounter.
                    int uiFps_ = 0;
                    int aaFps_ = 0;
                    quint64 prevUiFrames_ = 0;
                    quint64 prevVideoFrames_ = 0;
                    qint64 prevFpsSampleMs_ = 0;

                    // Snapshot for the Debug page. Rebuilt on demand, not on the
                    // 5-second system timer, so the remote-navigation list and
                    // scroll position stay stable while it is open.
                    QVariantList diagnosticItems_;
                    qint64 appStartSecs_ = 0;

                    // /proc/stat totals from the previous sample, used to derive
                    // the CPU load percentage between two readings.
                    quint64 prevCpuTotal_ = 0;
                    quint64 prevCpuIdle_ = 0;

                    // System settings cache (read from crankshaft env)
                    int disconnectTimeout_;
                    int shutdownTimeout_;
                    bool disableShutdown_;
                    bool disableScreenOff_;
                    bool debugMode_;
                    bool performanceMode_;
                    bool hotspotEnabled_;
                    bool bluetoothAutoPair_;

                    // Music player state
                    QString trackTitle_;
                    QString albumName_;
                    QString artistName_;
                    QString albumArtPath_;
                    bool isPlaying_;

                    // ========== System Notification State ==========
                    QString notificationText_;
                    bool notificationActive_ = false;
                    bool notifyBluetoothConnections_ = true;
                    bool notifyBluetoothMedia_ = true;
                    bool notifyUsbDrives_ = true;
                    bool notifyAndroidAuto_ = true;
                    int notificationDuration_ = 5;
                    bool notifyQueueDuringAndroidAuto_ = false;

                    // Connected device address -> display name, so a disconnect
                    // can name the device after it has already left the list.
                    QHash<QString, QString> connectedBluetoothDevices_;
                    bool bluetoothStateInitialised_ = false;
                    bool lastMediaPlaying_ = false;
                    bool mediaStateInitialised_ = false;
                    QHash<QString, QString> usbVolumes_;
                    bool usbStateInitialised_ = false;

                    bool androidAutoActive_ = false;
                    QString pendingAndroidAutoNotification_;
                };

            } // namespace ui
        } // namespace autoapp
    } // namespace openauto
} // namespace f1x
