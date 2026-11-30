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
#include <cstdlib>
#include <f1x/openauto/autoapp/Bluetooth/BluetoothManager.hpp>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QDateTime>
#include <QMap>
#include <QVariantMap>
#include <f1x/openauto/Common/Log.hpp>

namespace f1x::openauto::autoapp::bluetooth {

namespace {
constexpr int kMaxStartAttempts = 12;
constexpr int kRetryIntervalMs = 5000;
constexpr int kRefreshIntervalMs = 2500;
constexpr int kScanDurationMs = 30000;

QString bluezService() { return QStringLiteral("org.bluez"); }
}  // namespace

BluetoothManager::BluetoothManager(
    configuration::IConfiguration::Pointer configuration, QObject* parent)
    : QObject(parent), configuration_(std::move(configuration)) {
  retryTimer_.setSingleShot(true);
  retryTimer_.setInterval(kRetryIntervalMs);
  connect(&retryTimer_, &QTimer::timeout, this, &BluetoothManager::tryStart);

  // BlueZ is the source of truth for adapter and device state; polling it
  // keeps the settings page current without depending on every signal path.
  refreshTimer_.setInterval(kRefreshIntervalMs);
  connect(&refreshTimer_, &QTimer::timeout, this, &BluetoothManager::refresh);
  refreshTimer_.start();

  scanTimer_.setSingleShot(true);
  scanTimer_.setInterval(kScanDurationMs);
  connect(&scanTimer_, &QTimer::timeout, this, &BluetoothManager::stopDiscovery);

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
  if (poweredOffByUser_) {
    return;
  }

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

  QString alias = configuration_ != nullptr
                      ? QString::fromStdString(configuration_->getBluetoothAdapterName())
                      : QStringLiteral("OpenAuto");
  if (alias.isEmpty()) {
    alias = QStringLiteral("OpenAuto");
  }
  setAdapterProperty(adapterPath, "Alias", QVariant::fromValue(alias));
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
    const QDBusMessage reply = bus.call(call, QDBus::Block, 400);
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
    // bluetoothd or the adapter went away; try to recover the service. Do not
    // fight the user when the radio was switched off from Settings.
    serviceStarted_ = false;
    if (!poweredOffByUser_) {
      QTimer::singleShot(kRetryIntervalMs, this, &BluetoothManager::tryStart);
    }
  }
}

void BluetoothManager::onPairingFinished(const QBluetoothAddress& address,
                                         QBluetoothLocalDevice::Pairing pairing) {
  OPENAUTO_LOG(info) << "[BluetoothManager] pairing finished with "
                     << address.toString().toStdString() << ", pairing state "
                     << static_cast<int>(pairing);
  QTimer::singleShot(300, this, &BluetoothManager::refresh);
}

// ========== Adapter / device state ==========

bool BluetoothManager::isAvailable() const { return available_; }
bool BluetoothManager::isPowered() const { return powered_; }
bool BluetoothManager::isDiscoverable() const { return discoverable_; }
bool BluetoothManager::isPairable() const { return pairable_; }
bool BluetoothManager::isScanning() const { return scanning_; }

QString BluetoothManager::adapterAddress() const {
  return adapterAddress_.isEmpty()
             ? (localDevice_ != nullptr ? localDevice_->address().toString() : QString())
             : adapterAddress_;
}

QString BluetoothManager::adapterName() const {
  if (!adapterName_.isEmpty()) {
    return adapterName_;
  }
  return configuration_ != nullptr
             ? QString::fromStdString(configuration_->getBluetoothAdapterName())
             : QStringLiteral("OpenAuto");
}

QString BluetoothManager::statusMessage() const { return statusMessage_; }

QVariantList BluetoothManager::pairedDevices() const { return pairedDevices_; }
QVariantList BluetoothManager::discoveredDevices() const {
  return discoveredDevices_;
}

bool BluetoothManager::mediaAvailable() const {
  return !mediaPlayerPath_.isEmpty();
}

QString BluetoothManager::mediaTitle() const { return mediaTitle_; }
QString BluetoothManager::mediaArtist() const { return mediaArtist_; }
QString BluetoothManager::mediaAlbum() const { return mediaAlbum_; }
QString BluetoothManager::mediaArtUrl() const { return mediaArtUrl_; }
bool BluetoothManager::mediaPlaying() const { return mediaPlaying_; }

