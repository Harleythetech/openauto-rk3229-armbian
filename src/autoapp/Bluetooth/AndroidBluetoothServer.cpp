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

#include <f1x/openauto/autoapp/Bluetooth/AndroidBluetoothServer.hpp>
#include <QAbstractSocket>
#include <QDataStream>
#include <QHostAddress>
#include <QNetworkAddressEntry>
#include <QNetworkInterface>
#include <google/protobuf/io/zero_copy_stream_impl_lite.h>
#include <google/protobuf/unknown_field_set.h>
#include <iomanip>
#include <sstream>
#include <f1x/openauto/Common/Log.hpp>

using namespace google::protobuf;
using namespace google::protobuf::io;

namespace f1x::openauto::autoapp::bluetooth {

namespace {
// Port autoapp listens on for Android Auto over the network (see App.cpp).
constexpr quint16 kAndroidAutoTcpPort = 5000;

// Access point credentials, if the head unit is configured to run one.
constexpr const char* kHostapdConfig = "/etc/hostapd/hostapd.conf";
// Fallback for units that join an existing network and still want to tell the
// phone which network that is (same key names as hostapd.conf).
constexpr const char* kOpenAutoWifiConfig = "/etc/openauto/wifi.conf";
}  // namespace

AndroidBluetoothServer::AndroidBluetoothServer(
    configuration::IConfiguration::Pointer configuration, QObject* parent)
    : QObject(parent),
      rfcommServer_(
          std::make_unique<QBluetoothServer>(QBluetoothServiceInfo::RfcommProtocol, this)),
      configuration_(std::move(configuration)) {
  OPENAUTO_LOG(info) << "[AndroidBluetoothServer] Initialising";

  connect(rfcommServer_.get(), &QBluetoothServer::newConnection, this,
          &AndroidBluetoothServer::onClientConnected);
}

uint16_t AndroidBluetoothServer::start(const QBluetoothAddress& address) {
  OPENAUTO_LOG(debug) << "[AndroidBluetoothServer::start]";
  rfcommServer_->close();  // Close should always be called before listen.
  if (rfcommServer_->listen(address)) {
    return rfcommServer_->serverPort();
  }
  return 0;
}

void AndroidBluetoothServer::stop() {
  if (socket_ != nullptr) {
    socket_->close();
    socket_->deleteLater();
    socket_ = nullptr;
  }
  rfcommServer_->close();
}

void AndroidBluetoothServer::onError(QBluetoothServer::Error error) {
  OPENAUTO_LOG(warning) << "[AndroidBluetoothServer::onError] error: "
                        << static_cast<int>(error);
}

AndroidBluetoothServer::LocalEndpoint AndroidBluetoothServer::findLocalEndpoint() {
  LocalEndpoint best;

  for (const QNetworkInterface& iface : QNetworkInterface::allInterfaces()) {
    const QNetworkInterface::InterfaceFlags flags = iface.flags();
    if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning) ||
        (flags & QNetworkInterface::IsLoopBack)) {
      continue;
    }

    const QString name = iface.name();
    // Wired interfaces start with "en" on systemd naming (end0, eth0, enp1s0,
    // enx...) - prefer those over wireless, which may not exist at all.
    const bool wired = name.startsWith("en") || name.startsWith("eth");

    for (const QNetworkAddressEntry& entry : iface.addressEntries()) {
      const QHostAddress address = entry.ip();
      if (address.protocol() != QAbstractSocket::IPv4Protocol || address.isLoopback() ||
          address.isLinkLocal()) {
        continue;
      }

      if (best.ip.isEmpty() || (wired && !best.wired)) {
        best.ip = address.toString();
        best.mac = iface.hardwareAddress();
        best.interfaceName = name;
        best.wired = wired;
      }
    }
  }

  return best;
}

QString AndroidBluetoothServer::accessPointSsid() const {
  if (configuration_ == nullptr) {
    return QString();
  }
  QString ssid = configuration_->getParamFromFile(kHostapdConfig, "ssid");
  if (ssid.isEmpty()) {
    ssid = configuration_->getParamFromFile(kOpenAutoWifiConfig, "ssid");
  }
  return ssid;
}

QString AndroidBluetoothServer::accessPointPassphrase() const {
  if (configuration_ == nullptr) {
    return QString();
  }
  QString passphrase =
      configuration_->getParamFromFile(kHostapdConfig, "wpa_passphrase");
  if (passphrase.isEmpty()) {
    passphrase = configuration_->getParamFromFile(kOpenAutoWifiConfig, "wpa_passphrase");
  }
  return passphrase;
}

