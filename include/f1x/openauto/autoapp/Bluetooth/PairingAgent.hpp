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

#include <QDBusObjectPath>
#include <QObject>
#include <QString>

namespace f1x::openauto::autoapp::bluetooth {

// BlueZ pairing agent (org.bluez.Agent1).
//
// Registered with capability NoInputNoOutput, so a phone can pair using Just
// Works without a keypad or display on the head unit. Every request is
// accepted automatically - that is the normal trade-off for a car head unit,
// but it does mean any device in range that knows to pair can do so while the
// unit is discoverable.
class PairingAgent : public QObject {
  Q_OBJECT
  Q_CLASSINFO("D-Bus Interface", "org.bluez.Agent1")

 public:
  explicit PairingAgent(QObject* parent = nullptr);
  ~PairingAgent() override;

  // Registers this object with bluetoothd and makes it the default agent.
  // Safe to call again after bluetoothd restarts.
  bool registerAgent();
  void unregisterAgent();
  bool isRegistered() const { return registered_; }

 public slots:
  // org.bluez.Agent1 - called by bluetoothd.
  void Release();
  QString RequestPinCode(const QDBusObjectPath& device);
  void DisplayPinCode(const QDBusObjectPath& device, const QString& pincode);
  uint RequestPasskey(const QDBusObjectPath& device);
  void DisplayPasskey(const QDBusObjectPath& device, uint passkey, ushort entered);
  void RequestConfirmation(const QDBusObjectPath& device, uint passkey);
  void RequestAuthorization(const QDBusObjectPath& device);
  void AuthorizeService(const QDBusObjectPath& device, const QString& uuid);
  void Cancel();

 private:
  bool registered_ = false;
};

}  // namespace f1x::openauto::autoapp::bluetooth