int BluetoothManager::mediaPosition() const {
  if (!mediaPlaying_) {
    return mediaPositionMs_;
  }
  const qint64 elapsed =
      QDateTime::currentMSecsSinceEpoch() - mediaPositionStampMs_;
  int position = mediaPositionMs_ + static_cast<int>(std::max<qint64>(0, elapsed));
  if (mediaDurationMs_ > 0 && position > mediaDurationMs_) {
    position = mediaDurationMs_;
  }
  return position;
}

int BluetoothManager::mediaDuration() const { return mediaDurationMs_; }

void BluetoothManager::setStatus(const QString& message) {
  if (statusMessage_ == message) {
    return;
  }
  statusMessage_ = message;
  emit statusChanged();
}

void BluetoothManager::refresh() {
  QDBusConnection bus = QDBusConnection::systemBus();
  const auto markUnavailable = [this]() {
    const bool hadAdapter = available_;
    const bool hadDevices = !pairedDevices_.isEmpty() || !discoveredDevices_.isEmpty();
    const bool wasScanning = scanning_;
    available_ = false;
    powered_ = false;
    discoverable_ = false;
    pairable_ = false;
    scanning_ = false;
    pairedDevices_.clear();
    discoveredDevices_.clear();
    if (hadAdapter) {
      emit adapterChanged();
    }
    if (hadDevices) {
      emit devicesChanged();
    }
    if (wasScanning) {
      emit scanningChanged();
    }
    refreshMedia(QVariantMap());
  };

  if (!bus.isConnected() || !bus.interface()->isServiceRegistered(bluezService())) {
    markUnavailable();
    return;
  }

  if (adapterPath_.isEmpty()) {
    adapterPath_ = findAdapterPath();
  }
  if (adapterPath_.isEmpty()) {
    markUnavailable();
    return;
  }

  QDBusMessage propsCall = QDBusMessage::createMethodCall(
      bluezService(), adapterPath_,
      QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("GetAll"));
  propsCall << QStringLiteral("org.bluez.Adapter1");
  const QDBusMessage propsReply = bus.call(propsCall, QDBus::Block, 1500);
  if (propsReply.type() == QDBusMessage::ErrorMessage ||
      propsReply.arguments().isEmpty()) {
    // The adapter object vanished (bluetoothd restart, dongle unplugged).
    adapterPath_.clear();
    markUnavailable();
    return;
  }

  const QVariantMap props =
      qdbus_cast<QVariantMap>(propsReply.arguments().value(0));
  const bool hadAdapter = available_;
  const bool oldPowered = powered_;
  const bool oldDiscoverable = discoverable_;
  const bool oldPairable = pairable_;
  const bool oldScanning = scanning_;
  const QString oldAddress = adapterAddress_;
  const QString oldName = adapterName_;

  available_ = true;
  powered_ = props.value(QStringLiteral("Powered")).toBool();
  discoverable_ = props.value(QStringLiteral("Discoverable")).toBool();
  pairable_ = props.value(QStringLiteral("Pairable")).toBool();
  scanning_ = props.value(QStringLiteral("Discovering")).toBool();

  const QString address = props.value(QStringLiteral("Address")).toString();
  if (!address.isEmpty()) {
    adapterAddress_ = address;
  }
  const QString name = props.value(QStringLiteral("Alias")).toString();
  if (!name.isEmpty()) {
    adapterName_ = name;
  }

  QVariantList paired;
  QVariantList discovered;
  QVariantMap mediaPlayerProps;

  QDBusMessage objectsCall = QDBusMessage::createMethodCall(
      bluezService(), QStringLiteral("/"),
      QStringLiteral("org.freedesktop.DBus.ObjectManager"),
      QStringLiteral("GetManagedObjects"));
  const QDBusMessage objectsReply = bus.call(objectsCall, QDBus::Block, 2000);
  if (objectsReply.type() != QDBusMessage::ErrorMessage &&
      !objectsReply.arguments().isEmpty()) {
    // GetManagedObjects returns a{oa{sa{sv}}}. QDBusArgument cannot stream a
    // nested argument as a value, so mirror the signature with nested QMaps.
    using InterfaceMap = QMap<QString, QVariantMap>;
    using ManagedObjects = QMap<QDBusObjectPath, InterfaceMap>;
    const ManagedObjects objects =
        qdbus_cast<ManagedObjects>(objectsReply.arguments().value(0));

    for (auto objectIt = objects.constBegin(); objectIt != objects.constEnd();
         ++objectIt) {
      const InterfaceMap &interfaces = objectIt.value();

      // org.bluez.MediaPlayer1 is the phone's AVRCP player. Its properties
      // already travel in this same GetManagedObjects reply, so the media state
      // costs no extra D-Bus round trip.
      const auto playerIt =
          interfaces.constFind(QStringLiteral("org.bluez.MediaPlayer1"));
      if (playerIt != interfaces.constEnd() && mediaPlayerProps.isEmpty()) {
        const QVariantMap &playerProps = playerIt.value();
        if (!playerProps.value(QStringLiteral("Device"))
                 .value<QDBusObjectPath>()
                 .path()
                 .isEmpty()) {
          mediaPlayerProps = playerProps;
          mediaPlayerProps.insert(QStringLiteral("__path"),
                                  objectIt.key().path());
        }
      }

      const auto deviceIt =
          interfaces.constFind(QStringLiteral("org.bluez.Device1"));
      if (deviceIt == interfaces.constEnd()) {
        continue;
      }

      const QVariantMap &deviceProps = deviceIt.value();
      const QString deviceAdapter =
          deviceProps.value(QStringLiteral("Adapter"))
              .value<QDBusObjectPath>()
              .path();
      if (!deviceAdapter.isEmpty() && deviceAdapter != adapterPath_) {
        continue;
      }

      const QString deviceAddress =
          deviceProps.value(QStringLiteral("Address")).toString();
      if (deviceAddress.isEmpty()) {
        continue;
      }
      QString deviceName = deviceProps.value(QStringLiteral("Alias")).toString();
      if (deviceName.isEmpty()) {
        deviceName = deviceProps.value(QStringLiteral("Name")).toString();
      }
      if (deviceName.isEmpty()) {
        deviceName = deviceAddress;
      }

      QVariantMap entry;
      entry.insert(QStringLiteral("name"), deviceName);
      entry.insert(QStringLiteral("address"), deviceAddress);
      entry.insert(QStringLiteral("connected"),
                   deviceProps.value(QStringLiteral("Connected")).toBool());
      entry.insert(QStringLiteral("trusted"),
                   deviceProps.value(QStringLiteral("Trusted")).toBool());
      entry.insert(QStringLiteral("icon"),
                   deviceProps.value(QStringLiteral("Icon")).toString());
      entry.insert(QStringLiteral("path"), objectIt.key().path());

      if (deviceProps.value(QStringLiteral("Paired")).toBool()) {
        paired.append(entry);
      } else {
        discovered.append(entry);
      }
    }
  }

  // Connected devices first, then alphabetical. Discovery results by name so
  // the list does not jump around while scanning.
  std::sort(paired.begin(), paired.end(),
            [](const QVariant& left, const QVariant& right) {
              const QVariantMap a = left.toMap();
              const QVariantMap b = right.toMap();
              const bool aConnected = a.value(QStringLiteral("connected")).toBool();
              const bool bConnected = b.value(QStringLiteral("connected")).toBool();
              if (aConnected != bConnected) {
                return aConnected;
              }
              return a.value(QStringLiteral("name"))
                         .toString()
                         .localeAwareCompare(
                             b.value(QStringLiteral("name")).toString()) < 0;
            });
  std::sort(discovered.begin(), discovered.end(),
            [](const QVariant& left, const QVariant& right) {
              return left.toMap()
                         .value(QStringLiteral("name"))
                         .toString()
                         .localeAwareCompare(right.toMap()
                                                 .value(QStringLiteral("name"))
                                                 .toString()) < 0;
            });

  const bool adapterChangedNow =
      !hadAdapter || oldPowered != powered_ ||
      oldDiscoverable != discoverable_ || oldPairable != pairable_ ||
      oldAddress != adapterAddress_ || oldName != adapterName_;
  const bool scanningChangedNow = oldScanning != scanning_;
  const bool devicesChangedNow =
      paired != pairedDevices_ || discovered != discoveredDevices_;

  pairedDevices_ = paired;
  discoveredDevices_ = discovered;
  refreshMedia(mediaPlayerProps);

  if (adapterChangedNow) {
    emit adapterChanged();
  }
  if (scanningChangedNow) {
    emit scanningChanged();
  }
  if (devicesChangedNow) {
    OPENAUTO_LOG(debug) << "[BluetoothManager] devices: " << paired.size()
                        << " paired, " << discovered.size() << " discovered";
    emit devicesChanged();
  }
}

