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
#include <memory>
#include <QFile>
#include <QMap>
#include <QNetworkInterface>
#include <QProcess>
#include <QSet>
#include <QTimer>
#include <f1x/openauto/autoapp/UI/WifiManager.hpp>
#include <f1x/openauto/Common/Log.hpp>

namespace f1x::openauto::autoapp::ui {

namespace {

// nmcli's terse mode separates fields with ':' and escapes a literal ':' or
// '\' with a backslash. SSIDs may contain either, so a plain split() loses
// data on any network with a colon in its name.
QStringList splitTerseLine(const QString& line) {
  QStringList fields;
  QString current;
  for (int i = 0; i < line.size(); ++i) {
    const QChar character = line.at(i);
    if (character == QLatin1Char('\\') && i + 1 < line.size()) {
      current.append(line.at(++i));
      continue;
    }
    if (character == QLatin1Char(':')) {
      fields.append(current);
      current.clear();
      continue;
    }
    current.append(character);
  }
  fields.append(current);
  return fields;
}

QStringList nonEmptyLines(const QString& text) {
  return text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

}  // namespace

WifiManager::WifiManager(QObject* parent) : QObject(parent) {
  refreshTimer_ = new QTimer(this);
  refreshTimer_->setInterval(15000);
  connect(refreshTimer_, &QTimer::timeout, this, &WifiManager::refresh);
  refreshTimer_->start();

  // Give NetworkManager a moment to settle after boot / driver load.
  QTimer::singleShot(1000, this, [this]() { refresh(); });
}

WifiManager::~WifiManager() = default;

bool WifiManager::isAvailable() const { return available_; }

bool WifiManager::isEnabled() const { return enabled_; }

bool WifiManager::isBusy() const { return busy_; }

bool WifiManager::isScanning() const { return scanning_; }

bool WifiManager::isConnected() const { return connected_; }

QString WifiManager::connectedSSID() const { return connectedSSID_; }

QString WifiManager::ipAddress() const { return ipAddress_; }

QString WifiManager::statusMessage() const { return statusMessage_; }

QVariantList WifiManager::networks() const { return networks_; }

void WifiManager::run(const QStringList& args, Callback done, int timeoutMs) {
  auto* process = new QProcess(this);
  auto* watchdog = new QTimer(process);
  watchdog->setSingleShot(true);
  connect(watchdog, &QTimer::timeout, process, [process]() { process->kill(); });

  connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
          this,
          [process, done](int exitCode, QProcess::ExitStatus status) {
            const QString standardOutput =
                QString::fromUtf8(process->readAllStandardOutput());
            const QString standardError =
                QString::fromUtf8(process->readAllStandardError());
            process->deleteLater();
            done(status == QProcess::NormalExit ? exitCode : -1, standardOutput,
                 standardError);
          });

  // A missing nmcli never emits finished(), so report the failure here.
  connect(process, &QProcess::errorOccurred, this,
          [process, done](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart)
              return;
            const QString message = process->errorString();
            process->deleteLater();
            done(-1, QString(), message);
          });

  process->start(QStringLiteral("nmcli"), args);
  watchdog->start(timeoutMs);
}

