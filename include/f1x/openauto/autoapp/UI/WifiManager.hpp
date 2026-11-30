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

#include <functional>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>

class QTimer;

namespace f1x::openauto::autoapp::ui {

// Drives the onboard WiFi from the Settings page through NetworkManager's
// command line client. The head unit runs as root, so nmcli can change the
// radio, scan and (de)activate connections without a polkit prompt.
//
// Everything is asynchronous: QProcess callbacks feed the cached properties
// below, and QML binds to them. Results are only reported when they actually
// change, so the settings list is not rebuilt every poll.
class WifiManager : public QObject {
  Q_OBJECT

  Q_PROPERTY(bool available READ isAvailable NOTIFY stateChanged)
  Q_PROPERTY(bool enabled READ isEnabled NOTIFY stateChanged)
  Q_PROPERTY(bool busy READ isBusy NOTIFY stateChanged)
  Q_PROPERTY(bool scanning READ isScanning NOTIFY stateChanged)
  Q_PROPERTY(bool connected READ isConnected NOTIFY stateChanged)
  Q_PROPERTY(QString connectedSSID READ connectedSSID NOTIFY stateChanged)
  Q_PROPERTY(QString ipAddress READ ipAddress NOTIFY stateChanged)
  Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY stateChanged)
  // Each entry: ssid, signal (-1 when out of range), security, secured,
  // active, saved, inRange.
  Q_PROPERTY(QVariantList networks READ networks NOTIFY networksChanged)

 public:
  explicit WifiManager(QObject* parent = nullptr);
  ~WifiManager() override;

  bool isAvailable() const;
  bool isEnabled() const;
  bool isBusy() const;
  bool isScanning() const;
  bool isConnected() const;
  QString connectedSSID() const;
  QString ipAddress() const;
  QString statusMessage() const;
  QVariantList networks() const;

  // Re-reads radio state, the cached access-point list and saved profiles.
  Q_INVOKABLE void refresh();
  // Asks NetworkManager for a fresh scan; the list arrives a few seconds later.
  Q_INVOKABLE void scan();
  Q_INVOKABLE void setEnabled(bool enabled);
  // Creates or updates a connection for SSID and activates it.
  Q_INVOKABLE void connectTo(const QString& ssid, const QString& password,
                             const QString& security);
  // Activates an existing profile, reusing the secret NetworkManager stores.
  Q_INVOKABLE void connectSaved(const QString& ssid);
  // Creates (or updates) a profile for an SSID that the scan cannot see,
  // marks it hidden and activates it.
  Q_INVOKABLE void connectHidden(const QString& ssid,
                                 const QString& password);
  Q_INVOKABLE void disconnectNetwork();
  Q_INVOKABLE void forget(const QString& ssid);

 signals:
  void stateChanged();
  void networksChanged();

 private:
  using Callback =
      std::function<void(int, const QString&, const QString&)>;

  struct Snapshot {
    bool haveEnabled = false;
    bool enabled = false;
    bool haveDevice = false;
    QString deviceOutput;
    bool haveList = false;
    QString listOutput;
    bool haveSaved = false;
    QString savedOutput;
    bool haveActive = false;
    QString activeOutput;
    int remaining = 5;
  };

  void run(const QStringList& args, Callback done, int timeoutMs = 30000);
  void activateProfile(const QString& ssid);
  void applySnapshot(const Snapshot& snapshot);
  void writeSsidFile();
  void setBusy(bool busy);
  void setStatus(const QString& message);
  static QString errorText(const QString& stderrText,
                           const QString& fallback);

  bool available_ = false;
  bool enabled_ = false;
  bool busy_ = false;
  bool scanning_ = false;
  bool scanRefreshPending_ = false;
  bool scanWhenReady_ = false;
  bool connected_ = false;
  QString connectedSSID_;
  QString ipAddress_;
  QString statusMessage_;
  QString device_;
  QVariantList networks_;
  quint64 refreshSeq_ = 0;
  QTimer* refreshTimer_ = nullptr;
};

}  // namespace f1x::openauto::autoapp::ui