void BluetoothManager::refreshMedia(const QVariantMap& playerProps) {
  const QString path = playerProps.value(QStringLiteral("__path")).toString();
  const bool hadPlayer = !mediaPlayerPath_.isEmpty();

  if (path.isEmpty()) {
    if (hadPlayer) {
      mediaPlayerPath_.clear();
      mediaTitle_.clear();
      mediaArtist_.clear();
      mediaAlbum_.clear();
      mediaArtUrl_.clear();
      mediaPlaying_ = false;
      mediaPositionMs_ = 0;
      mediaDurationMs_ = 0;
      mediaPositionStampMs_ = 0;
      emit mediaChanged();
    }
    return;
  }

  const QString status =
      playerProps.value(QStringLiteral("Status")).toString();
  const int position = playerProps.value(QStringLiteral("Position")).toInt();

  QVariantMap track;
  const QVariant trackVariant = playerProps.value(QStringLiteral("Track"));
  if (trackVariant.isValid()) {
    track = qdbus_cast<QVariantMap>(trackVariant);
  }

  const QString title = track.value(QStringLiteral("Title")).toString();
  const QString artist = track.value(QStringLiteral("Artist")).toString();
  const QString album = track.value(QStringLiteral("Album")).toString();
  const QString artUrl = track.value(QStringLiteral("ArtUrl")).toString();
  const int duration = track.value(QStringLiteral("Duration")).toInt();

  // Normal playback moves the position by roughly the poll interval, so that
  // is not a change; the UI interpolates it between polls. A jump while paused
  // (the phone seeked) is a real change.
  const bool playingNow = (status == QStringLiteral("playing"));
  const bool startedPlaying = playingNow && !mediaPlaying_;
  const bool pausedPositionMoved = !mediaPlaying_ && position != mediaPositionMs_;
  // The log follows the track identity, not every position tick, otherwise a
  // stream that reports a fresh Position each poll would spam the journal.
  const bool identityChanged =
      mediaPlayerPath_ != path || mediaTitle_ != title ||
      mediaArtist_ != artist || mediaAlbum_ != album ||
      mediaPlaying_ != playingNow;
  const bool metaChanged =
      identityChanged || mediaArtUrl_ != artUrl ||
      mediaDurationMs_ != duration;

  mediaPlayerPath_ = path;
  mediaTitle_ = title;
  mediaArtist_ = artist;
  mediaAlbum_ = album;
  mediaArtUrl_ = artUrl;
  mediaDurationMs_ = duration;
  mediaPlaying_ = playingNow;
  mediaPositionMs_ = position;
  mediaPositionStampMs_ = QDateTime::currentMSecsSinceEpoch();

  if (identityChanged) {
    OPENAUTO_LOG(info) << "[BluetoothManager] media: " << title.toStdString()
                       << " by " << artist.toStdString()
                       << (mediaPlaying_ ? " (playing)" : " (paused)");
  }
  if (metaChanged || pausedPositionMoved) {
    emit mediaChanged();
  }

  // The phone often starts the A2DP stream after it flips to "playing". If
  // our first Acquire lost that race, re-run the handshake now.
  if (startedPlaying && a2dpSink_ != nullptr) {
    a2dpSink_->retryAcquireNow();
  }
}

