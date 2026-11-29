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
#include <QTimer>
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

  configuration::IConfiguration::Pointer configuration_;
  std::unique_ptr<QBluetoothLocalDevice> localDevice_;
  std::unique_ptr<PairingAgent> pairingAgent_;
  std::unique_ptr<A2dpSink> a2dpSink_;
  std::unique_ptr<AndroidBluetoothService> androidBluetoothService_;
  std::unique_ptr<AndroidBluetoothServer> androidBluetoothServer_;
  QTimer retryTimer_;
  int attempts_ = 0;
  bool serviceStarted_ = false;
  bool wirelessProjectionEnabled_ = false;
};

}  // namespace f1x::openauto::autoapp::bluetooth