void WifiManager::refresh() {
  const quint64 sequence = ++refreshSeq_;
  auto snapshot = std::make_shared<Snapshot>();
  const auto part = [this, sequence, snapshot]() {
    if (--snapshot->remaining > 0)
      return;
    if (sequence != refreshSeq_)
      return;
    applySnapshot(*snapshot);
  };

  run(QStringList() << QStringLiteral("-t") << QStringLiteral("-f")
                    << QStringLiteral("WIFI") << QStringLiteral("general"),
      [snapshot, part](int rc, const QString& output, const QString&) {
        snapshot->haveEnabled = rc == 0;
        snapshot->enabled =
            rc == 0 && output.trimmed().compare(QStringLiteral("enabled"),
                                                Qt::CaseInsensitive) == 0;
        part();
      });

  run(QStringList() << QStringLiteral("-t") << QStringLiteral("-f")
                    << QStringLiteral("DEVICE,TYPE,STATE")
                    << QStringLiteral("dev") << QStringLiteral("status"),
      [snapshot, part](int rc, const QString& output, const QString&) {
        snapshot->haveDevice = rc == 0;
        snapshot->deviceOutput = output;
        part();
      });

  run(QStringList() << QStringLiteral("-t") << QStringLiteral("-f")
                    << QStringLiteral("IN-USE,SSID,SIGNAL,SECURITY")
                    << QStringLiteral("dev") << QStringLiteral("wifi")
                    << QStringLiteral("list") << QStringLiteral("--rescan")
                    << QStringLiteral("no"),
      [snapshot, part](int rc, const QString& output, const QString&) {
        snapshot->haveList = rc == 0;
        snapshot->listOutput = output;
        part();
      });

  run(QStringList() << QStringLiteral("-t") << QStringLiteral("-f")
                    << QStringLiteral("NAME,TYPE")
                    << QStringLiteral("connection") << QStringLiteral("show"),
      [snapshot, part](int rc, const QString& output, const QString&) {
        snapshot->haveSaved = rc == 0;
        snapshot->savedOutput = output;
        part();
      });

  // Hidden networks never show up in the scan list, so the active profile is
  // the only reliable source for "which SSID am I on".
  run(QStringList() << QStringLiteral("-t") << QStringLiteral("-f")
                    << QStringLiteral("NAME,TYPE")
                    << QStringLiteral("connection") << QStringLiteral("show")
                    << QStringLiteral("--active"),
      [snapshot, part](int rc, const QString& output, const QString&) {
        snapshot->haveActive = rc == 0;
        snapshot->activeOutput = output;
        part();
      });
}