// ========== Adapter actions ==========

void BluetoothManager::setPowered(bool powered) {
  if (adapterPath_.isEmpty()) {
    refresh();
  }
  if (adapterPath_.isEmpty()) {
    setStatus(QStringLiteral("Bluetooth adapter not available"));
    return;
  }

  if (powered) {
    poweredOffByUser_ = false;
    attempts_ = 0;
    setAdapterProperty(adapterPath_, QStringLiteral("Powered"),
                       QVariant::fromValue(true));
    // tryStart re-applies discoverability, the alias and the A2DP endpoint.
    QTimer::singleShot(0, this, &BluetoothManager::tryStart);
    setStatus(QStringLiteral("Bluetooth turned on"));
  } else {
    poweredOffByUser_ = true;
    scanTimer_.stop();
    setAdapterProperty(adapterPath_, QStringLiteral("Powered"),
                       QVariant::fromValue(false));
    setStatus(QStringLiteral("Bluetooth turned off"));
  }
  QTimer::singleShot(250, this, &BluetoothManager::refresh);
}

void BluetoothManager::setDiscoverable(bool discoverable) {
  if (adapterPath_.isEmpty()) {
    refresh();
  }
  if (adapterPath_.isEmpty()) {
    setStatus(QStringLiteral("Bluetooth adapter not available"));
    return;
  }
  setAdapterProperty(adapterPath_, QStringLiteral("DiscoverableTimeout"),
                     QVariant::fromValue(uint(0)));
  setAdapterProperty(adapterPath_, QStringLiteral("Discoverable"),
                     QVariant::fromValue(discoverable));
  setStatus(discoverable ? QStringLiteral("This unit is discoverable")
                         : QStringLiteral("This unit is hidden"));
  QTimer::singleShot(250, this, &BluetoothManager::refresh);
}