void AndroidBluetoothServer::onClientConnected() {
  OPENAUTO_LOG(info) << "[AndroidBluetoothServer::onClientConnected]";

  if (socket_ != nullptr) {
    socket_->deleteLater();
    socket_ = nullptr;  // Prevent a race with quick reconnects.
  }

  socket_ = rfcommServer_->nextPendingConnection();
  if (socket_ == nullptr) {
    OPENAUTO_LOG(error) << "[AndroidBluetoothServer] received null socket during client "
                           "connection.";
    return;
  }

  OPENAUTO_LOG(info) << "[AndroidBluetoothServer] rfcomm client connected, peer name: "
                     << socket_->peerName().toStdString();

  connect(socket_, &QBluetoothSocket::readyRead, this,
          &AndroidBluetoothServer::readSocket);

  const LocalEndpoint endpoint = findLocalEndpoint();
  if (endpoint.ip.isEmpty()) {
    OPENAUTO_LOG(error) << "[AndroidBluetoothServer] no local IPv4 address found; the "
                           "phone will not be able to reach the head unit.";
  } else {
    OPENAUTO_LOG(info) << "[AndroidBluetoothServer] advertising Android Auto endpoint at "
                       << endpoint.ip.toStdString() << ":" << kAndroidAutoTcpPort
                       << " (interface " << endpoint.interfaceName.toStdString() << ")";
  }

  aap_protobuf::aaw::WifiVersionRequest versionRequest;
  aap_protobuf::aaw::WifiStartRequest startRequest;
  startRequest.set_ip_address(endpoint.ip.toStdString());
  startRequest.set_port(kAndroidAutoTcpPort);

  sendMessage(versionRequest, aap_protobuf::aaw::MessageId::WIFI_VERSION_REQUEST);
  sendMessage(startRequest, aap_protobuf::aaw::MessageId::WIFI_START_REQUEST);
}

void AndroidBluetoothServer::readSocket() {
  if (socket_ == nullptr) {
    return;
  }

  buffer_ += socket_->readAll();

  if (buffer_.length() < 4) {
    OPENAUTO_LOG(debug) << "[AndroidBluetoothServer::readSocket] Not enough data, waiting for "
                           "more.";
    return;
  }

  QDataStream stream(buffer_);
  uint16_t length;
  stream >> length;

  if (buffer_.length() < length + 4) {
    OPENAUTO_LOG(debug) << "[AndroidBluetoothServer::readSocket] Not enough data, waiting for "
                           "more: "
                        << buffer_.length();
    return;
  }

  quint16 rawMessageId;
  stream >> rawMessageId;

  aap_protobuf::aaw::MessageId messageId;
  messageId = static_cast<aap_protobuf::aaw::MessageId>(rawMessageId);

  OPENAUTO_LOG(debug) << "[AndroidBluetoothServer::readSocket] Message length: " << length
                      << " MessageId: " << messageId;

  switch (messageId) {
    case aap_protobuf::aaw::MessageId::WIFI_INFO_REQUEST:
      handleWifiInfoRequest(buffer_, length);
      break;
    case aap_protobuf::aaw::MessageId::WIFI_VERSION_RESPONSE:
      handleWifiVersionResponse(buffer_, length);
      break;
    case aap_protobuf::aaw::MessageId::WIFI_CONNECTION_STATUS:
      handleWifiConnectionStatus(buffer_, length);
      break;
    case aap_protobuf::aaw::MessageId::WIFI_START_RESPONSE:
      handleWifiStartResponse(buffer_, length);
      break;
    case aap_protobuf::aaw::MessageId::WIFI_START_REQUEST:
    case aap_protobuf::aaw::MessageId::WIFI_INFO_RESPONSE:
    case aap_protobuf::aaw::MessageId::WIFI_VERSION_REQUEST:
    default: {
      QByteArray messageData = buffer_.mid(stream.device()->pos(), length - 2);
      DecodeProtoMessage(messageData.toStdString());

      std::stringstream ss;
      ss << std::hex << std::setfill('0');
      for (auto&& val : buffer_) {
        ss << std::setw(2) << static_cast<unsigned>(val);
      }
      OPENAUTO_LOG(debug) << "[AndroidBluetoothServer::readSocket] Unknown message: "
                          << messageId;
      OPENAUTO_LOG(debug) << "[AndroidBluetoothServer::readSocket] Data " << ss.str();
      break;
    }
  }

  buffer_ = buffer_.mid(length + 4);
}

void AndroidBluetoothServer::handleWifiInfoRequest(QByteArray& buffer, uint16_t length) {
  OPENAUTO_LOG(info) << "[AndroidBluetoothServer::handleWifiInfoRequest] Handling wifi info "
                        "request";

  const QString ssid = accessPointSsid();
  const QString passphrase = accessPointPassphrase();

  // When the head unit runs its own access point, send its credentials so the
  // phone can join. When the head unit is just a client on an existing network
  // (Ethernet, a car modem/router), there is nothing to join and the phone is
  // already able to reach the advertised IP - report no security mode rather
  // than claiming a WPA2 Enterprise network with an empty SSID.
  aap_protobuf::aaw::WifiInfoResponse response;
  response.set_ssid(ssid.toStdString());
  response.set_password(passphrase.toStdString());
  // BSSID is a required field, but the router's BSSID is not something this
  // process can know (and the Ethernet MAC is definitely not it), so leave it
  // empty and let the phone find the network by SSID.
  response.set_bssid(std::string());
  response.set_security_mode(
      passphrase.isEmpty()
          ? aap_protobuf::service::wifiprojection::message::WifiSecurityMode::
                UNKNOWN_SECURITY_MODE
          : aap_protobuf::service::wifiprojection::message::WifiSecurityMode::WPA2_PERSONAL);
  response.set_access_point_type(
      aap_protobuf::service::wifiprojection::message::AccessPointType::STATIC);

  sendMessage(response, 3);
}