void WifiManager::applySnapshot(const Snapshot& snapshot) {
  bool dirty = false;
  bool networksChanged = false;

  if (snapshot.haveEnabled && enabled_ != snapshot.enabled) {
    enabled_ = snapshot.enabled;
    dirty = true;
  }

  // Turning the radio off empties the scan results; drop the cached rows so
  // the settings list does not advertise networks that can no longer be
  // joined.
  if (snapshot.haveEnabled && !enabled_ && !networks_.isEmpty()) {
    networks_.clear();
    networksChanged = true;
  }

  bool deviceAvailable = available_;
  QString device = device_;
  bool deviceConnected = connected_;
  if (snapshot.haveDevice) {
    deviceAvailable = false;
    device.clear();
    deviceConnected = false;
    for (const QString& line : nonEmptyLines(snapshot.deviceOutput)) {
      const QStringList fields = splitTerseLine(line);
      if (fields.size() < 3 || fields.at(1) != QStringLiteral("wifi"))
        continue;
      deviceAvailable = true;
      device = fields.at(0);
      deviceConnected = fields.at(2) == QStringLiteral("connected");
      break;
    }
  }

  if (snapshot.haveDevice && !deviceAvailable && !networks_.isEmpty()) {
    networks_.clear();
    networksChanged = true;
  }

  QSet<QString> saved;
  if (snapshot.haveSaved) {
    for (const QString& line : nonEmptyLines(snapshot.savedOutput)) {
      const QStringList fields = splitTerseLine(line);
      if (fields.size() >= 2 &&
          fields.at(1) == QStringLiteral("802-11-wireless"))
        saved.insert(fields.at(0));
    }
  }

  QString activeProfile;
  if (snapshot.haveActive) {
    for (const QString& line : nonEmptyLines(snapshot.activeOutput)) {
      const QStringList fields = splitTerseLine(line);
      if (fields.size() >= 2 &&
          fields.at(1) == QStringLiteral("802-11-wireless")) {
        activeProfile = fields.at(0);
        break;
      }
    }
  }

  QString activeSsid;
  if (snapshot.haveList && snapshot.haveSaved) {
    QMap<QString, QVariantMap> bySsid;

    for (const QString& line : nonEmptyLines(snapshot.listOutput)) {
      const QStringList fields = splitTerseLine(line);
      if (fields.size() < 4)
        continue;
      const bool active = fields.at(0).contains(QLatin1Char('*'));
      const QString ssid = fields.at(1);
      // Hidden networks have no SSID. They are still reachable through their
      // saved profile, which the loop below adds.
      if (ssid.isEmpty())
        continue;
      const int signal = fields.at(2).toInt();
      const QString security = fields.at(3);

      auto entry = bySsid.find(ssid);
      if (entry == bySsid.end()) {
        QVariantMap network;
        network.insert(QStringLiteral("ssid"), ssid);
        network.insert(QStringLiteral("signal"), signal);
        network.insert(QStringLiteral("security"), security);
        network.insert(QStringLiteral("secured"), !security.isEmpty());
        network.insert(QStringLiteral("active"), active);
        network.insert(QStringLiteral("saved"), saved.contains(ssid));
        network.insert(QStringLiteral("inRange"), true);
        bySsid.insert(ssid, network);
      } else {
        if (active)
          (*entry)[QStringLiteral("active")] = true;
        if (signal > entry->value(QStringLiteral("signal")).toInt()) {
          (*entry)[QStringLiteral("signal")] = signal;
          (*entry)[QStringLiteral("security")] = security;
          (*entry)[QStringLiteral("secured")] = !security.isEmpty();
        }
      }
      if (active)
        activeSsid = ssid;
    }

    // Saved profiles that are out of range still need a row, otherwise they
    // could never be forgotten.
    for (const QString& name : saved) {
      if (bySsid.contains(name))
        continue;
      QVariantMap network;
      network.insert(QStringLiteral("ssid"), name);
      network.insert(QStringLiteral("signal"), -1);
      network.insert(QStringLiteral("security"), QString());
      network.insert(QStringLiteral("secured"), false);
      // A hidden network is only reachable through this profile; mark it
      // active when it is the one carrying traffic.
      network.insert(QStringLiteral("active"), name == activeProfile);
      network.insert(QStringLiteral("saved"), true);
      network.insert(QStringLiteral("inRange"), false);
      bySsid.insert(name, network);
    }

    QVariantList networks;
    networks.reserve(bySsid.size());
    for (auto entry = bySsid.constBegin(); entry != bySsid.constEnd();
         ++entry)
      networks.append(entry.value());

    // Connected first, then networks in range, then by signal strength. The
    // order has to be stable: QML only rebuilds the list when it changes.
    std::stable_sort(
        networks.begin(), networks.end(),
        [](const QVariant& left, const QVariant& right) {
          const QVariantMap a = left.toMap();
          const QVariantMap b = right.toMap();
          const bool aActive = a.value(QStringLiteral("active")).toBool();
          const bool bActive = b.value(QStringLiteral("active")).toBool();
          if (aActive != bActive)
            return aActive;
          const bool aInRange = a.value(QStringLiteral("inRange")).toBool();
          const bool bInRange = b.value(QStringLiteral("inRange")).toBool();
          if (aInRange != bInRange)
            return aInRange;
          return a.value(QStringLiteral("signal")).toInt() >
                 b.value(QStringLiteral("signal")).toInt();
        });

    if (networks_ != networks) {
      networks_ = networks;
      networksChanged = true;
    }
  }

  QString connectedSsid = deviceConnected ? activeSsid : QString();
  // A hidden network never appears in the scan list, so fall back to the
  // active profile name before keeping the last known one.
  if (deviceConnected && connectedSsid.isEmpty())
    connectedSsid = activeProfile;
  // The list can momentarily lack the active row while NetworkManager
  // re-applies a profile, so keep the last known name until the radio
  // actually drops.
  if (deviceConnected && connectedSsid.isEmpty())
    connectedSsid = connectedSSID_;

  QString address;
  if (deviceConnected && !device.isEmpty()) {
    const QNetworkInterface interface =
        QNetworkInterface::interfaceFromName(device);
    for (const QNetworkAddressEntry& entry : interface.addressEntries()) {
      if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol &&
          !entry.ip().isLoopback()) {
        address = entry.ip().toString();
        break;
      }
    }
  }

  if (deviceAvailable != available_) {
    available_ = deviceAvailable;
    dirty = true;
  }
  if (device != device_) {
    device_ = device;
    dirty = true;
  }
  if (deviceConnected != connected_) {
    connected_ = deviceConnected;
    dirty = true;
  }
  if (connectedSsid != connectedSSID_) {
    connectedSSID_ = connectedSsid;
    writeSsidFile();
    dirty = true;
  }
  if (address != ipAddress_) {
    ipAddress_ = address;
    dirty = true;
  }

  if (scanRefreshPending_) {
    scanRefreshPending_ = false;
    if (scanning_) {
      scanning_ = false;
      dirty = true;
    }
  }

  if (networksChanged)
    emit this->networksChanged();
  if (dirty)
    emit stateChanged();

  if (scanWhenReady_ && enabled_) {
    scanWhenReady_ = false;
    scan();
  }
}