void BluetoothManager::setPairable(bool pairable) {
  if (adapterPath_.isEmpty()) {
    refresh();
  }
  if (adapterPath_.isEmpty()) {
    setStatus(QStringLiteral("Bluetooth adapter not available"));
    return;
  }
  setAdapterProperty(adapterPath_, QStringLiteral("Pairable"),
                     QVariant::fromValue(pairable));
  setStatus(pairable ? QStringLiteral("Pairing allowed")
                     : QStringLiteral("Pairing blocked"));
  QTimer::singleShot(250, this, &BluetoothManager::refresh);
}

void BluetoothManager::setAdapterName(const QString& name) {
  const QString trimmed = name.trimmed();
  if (trimmed.isEmpty()) {
    return;
  }

  adapterName_ = trimmed;
  if (configuration_ != nullptr) {
    configuration_->setBluetoothAdapterName(trimmed.toStdString());
    configuration_->save();
  }
  if (adapterPath_.isEmpty()) {
    refresh();
  }
  if (!adapterPath_.isEmpty()) {
    setAdapterProperty(adapterPath_, QStringLiteral("Alias"),
                       QVariant::fromValue(trimmed));
  }
  setStatus(QStringLiteral("Renamed to %1").arg(trimmed));
  emit adapterChanged();
}

// ========== Discovery ==========

void BluetoothManager::startDiscovery() {
  if (adapterPath_.isEmpty()) {
    refresh();
  }
  if (adapterPath_.isEmpty() || !powered_) {
    setStatus(QStringLiteral("Turn Bluetooth on to scan"));
    return;
  }

  QDBusConnection bus = QDBusConnection::systemBus();
  QVariantMap filter;
  filter.insert(QStringLiteral("Transport"), QStringLiteral("auto"));
  filter.insert(QStringLiteral("DuplicateData"), false);
  QDBusMessage filterCall = QDBusMessage::createMethodCall(
      bluezService(), adapterPath_, QStringLiteral("org.bluez.Adapter1"),
      QStringLiteral("SetDiscoveryFilter"));
  filterCall << QVariant::fromValue(filter);
  bus.call(filterCall, QDBus::Block, 1500);

  QDBusMessage startCall = QDBusMessage::createMethodCall(
      bluezService(), adapterPath_, QStringLiteral("org.bluez.Adapter1"),
      QStringLiteral("StartDiscovery"));
  const QDBusMessage reply = bus.call(startCall, QDBus::Block, 3000);
  if (reply.type() == QDBusMessage::ErrorMessage &&
      reply.errorName() != QLatin1String("org.bluez.Error.InProgress") &&
      reply.errorName() != QLatin1String("org.bluez.Error.AlreadyExists")) {
    setStatus(QStringLiteral("Scan failed: %1").arg(reply.errorMessage()));
    return;
  }

  if (!scanning_) {
    scanning_ = true;
    emit scanningChanged();
  }
  scanTimer_.start();
  setStatus(QStringLiteral("Scanning for devices…"));
  QTimer::singleShot(500, this, &BluetoothManager::refresh);
}

