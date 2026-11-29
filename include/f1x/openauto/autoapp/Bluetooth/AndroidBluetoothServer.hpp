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

#include <QBluetoothAddress>
#include <QBluetoothServer>
#include <QByteArray>
#include <QObject>
#include <QString>
#include <aasdk/Messenger/Message.hpp>
#include <aap_protobuf/aaw/MessageId.pb.h>
#include <aap_protobuf/aaw/Status.pb.h>
#include <aap_protobuf/aaw/WifiConnectionStatus.pb.h>
#include <aap_protobuf/aaw/WifiInfoResponse.pb.h>
#include <aap_protobuf/aaw/WifiStartRequest.pb.h>
#include <aap_protobuf/aaw/WifiStartResponse.pb.h>
#include <aap_protobuf/aaw/WifiVersionRequest.pb.h>
#include <aap_protobuf/aaw/WifiVersionResponse.pb.h>
#include <f1x/openauto/autoapp/Configuration/IConfiguration.hpp>

namespace f1x::openauto::autoapp::bluetooth {

// RFCOMM endpoint that implements the Bluetooth half of Android Auto wireless.
//
// A paired phone connects to this service, after which the head unit sends the
// address of its TCP listener (port 5000, where autoapp's Android Auto server
// runs) and - when the head unit is acting as an access point - the credentials
// for that access point. The phone then connects over the network.
//
// The address sent to the phone is whatever local IPv4 address the head unit
// actually has. Originally this was hardcoded to wlan0, which only works when
// the head unit runs its own AP; preferring a wired interface lets the unit sit
// on an existing LAN (Ethernet or a modem/router) instead.
class AndroidBluetoothServer : public QObject {
  Q_OBJECT

 public:
  explicit AndroidBluetoothServer(
      configuration::IConfiguration::Pointer configuration,
      QObject* parent = nullptr);

  // Starts listening and returns the allocated RFCOMM port, or 0 on failure.
  uint16_t start(const QBluetoothAddress& address);

  void stop();

 private slots:
  void onClientConnected();
  void onError(QBluetoothServer::Error error);

 private:
  struct LocalEndpoint {
    QString ip;
    QString mac;
    QString interfaceName;
    bool wired = false;
  };

  static LocalEndpoint findLocalEndpoint();

  void readSocket();
  void handleWifiInfoRequest(QByteArray& buffer, uint16_t length);
  void handleWifiVersionResponse(QByteArray& buffer, uint16_t length);
  void handleWifiConnectionStatus(QByteArray& buffer, uint16_t length);
  void handleWifiStartResponse(QByteArray& buffer, uint16_t length);
  void sendMessage(const google::protobuf::Message& message, uint16_t type);
  void DecodeProtoMessage(const std::string& proto_data);

  // SSID/passphrase advertised to the phone. Read from the access point
  // configuration when one exists; empty when the head unit is a client on an
  // existing network (the phone is already on that network).
  QString accessPointSsid() const;
  QString accessPointPassphrase() const;

  std::unique_ptr<QBluetoothServer> rfcommServer_;
  QBluetoothSocket* socket_ = nullptr;
  configuration::IConfiguration::Pointer configuration_;
  QByteArray buffer_;
};

}  // namespace f1x::openauto::autoapp::bluetooth
