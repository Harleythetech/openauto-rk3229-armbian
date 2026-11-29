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

#include <f1x/openauto/autoapp/Bluetooth/PairingAgent.hpp>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QVariant>
#include <f1x/openauto/Common/Log.hpp>

namespace f1x::openauto::autoapp::bluetooth {

namespace {
constexpr const char* kAgentPath = "/org/openauto/agent";
constexpr const char* kBluezService = "org.bluez";
constexpr const char* kBluezRootPath = "/org/bluez";
constexpr const char* kAgentManagerInterface = "org.bluez.AgentManager1";
constexpr const char* kAgentCapability = "NoInputNoOutput";
}  // namespace

PairingAgent::PairingAgent(QObject* parent) : QObject(parent) {}

PairingAgent::~PairingAgent() { unregisterAgent(); }

bool PairingAgent::registerAgent() {
  QDBusConnection bus = QDBusConnection::systemBus();
  if (!bus.isConnected()) {
    OPENAUTO_LOG(error) << "[PairingAgent] system D-Bus is not available.";
    return false;
  }

  // A previous registration can survive a failed unregister (for example when
  // bluetoothd restarted underneath us), so replace the object unconditionally.
  bus.unregisterObject(kAgentPath);
  if (!bus.registerObject(kAgentPath, this, QDBusConnection::ExportAllSlots)) {
    OPENAUTO_LOG(error) << "[PairingAgent] could not export " << kAgentPath;
    return false;
  }

  QDBusMessage registerCall = QDBusMessage::createMethodCall(
      kBluezService, kBluezRootPath, kAgentManagerInterface, "RegisterAgent");
  registerCall << QVariant::fromValue(QDBusObjectPath(kAgentPath))
               << QString::fromLatin1(kAgentCapability);

  QDBusMessage result = bus.call(registerCall, QDBus::Block, 5000);
  if (result.type() == QDBusMessage::ErrorMessage) {
    OPENAUTO_LOG(warning) << "[PairingAgent] RegisterAgent failed: "
                          << result.errorName().toStdString() << " "
                          << result.errorMessage().toStdString();
    return false;
  }

  QDBusMessage defaultCall = QDBusMessage::createMethodCall(
      kBluezService, kBluezRootPath, kAgentManagerInterface, "RequestDefaultAgent");
  defaultCall << QVariant::fromValue(QDBusObjectPath(kAgentPath));

  result = bus.call(defaultCall, QDBus::Block, 5000);
  if (result.type() == QDBusMessage::ErrorMessage) {
    // Registration still succeeded; some BlueZ builds refuse a default agent
    // when another one is already registered.
    OPENAUTO_LOG(warning) << "[PairingAgent] RequestDefaultAgent failed: "
                          << result.errorMessage().toStdString();
  }

  registered_ = true;
  OPENAUTO_LOG(info) << "[PairingAgent] registered as default agent ("
                     << kAgentCapability << ")";
  return true;
}

void PairingAgent::unregisterAgent() {
  if (!registered_) {
    return;
  }

  QDBusConnection bus = QDBusConnection::systemBus();
  if (bus.isConnected()) {
    QDBusMessage call = QDBusMessage::createMethodCall(
        kBluezService, kBluezRootPath, kAgentManagerInterface, "UnregisterAgent");
    call << QVariant::fromValue(QDBusObjectPath(kAgentPath));
    bus.call(call, QDBus::Block, 2000);
  }

  bus.unregisterObject(kAgentPath);
  registered_ = false;
}

void PairingAgent::Release() {
  OPENAUTO_LOG(info) << "[PairingAgent] released by bluetoothd";
  registered_ = false;
}

QString PairingAgent::RequestPinCode(const QDBusObjectPath& device) {
  OPENAUTO_LOG(info) << "[PairingAgent] RequestPinCode for "
                     << device.path().toStdString() << " - using 0000";
  return QStringLiteral("0000");
}

void PairingAgent::DisplayPinCode(const QDBusObjectPath& device, const QString& pincode) {
  OPENAUTO_LOG(info) << "[PairingAgent] DisplayPinCode for " << device.path().toStdString()
                     << ": " << pincode.toStdString();
}

uint PairingAgent::RequestPasskey(const QDBusObjectPath& device) {
  OPENAUTO_LOG(info) << "[PairingAgent] RequestPasskey for " << device.path().toStdString()
                     << " - using 0";
  return 0;
}

void PairingAgent::DisplayPasskey(const QDBusObjectPath& device, uint passkey, ushort entered) {
  OPENAUTO_LOG(info) << "[PairingAgent] DisplayPasskey for " << device.path().toStdString()
                     << ": " << passkey << " entered " << entered;
}

void PairingAgent::RequestConfirmation(const QDBusObjectPath& device, uint passkey) {
  OPENAUTO_LOG(info) << "[PairingAgent] RequestConfirmation for "
                     << device.path().toStdString() << " passkey " << passkey
                     << " - accepted";
}

void PairingAgent::RequestAuthorization(const QDBusObjectPath& device) {
  OPENAUTO_LOG(info) << "[PairingAgent] RequestAuthorization for "
                     << device.path().toStdString() << " - accepted";
}

void PairingAgent::AuthorizeService(const QDBusObjectPath& device, const QString& uuid) {
  OPENAUTO_LOG(info) << "[PairingAgent] AuthorizeService for " << device.path().toStdString()
                     << " uuid " << uuid.toStdString() << " - accepted";
}

void PairingAgent::Cancel() {
  OPENAUTO_LOG(info) << "[PairingAgent] pairing cancelled by bluetoothd";
}

}  // namespace f1x::openauto::autoapp::bluetooth