void BluetoothManager::stopDiscovery() {
  scanTimer_.stop();

  if (!adapterPath_.isEmpty()) {
    QDBusMessage stopCall = QDBusMessage::createMethodCall(
        bluezService(), adapterPath_, QStringLiteral("org.bluez.Adapter1"),
        QStringLiteral("StopDiscovery"));
    QDBusConnection::systemBus().call(stopCall, QDBus::Block, 1500);
  }

  if (scanning_) {
    scanning_ = false;
    emit scanningChanged();
  }
  setStatus(QStringLiteral("Scan stopped"));
  QTimer::singleShot(250, this, &BluetoothManager::refresh);
}

// ========== Device actions ==========

QString BluetoothManager::devicePathForAddress(const QString& address) const {
  const QString needle = address.trimmed().toUpper();
  if (needle.isEmpty()) {
    return QString();
  }

  const auto lookup = [&needle](const QVariantList& devices) {
    for (const QVariant& value : devices) {
      const QVariantMap device = value.toMap();
      if (device.value(QStringLiteral("address")).toString().toUpper() ==
          needle) {
        return device.value(QStringLiteral("path")).toString();
      }
    }
    return QString();
  };

  QString path = lookup(pairedDevices_);
  if (path.isEmpty()) {
    path = lookup(discoveredDevices_);
  }
  if (path.isEmpty() && !adapterPath_.isEmpty()) {
    QString node = needle;
    node.replace(QLatin1Char(':'), QLatin1Char('_'));
    path = adapterPath_ + QStringLiteral("/dev_") + node;
  }
  return path;
}

