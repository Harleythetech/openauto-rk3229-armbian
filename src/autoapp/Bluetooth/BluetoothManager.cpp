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

#include <f1x/openauto/autoapp/Bluetooth/BluetoothManager.hpp>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <f1x/openauto/Common/Log.hpp>

namespace f1x::openauto::autoapp::bluetooth {

namespace {
constexpr int kMaxStartAttempts = 12;
constexpr int kRetryIntervalMs = 5000;
}  // namespace

BluetoothManager::BluetoothManager(
    configuration::IConfiguration::Pointer configuration, QObject* parent)
    : QObject(parent), configuration_(std::move(configuration)) {
  retryTimer_.setSingleShot(true);
  retryTimer_.setInterval(kRetryIntervalMs);
  connect(&retryTimer_, &QTimer::timeout, this, &BluetoothManager::tryStart);

  // Wireless projection needs the phone to reach this unit over a network it
  // can join. On this board there is no usable Wi-Fi (the ESP module is dead
  // and Android Auto wants 5 GHz), so the RFCOMM advertisement stays off by
  // default. Without it the phone does not keep showing "select Android Auto
  // on your vehicle screen". Set [Wireless] WirelessEnabled=true to re-enable.
  wirelessProjectionEnabled_ =
      configuration_ != nullptr && configuration_->getWirelessProjectionEnabled();
  if (!wirelessProjectionEnabled_) {
    OPENAUTO_LOG(info) << "[BluetoothManager] wireless projection disabled; RFCOMM advertising off";
  }

  // Give bluetoothd a moment on a cold boot: autoapp may be started before the
  // adapter is powered.
  QTimer::singleShot(1500, this, &BluetoothManager::tryStart);
}

BluetoothManager::~BluetoothManager() {
  if (serviceStarted_ && androidBluetoothService_ != nullptr) {
    androidBluetoothService_->unregisterService();
  }
  if (androidBluetoothServer_ != nullptr) {
    androidBluetoothServer_->stop();
  }
  if (pairingAgent_ != nullptr) {
    pairingAgent_->unregisterAgent();
  }
}

void BluetoothManager::tryStart() {
  ++attempts_;

  if (localDevice_ == nullptr) {
    localDevice_ = std::make_unique<QBluetoothLocalDevice>();
    connect(localDevice_.get(), &QBluetoothLocalDevice::hostModeStateChanged, this,
            &BluetoothManager::onHostModeStateChanged);
    connect(localDevice_.get(), &QBluetoothLocalDevice::pairingFinished, this,
            &BluetoothManager::onPairingFinished);
  }

  if (!localDevice_->isValid()) {
    OPENAUTO_LOG(warning) << "[BluetoothManager] Bluetooth adapter is not available (attempt "
                          << attempts_ << "/" << kMaxStartAttempts << ")";
    // Recreate next time: QBluetoothLocalDevice does not recover by itself if
    // bluetoothd was down when it was constructed.
    localDevice_.reset();
    if (attempts_ < kMaxStartAttempts) {
      retryTimer_.start();
    }
    return;
  }

  localDevice_->powerOn();
  localDevice_->setHostMode(QBluetoothLocalDevice::HostDiscoverable);

  const QString adapterPath = findAdapterPath();
  if (!adapterPath.isEmpty()) {
    applyAdapterProperties(adapterPath);

    if (a2dpSink_ == nullptr) {
      a2dpSink_ = std::make_unique<A2dpSink>(this);
    }
    if (!a2dpSink_->ensureRegistered(adapterPath)) {
      OPENAUTO_LOG(warning) << "[BluetoothManager] A2DP sink endpoint not registered yet.";
    }
  } else {
    OPENAUTO_LOG(warning) << "[BluetoothManager] could not find the BlueZ adapter object.";
  }

  if (pairingAgent_ == nullptr) {
    pairingAgent_ = std::make_unique<PairingAgent>(this);
  }
  if (!pairingAgent_->isRegistered() && !pairingAgent_->registerAgent()) {
    OPENAUTO_LOG(warning) << "[BluetoothManager] pairing agent not registered yet; retrying.";
    if (attempts_ < kMaxStartAttempts) {
      retryTimer_.start();
    }
    return;
  }

  if (!serviceStarted_ && wirelessProjectionEnabled_) {
    startService();
    if (!serviceStarted_ && attempts_ < kMaxStartAttempts) {
      retryTimer_.start();
    }
  }

  OPENAUTO_LOG(info) << "[BluetoothManager] Bluetooth ready on "
                     << localDevice_->address().toString().toStdString();
}

void BluetoothManager::startService() {
  if (!wirelessProjectionEnabled_) {
    return;
  }
  if (androidBluetoothServer_ == nullptr) {
    androidBluetoothServer_ =
        std::make_unique<AndroidBluetoothServer>(configuration_, this);
  }
  if (androidBluetoothService_ == nullptr) {
    androidBluetoothService_ = std::make_unique<AndroidBluetoothService>();
  }

  const QBluetoothAddress address = localDevice_ != nullptr ? localDevice_->address()
                                                            : QBluetoothAddress();
  const uint16_t portNumber = androidBluetoothServer_->start(address);
  if (portNumber == 0) {
    OPENAUTO_LOG(error) << "[BluetoothManager] RFCOMM server start failed.";
    return;
  }

  OPENAUTO_LOG(info) << "[BluetoothManager] Listening for Android Auto on "
                     << address.toString().toStdString() << " port " << portNumber;

  if (!androidBluetoothService_->registerService(portNumber, address)) {
    OPENAUTO_LOG(error) << "[BluetoothManager] Android Auto service registration failed.";
    androidBluetoothServer_->stop();
    return;
  }

  serviceStarted_ = true;
  OPENAUTO_LOG(info) << "[BluetoothManager] Android Auto RFCOMM service registered, port "
                     << portNumber;
}

void BluetoothManager::applyAdapterProperties(const QString& adapterPath) {
  // BlueZ resets these on every bluetoothd start, so they cannot live only in
  // main.conf. DiscoverableTimeout=0 means "stay discoverable forever".
  setAdapterProperty(adapterPath, "DiscoverableTimeout", QVariant::fromValue(uint(0)));
  setAdapterProperty(adapterPath, "Discoverable", QVariant::fromValue(true));
  setAdapterProperty(adapterPath, "Pairable", QVariant::fromValue(true));
  setAdapterProperty(adapterPath, "Alias", QVariant::fromValue(QStringLiteral("OpenAuto")));
}

QString BluetoothManager::findAdapterPath() {
  QDBusConnection bus = QDBusConnection::systemBus();
  if (!bus.isConnected()) {
    return QString();
  }

  for (int index = 0; index < 4; ++index) {
    const QString path = QStringLiteral("/org/bluez/hci%1").arg(index);
    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.bluez"), path,
        QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
    call << QStringLiteral("org.bluez.Adapter1") << QStringLiteral("Address");
    const QDBusMessage reply = bus.call(call, QDBus::Block, 2000);
    if (reply.type() != QDBusMessage::ErrorMessage && !reply.arguments().isEmpty()) {
      return path;
    }
  }
  return QString();
}

bool BluetoothManager::setAdapterProperty(const QString& adapterPath, const QString& name,
                                          const QVariant& value) {
  QDBusConnection bus = QDBusConnection::systemBus();
  QDBusMessage call = QDBusMessage::createMethodCall(
      QStringLiteral("org.bluez"), adapterPath,
      QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Set"));
  call << QStringLiteral("org.bluez.Adapter1") << name << QVariant::fromValue(QDBusVariant(value));

  const QDBusMessage reply = bus.call(call, QDBus::Block, 2000);
  if (reply.type() == QDBusMessage::ErrorMessage) {
    OPENAUTO_LOG(debug) << "[BluetoothManager] could not set " << name.toStdString() << ": "
                        << reply.errorMessage().toStdString();
    return false;
  }
  OPENAUTO_LOG(debug) << "[BluetoothManager] set " << name.toStdString();
  return true;
}

void BluetoothManager::onHostModeStateChanged(QBluetoothLocalDevice::HostMode state) {
  OPENAUTO_LOG(info) << "[BluetoothManager] host mode changed: " << static_cast<int>(state);
  if (state == QBluetoothLocalDevice::HostPoweredOff) {
    // bluetoothd or the adapter went away; try to recover the service.
    serviceStarted_ = false;
    QTimer::singleShot(kRetryIntervalMs, this, &BluetoothManager::tryStart);
  }
}

void BluetoothManager::onPairingFinished(const QBluetoothAddress& address,
                                         QBluetoothLocalDevice::Pairing pairing) {
  OPENAUTO_LOG(info) << "[BluetoothManager] pairing finished with "
                     << address.toString().toStdString() << ", pairing state "
                     << static_cast<int>(pairing);
}

}  // namespace f1x::openauto::autoapp::bluetooth