void WifiManager::writeSsidFile() {
  // UIBackend reads this file for the top-right status line, so keep the two
  // views in sync without coupling the classes.
  QFile file(QStringLiteral("/tmp/wifi_ssid"));
  if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
    file.write(connectedSSID_.toUtf8());
}

void WifiManager::setBusy(bool busy) {
  if (busy_ == busy)
    return;
  busy_ = busy;
  emit stateChanged();
}

void WifiManager::setStatus(const QString& message) {
  if (statusMessage_ == message)
    return;
  statusMessage_ = message;
  if (!message.isEmpty())
    OPENAUTO_LOG(info) << "[WifiManager] " << message.toStdString();
  emit stateChanged();
}

QString WifiManager::errorText(const QString& stderrText,
                               const QString& fallback) {
  const QString trimmed = stderrText.trimmed();
  if (trimmed.isEmpty())
    return fallback;

  // Keep the last line ("Error: ..."), which is the actionable one.
  QString line = trimmed.section(QLatin1Char('\n'), -1).trimmed();
  if (line.startsWith(QStringLiteral("Error:"), Qt::CaseInsensitive))
    line = line.mid(6).trimmed();
  return line.isEmpty() ? fallback : line;
}

void WifiManager::scan() {
  if (scanning_)
    return;

  // The settings page asks for a scan as soon as it opens, before the first
  // asynchronous refresh has reported the radio state. Remember the request
  // and replay it once the state is known.
  if (!enabled_) {
    scanWhenReady_ = true;
    refresh();
    return;
  }

  scanning_ = true;
  emit stateChanged();

  run(QStringList() << QStringLiteral("dev") << QStringLiteral("wifi")
                    << QStringLiteral("rescan"),
      [this](int rc, const QString&, const QString& standardError) {
        if (rc != 0) {
          scanning_ = false;
          setStatus(errorText(standardError, QStringLiteral("Scan failed")));
          emit stateChanged();
          refresh();
          return;
        }
        // rescan only asks NetworkManager to start; the list is ready a few
        // seconds later. Four seconds covers the ESP8089 in practice.
        QTimer::singleShot(4000, this, [this]() {
          scanRefreshPending_ = true;
          refresh();
        });
      });
}

void WifiManager::setEnabled(bool enabled) {
  if (busy_ || enabled_ == enabled)
    return;

  setBusy(true);
  setStatus(enabled ? QStringLiteral("Turning WiFi on...")
                    : QStringLiteral("Turning WiFi off..."));

  run(QStringList() << QStringLiteral("radio") << QStringLiteral("wifi")
                    << (enabled ? QStringLiteral("on")
                                : QStringLiteral("off")),
      [this, enabled](int rc, const QString&, const QString& standardError) {
        setBusy(false);
        if (rc != 0) {
          setStatus(errorText(standardError,
                              QStringLiteral("Could not change the WiFi state")));
          refresh();
          return;
        }
        if (!enabled)
          scanning_ = false;
        enabled_ = enabled;
        setStatus(enabled ? QStringLiteral("WiFi on")
                          : QStringLiteral("WiFi off"));
        refresh();
        if (enabled)
          QTimer::singleShot(1500, this, [this]() { scan(); });
      });
}

void WifiManager::connectTo(const QString& ssid, const QString& password,
                            const QString& security) {
  if (busy_ || ssid.isEmpty())
    return;

  setBusy(true);
  setStatus(QStringLiteral("Connecting to %1...").arg(ssid));

  QStringList arguments;
  arguments << QStringLiteral("dev") << QStringLiteral("wifi")
            << QStringLiteral("connect") << ssid;
  if (!password.isEmpty()) {
    arguments << QStringLiteral("password") << password;
    if (security.contains(QStringLiteral("WEP"), Qt::CaseInsensitive))
      arguments << QStringLiteral("wep-key-type") << QStringLiteral("key");
  }
  if (!device_.isEmpty())
    arguments << QStringLiteral("ifname") << device_;

  run(arguments,
      [this, ssid](int rc, const QString&, const QString& standardError) {
        setBusy(false);
        if (rc != 0) {
          setStatus(errorText(
              standardError,
              QStringLiteral("Could not connect to %1").arg(ssid)));
          refresh();
          return;
        }
        setStatus(QStringLiteral("Connected to %1").arg(ssid));
        refresh();
      },
      45000);
}