void AndroidBluetoothServer::handleWifiVersionResponse(QByteArray& buffer, uint16_t length) {
  OPENAUTO_LOG(info) << "[AndroidBluetoothServer::handleWifiVersionResponse] Handling wifi "
                        "version response";

  aap_protobuf::aaw::WifiVersionResponse response;
  response.ParseFromArray(buffer.data() + 4, length);
  OPENAUTO_LOG(debug) << "[AndroidBluetoothServer::handleWifiVersionResponse] Unknown Param 1: "
                      << response.unknown_value_a()
                      << " Unknown Param 2: " << response.unknown_value_b();
}

void AndroidBluetoothServer::handleWifiStartResponse(QByteArray& buffer, uint16_t length) {
  OPENAUTO_LOG(info) << "[AndroidBluetoothServer::handleWifiStartResponse] Handling wifi start "
                        "response";

  aap_protobuf::aaw::WifiStartResponse response;
  response.ParseFromArray(buffer.data() + 4, length);
  OPENAUTO_LOG(debug) << "[AndroidBluetoothServer::handleWifiStartResponse] "
                      << response.ip_address() << " port " << response.port() << " status "
                      << Status_Name(response.status());
}

void AndroidBluetoothServer::handleWifiConnectionStatus(QByteArray& buffer, uint16_t length) {
  OPENAUTO_LOG(info) << "[AndroidBluetoothServer::handleWifiConnectionStatus] Handle wifi "
                        "connection status";

  aap_protobuf::aaw::WifiConnectionStatus status;
  status.ParseFromArray(buffer.data() + 4, length);
  OPENAUTO_LOG(info) << "[AndroidBluetoothServer::handleWifiConnectionStatus] received: "
                     << Status_Name(status.status());
}

void AndroidBluetoothServer::sendMessage(const google::protobuf::Message& message,
                                         uint16_t type) {
  if (socket_ == nullptr) {
    return;
  }

  OPENAUTO_LOG(info) << "[AndroidBluetoothServer::sendMessage] Sending message to connected "
                        "device";

  const int byteSize = message.ByteSizeLong();
  QByteArray out(byteSize + 4, 0);
  QDataStream ds(&out, QIODevice::ReadWrite);
  ds << (uint16_t)byteSize;
  ds << type;
  message.SerializeToArray(out.data() + 4, byteSize);

  OPENAUTO_LOG(debug) << message.GetTypeName() << " - " + message.DebugString();

  const auto written = socket_->write(out);
  if (written > -1) {
    OPENAUTO_LOG(debug) << "[AndroidBluetoothServer::sendMessage] Bytes written: " << written;
  } else {
    OPENAUTO_LOG(debug) << "[AndroidBluetoothServer::sendMessage] Could not write data";
  }
}

void AndroidBluetoothServer::DecodeProtoMessage(const std::string& proto_data) {
  UnknownFieldSet set;

  ArrayInputStream raw_input(proto_data.data(), proto_data.size());
  CodedInputStream input(&raw_input);

  if (!set.MergeFromCodedStream(&input)) {
    OPENAUTO_LOG(warning) << "[AndroidBluetoothServer] Failed to decode the message.";
    return;
  }

  for (int i = 0; i < set.field_count(); ++i) {
    const UnknownField& field = set.field(i);
    switch (field.type()) {
      case UnknownField::TYPE_VARINT:
        OPENAUTO_LOG(debug) << "Field " << field.number() << " varint: " << field.varint();
        break;
      case UnknownField::TYPE_FIXED32:
        OPENAUTO_LOG(debug) << "Field " << field.number() << " fixed32: " << field.fixed32();
        break;
      case UnknownField::TYPE_FIXED64:
        OPENAUTO_LOG(debug) << "Field " << field.number() << " fixed64: " << field.fixed64();
        break;
      case UnknownField::TYPE_LENGTH_DELIMITED:
        OPENAUTO_LOG(debug) << "Field " << field.number()
                            << " length-delimited, size: " << field.length_delimited().size();
        break;
      case UnknownField::TYPE_GROUP:
        OPENAUTO_LOG(debug) << "Field " << field.number() << " is a group.";
        break;
    }
  }
}

}  // namespace f1x::openauto::autoapp::bluetooth