bool BluetoothManager::setDeviceProperty(const QString& devicePath,
                                         const QString& name,
                                         const QVariant& value) {
  QDBusConnection bus = QDBusConnection::systemBus();
  QDBusMessage call = QDBusMessage::createMethodCall(
      bluezService(), devicePath,
      QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Set"));
  call << QStringLiteral("org.bluez.Device1") << name
       << QVariant::fromValue(QDBusVariant(value));
  const QDBusMessage reply = bus.call(call, QDBus::Block, 2000);
  if (reply.type() == QDBusMessage::ErrorMessage) {
    OPENAUTO_LOG(debug) << "[BluetoothManager] could not set device "
                        << name.toStdString() << ": "
                        << reply.errorMessage().toStdString();
    return false;
  }
  return true;
}

void BluetoothManager::runDeviceMethod(const QString& address,
                                       const QString& method,
                                       const QString& inProgress,
                                       const QString& successLabel,
                                       bool trustOnSuccess) {
  const QString path = devicePathForAddress(address);
  if (path.isEmpty()) {
    setStatus(QStringLiteral("Device not found"));
    return;
  }

  setStatus(QStringLiteral("%1 %2…").arg(inProgress, address));
  QDBusMessage call = QDBusMessage::createMethodCall(
      bluezService(), path, QStringLiteral("org.bluez.Device1"), method);
  QDBusConnection bus = QDBusConnection::systemBus();
  auto* watcher =
      new QDBusPendingCallWatcher(bus.asyncCall(call, 60000), this);
  connect(watcher, &QDBusPendingCallWatcher::finished, this,
          [this, address, method, successLabel, trustOnSuccess,
           path](QDBusPendingCallWatcher* finished) {
            finished->deleteLater();
            if (finished->isError()) {
              setStatus(QStringLiteral("%1 failed: %2")
                            .arg(method, finished->error().message()));
            } else {
              if (trustOnSuccess) {
                setDeviceProperty(path, QStringLiteral("Trusted"),
                                  QVariant::fromValue(true));
              }
              setStatus(QStringLiteral("%1 %2").arg(successLabel, address));
            }
            QTimer::singleShot(300, this, &BluetoothManager::refresh);
          });
}

void BluetoothManager::pairDevice(const QString& address) {
  runDeviceMethod(address, QStringLiteral("Pair"), QStringLiteral("Pairing with"),
                  QStringLiteral("Paired with"), true);
}

void BluetoothManager::connectDevice(const QString& address) {
  runDeviceMethod(address, QStringLiteral("Connect"),
                  QStringLiteral("Connecting to"),
                  QStringLiteral("Connected to"), false);
}

void BluetoothManager::disconnectDevice(const QString& address) {
  runDeviceMethod(address, QStringLiteral("Disconnect"),
                  QStringLiteral("Disconnecting from"),
                  QStringLiteral("Disconnected from"), false);
}

void BluetoothManager::removeDevice(const QString& address) {
  if (adapterPath_.isEmpty()) {
    refresh();
  }
  const QString path = devicePathForAddress(address);
  if (path.isEmpty() || adapterPath_.isEmpty()) {
    setStatus(QStringLiteral("Device not found"));
    return;
  }

  setStatus(QStringLiteral("Forgetting %1…").arg(address));
  QDBusMessage call = QDBusMessage::createMethodCall(
      bluezService(), adapterPath_, QStringLiteral("org.bluez.Adapter1"),
      QStringLiteral("RemoveDevice"));
  call << QVariant::fromValue(QDBusObjectPath(path));
  QDBusConnection bus = QDBusConnection::systemBus();
  auto* watcher =
      new QDBusPendingCallWatcher(bus.asyncCall(call, 15000), this);
  connect(watcher, &QDBusPendingCallWatcher::finished, this,
          [this](QDBusPendingCallWatcher* finished) {
            finished->deleteLater();
            if (finished->isError()) {
              setStatus(QStringLiteral("Forget failed: %1")
                            .arg(finished->error().message()));
            } else {
              setStatus(QStringLiteral("Device removed"));
            }
            QTimer::singleShot(300, this, &BluetoothManager::refresh);
          });
}

void BluetoothManager::unpairAll() {
  if (adapterPath_.isEmpty()) {
    refresh();
  }
  if (pairedDevices_.isEmpty() || adapterPath_.isEmpty()) {
    setStatus(QStringLiteral("No paired devices"));
    return;
  }

  setStatus(QStringLiteral("Removing all paired devices…"));
  for (const QVariant& value : pairedDevices_) {
    const QString path = value.toMap().value(QStringLiteral("path")).toString();
    if (path.isEmpty()) {
      continue;
    }
    QDBusMessage call = QDBusMessage::createMethodCall(
        bluezService(), adapterPath_, QStringLiteral("org.bluez.Adapter1"),
        QStringLiteral("RemoveDevice"));
    call << QVariant::fromValue(QDBusObjectPath(path));
    QDBusConnection::systemBus().asyncCall(call, 15000);
  }

  QTimer::singleShot(1200, this, [this]() {
    setStatus(QStringLiteral("All paired devices removed"));
    refresh();
  });
}

// ========== AVRCP media controls ==========

void BluetoothManager::mediaPlayPause() {
  runMediaMethod(mediaPlaying_ ? QStringLiteral("Pause")
                               : QStringLiteral("Play"));
}

void BluetoothManager::mediaNext() { runMediaMethod(QStringLiteral("Next")); }

void BluetoothManager::mediaPrevious() {
  runMediaMethod(QStringLiteral("Previous"));
}

void BluetoothManager::runMediaMethod(const QString& method) {
  if (mediaPlayerPath_.isEmpty()) {
    return;
  }

  QDBusMessage call = QDBusMessage::createMethodCall(
      bluezService(), mediaPlayerPath_,
      QStringLiteral("org.bluez.MediaPlayer1"), method);
  const QDBusMessage reply =
      QDBusConnection::systemBus().call(call, QDBus::Block, 3000);
  if (reply.type() == QDBusMessage::ErrorMessage) {
    OPENAUTO_LOG(warning) << "[BluetoothManager] media " << method.toStdString()
                          << " failed: " << reply.errorName().toStdString()
                          << " " << reply.errorMessage().toStdString();
    return;
  }

  // Give the buttons instant feedback; the next poll corrects any drift.
  if (method == QStringLiteral("Play")) {
    mediaPlaying_ = true;
    mediaPositionStampMs_ = QDateTime::currentMSecsSinceEpoch();
    if (a2dpSink_ != nullptr) {
      a2dpSink_->retryAcquireNow();
    }
    emit mediaChanged();
  } else if (method == QStringLiteral("Pause")) {
    mediaPlaying_ = false;
    emit mediaChanged();
  }
  QTimer::singleShot(400, this, &BluetoothManager::refresh);
}

}  // namespace f1x::openauto::autoapp::bluetooth
