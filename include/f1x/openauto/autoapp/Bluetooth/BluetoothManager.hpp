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

#include <memory>
#include <QBluetoothAddress>
#include <QBluetoothLocalDevice>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <f1x/openauto/autoapp/Bluetooth/A2dpSink.hpp>
#include <f1x/openauto/autoapp/Bluetooth/AndroidBluetoothServer.hpp>
#include <f1x/openauto/autoapp/Bluetooth/AndroidBluetoothService.hpp>
#include <f1x/openauto/autoapp/Bluetooth/PairingAgent.hpp>
#include <f1x/openauto/autoapp/Configuration/IConfiguration.hpp>

namespace f1x::openauto::autoapp::bluetooth {

// Owns the Bluetooth side of the head unit inside the autoapp process:
//
//   * powers the adapter on and makes it discoverable/pairable,
//   * registers the pairing agent (NoInputNoOutput, Just Works),
//   * listens on the Android Auto RFCOMM service so a paired phone can hand
//     over to Android Auto over the network (only when wireless projection is
//     enabled in the configuration).
//
// Everything is best-effort: a missing adapter or a stopped bluetoothd must
// never stop the head unit from running. Startup is retried so autoapp can be
// launched before bluetoothd has finished initialising.
class BluetoothManager : public QObject {
  Q_OBJECT

 public:
  explicit BluetoothManager(configuration::IConfiguration::Pointer configuration,
                            QObject* parent = nullptr);
  ~BluetoothManager() override;

  // Adapter state, cached from BlueZ after every refresh. The settings page
  // binds to these through UIBackend.
  bool isAvailable() const;
  bool isPowered() const;
  bool isDiscoverable() const;
  bool isPairable() const;
  bool isScanning() const;
  QString adapterAddress() const;
  QString adapterName() const;
  QString statusMessage() const;

  // Each entry: name, address, connected, trusted, icon, path.
  QVariantList pairedDevices() const;
  QVariantList discoveredDevices() const;

  // Bluetooth media (AVRCP). BlueZ exposes the phone's player as
  // org.bluez.MediaPlayer1; these cache the last Track/Status snapshot so the
  // local media page can show and control phone playback.
  bool mediaAvailable() const;
  QString mediaTitle() const;
  QString mediaArtist() const;
  QString mediaAlbum() const;
  QString mediaArtUrl() const;
  bool mediaPlaying() const;
  int mediaPosition() const;
  int mediaDuration() const;

 public slots:
  void refresh();
  void setPowered(bool powered);
  void setDiscoverable(bool discoverable);
  void setPairable(bool pairable);
  void setAdapterName(const QString& name);
  void startDiscovery();
  void stopDiscovery();
  void pairDevice(const QString& address);
  void connectDevice(const QString& address);
  void disconnectDevice(const QString& address);
  void removeDevice(const QString& address);
  void unpairAll();
  void mediaPlayPause();
  void mediaNext();
  void mediaPrevious();

 signals:
  void adapterChanged();
  void devicesChanged();
  void scanningChanged();
  void statusChanged();
  void mediaChanged();

 private slots:
  void onHostModeStateChanged(QBluetoothLocalDevice::HostMode state);
  void onPairingFinished(const QBluetoothAddress& address,
                         QBluetoothLocalDevice::Pairing pairing);

 private:
  void tryStart();
  void startService();
  void applyAdapterProperties(const QString& adapterPath);
  static QString findAdapterPath();
  static bool setAdapterProperty(const QString& adapterPath, const QString& name,
                                 const QVariant& value);
  static bool setDeviceProperty(const QString& devicePath, const QString& name,
                                const QVariant& value);
  QString devicePathForAddress(const QString& address) const;
  void setStatus(const QString& message);
  void runDeviceMethod(const QString& address, const QString& method,
                       const QString& inProgress, const QString& successLabel,
                       bool trustOnSuccess);
  void refreshMedia(const QVariantMap& playerProps);
  void runMediaMethod(const QString& method);

  configuration::IConfiguration::Pointer configuration_;
  std::unique_ptr<QBluetoothLocalDevice> localDevice_;
  std::unique_ptr<PairingAgent> pairingAgent_;
  std::unique_ptr<A2dpSink> a2dpSink_;
  std::unique_ptr<AndroidBluetoothService> androidBluetoothService_;
  std::unique_ptr<AndroidBluetoothServer> androidBluetoothServer_;
  QTimer retryTimer_;
  QTimer refreshTimer_;
  QTimer scanTimer_;
  int attempts_ = 0;
  bool serviceStarted_ = false;
  bool wirelessProjectionEnabled_ = false;
  // Set while the user has switched the radio off in Settings. The recovery
  // path must not immediately power it back on.
  bool poweredOffByUser_ = false;

  QString adapterPath_;
  QString adapterAddress_;
  QString adapterName_;
  QString statusMessage_;
  QVariantList pairedDevices_;
  QVariantList discoveredDevices_;
  bool available_ = false;
  bool powered_ = false;
  bool discoverable_ = false;
  bool pairable_ = false;
  bool scanning_ = false;

  // AVRCP cache. The position is the BlueZ reading plus the time elapsed since
  // it arrived, so the progress bar advances smoothly between polls.
  QString mediaPlayerPath_;
  QString mediaTitle_;
  QString mediaArtist_;
  QString mediaAlbum_;
  QString mediaArtUrl_;
  bool mediaPlaying_ = false;
  int mediaPositionMs_ = 0;
  int mediaDurationMs_ = 0;
  qint64 mediaPositionStampMs_ = 0;
};

}  // namespace f1x::openauto::autoapp::bluetooth
