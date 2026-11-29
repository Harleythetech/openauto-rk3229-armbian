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

#include <atomic>
#include <thread>
#include <QByteArray>
#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QObject>
#include <QString>
#include <QVariantMap>

namespace f1x::openauto::autoapp::bluetooth {

// A2DP sink (org.bluez.MediaEndpoint1).
//
// This is what makes a paired phone offer "Media audio" and actually stream
// music to the head unit. The phone encodes audio as SBC; BlueZ hands this
// process a transport file descriptor and the packets are decoded with the
// FFmpeg SBC decoder, resampled to 48 kHz stereo and written straight to
// ALSA (the shared "oa_dmix" device, so it mixes with Android Auto audio).
//
// Everything runs in this process: no bluealsa, no helper daemon.
class A2dpSink : public QObject {
  Q_OBJECT
  Q_CLASSINFO("D-Bus Interface", "org.bluez.MediaEndpoint1")

 public:
  explicit A2dpSink(QObject* parent = nullptr);
  ~A2dpSink() override;

  // Registers the SBC sink endpoint on the given adapter. Idempotent: BlueZ
  // keeps the endpoint across calls, and a re-register after a bluetoothd
  // restart is harmless.
  bool ensureRegistered(const QString& adapterPath);
  void unregister();

  bool isStreaming() const { return running_.load(); }

 public slots:
  // org.bluez.MediaEndpoint1
  QByteArray SelectConfiguration(const QByteArray& capabilities);
  void SetConfiguration(const QDBusObjectPath& transport, const QVariantMap& properties);
  void ClearConfiguration(const QDBusObjectPath& transport);
  void Release();

 private:
  void acquireTransport(const QString& transportPath, int attempt);
  void startStream(int fd, uint16_t readMtu);
  void stopStream();
  void streamLoop();

  QString adapterPath_;
  QDBusObjectPath transport_;
  bool registered_ = false;

  std::thread thread_;
  std::atomic<bool> running_{false};
  int fd_ = -1;
  uint16_t readMtu_ = 0;
};

}  // namespace f1x::openauto::autoapp::bluetooth