void WifiManager::connectSaved(const QString& ssid) {
  if (busy_ || ssid.isEmpty())
    return;

  setBusy(true);
  setStatus(QStringLiteral("Connecting to %1...").arg(ssid));
  activateProfile(ssid);
}

void WifiManager::activateProfile(const QString& ssid) {
  run(QStringList() << QStringLiteral("connection") << QStringLiteral("up")
                    << QStringLiteral("id") << ssid,
      [this, ssid](int rc, const QString&, const QString& standardError) {
        setBusy(false);
        if (rc != 0) {
          setStatus(errorText(
              standardError,
              QStringLiteral("Could not connect to %1").arg(ssid)));
          refresh();
          return;
        }
        setStatus(QStringLiteral("Connected to %1").arg(ssid));
        refresh();
      },
      45000);
}

void WifiManager::connectHidden(const QString& ssid, const QString& password) {
  if (busy_ || ssid.isEmpty())
    return;

  setBusy(true);
  setStatus(QStringLiteral("Connecting to hidden network %1...").arg(ssid));

  QStringList add;
  add << QStringLiteral("connection") << QStringLiteral("add")
      << QStringLiteral("type") << QStringLiteral("wifi")
      << QStringLiteral("con-name") << ssid;
  if (!device_.isEmpty())
    add << QStringLiteral("ifname") << device_;
  add << QStringLiteral("ssid") << ssid << QStringLiteral("802-11-wireless.hidden")
      << QStringLiteral("yes");
  if (!password.isEmpty())
    add << QStringLiteral("wifi-sec.key-mgmt") << QStringLiteral("wpa-psk")
        << QStringLiteral("wifi-sec.psk") << password;

  // A profile with this name may exist already (for example from an earlier
  // hidden join). In that case update it instead of failing.
  run(add,
      [this, ssid, password](int rc, const QString&, const QString&) {
        if (rc == 0) {
          activateProfile(ssid);
          return;
        }

        QStringList modify;
        modify << QStringLiteral("connection") << QStringLiteral("modify")
               << QStringLiteral("id") << ssid
               << QStringLiteral("802-11-wireless.hidden") << QStringLiteral("yes");
        if (!password.isEmpty())
          modify << QStringLiteral("wifi-sec.key-mgmt")
                 << QStringLiteral("wpa-psk") << QStringLiteral("wifi-sec.psk")
                 << password;
        run(modify,
            [this, ssid](int rc2, const QString&, const QString& error) {
              if (rc2 != 0) {
                setBusy(false);
                setStatus(errorText(
                    error, QStringLiteral("Could not add %1").arg(ssid)));
                refresh();
                return;
              }
              activateProfile(ssid);
            });
      });
}

void WifiManager::disconnectNetwork() {
  if (busy_ || device_.isEmpty())
    return;

  setBusy(true);
  run(QStringList() << QStringLiteral("device") << QStringLiteral("disconnect")
                    << device_,
      [this](int rc, const QString&, const QString& standardError) {
        setBusy(false);
        if (rc != 0) {
          setStatus(errorText(standardError,
                              QStringLiteral("Could not disconnect")));
        } else {
          setStatus(QStringLiteral("WiFi disconnected"));
        }
        refresh();
      });
}

void WifiManager::forget(const QString& ssid) {
  if (busy_ || ssid.isEmpty())
    return;

  setBusy(true);
  run(QStringList() << QStringLiteral("connection") << QStringLiteral("delete")
                    << QStringLiteral("id") << ssid,
      [this, ssid](int rc, const QString&, const QString& standardError) {
        setBusy(false);
        if (rc != 0) {
          setStatus(errorText(
              standardError,
              QStringLiteral("Could not forget %1").arg(ssid)));
        } else {
          setStatus(QStringLiteral("Forgot %1").arg(ssid));
        }
        refresh();
      });
}

}  // namespace f1x::openauto::autoapp::ui
