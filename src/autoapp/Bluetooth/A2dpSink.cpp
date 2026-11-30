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

#include <f1x/openauto/autoapp/Bluetooth/A2dpSink.hpp>
#include <f1x/openauto/autoapp/Audio/SoftwareVolume.hpp>
#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusUnixFileDescriptor>
#include <QDBusVariant>
#include <QDateTime>
#include <QTimer>
#include <QVariant>
#include <alsa/asoundlib.h>
#include <poll.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
}

#include <f1x/openauto/Common/Log.hpp>

namespace f1x::openauto::autoapp::bluetooth {

namespace {

constexpr const char* kEndpointPath = "/org/openauto/a2dp/sbc";
constexpr const char* kBluezService = "org.bluez";
constexpr const char* kMediaInterface = "org.bluez.Media1";
constexpr const char* kMediaTransportInterface = "org.bluez.MediaTransport1";
constexpr const char* kA2dpSinkUuid = "0000110b-0000-1000-8000-00805f9b34fb";
constexpr int kOutRate = 48000;
constexpr int kOutChannels = 2;

// SBC "Media Codec Specific Information Elements" we advertise: every
// sampling rate, every channel mode, 16 blocks, 8 subbands, loudness
// allocation, bitpool 2..53 (the same wide set BlueZ uses by default).
const QByteArray kSbcCapabilities = QByteArray::fromHex("3fff0235");

struct SbcFrameInfo {
  size_t length = 0;
  int sampleRate = 0;
  int channels = 0;
};

// Parse one SBC frame header: total frame length, sample rate and channel
// count. The length follows the A2DP codec specification (the same formula
// FFmpeg's SBC encoder uses), including the bitmap that joint stereo appends.
// Returns a zero length when the header is incomplete or truncated.
SbcFrameInfo parseSbcHeader(const uint8_t* header, size_t available) {
  SbcFrameInfo info;
  if (available < 3 || header[0] != 0x9C) {
    return info;
  }

  static const int rates[4] = {16000, 32000, 44100, 48000};
  const unsigned frequency = (header[1] >> 6) & 0x03;
  const unsigned blocks = (((header[1] >> 4) & 0x03) + 1) * 4;
  const unsigned mode = (header[1] >> 2) & 0x03;
  const unsigned channels = (mode == 0) ? 1u : 2u;
  const unsigned subbands = (header[1] & 0x01) ? 8u : 4u;
  const unsigned bitpool = header[2];
  const unsigned dual = (mode == 1) ? 1u : 0u;
  const unsigned joint = (mode == 3) ? 1u : 0u;

  const size_t length =
      4 + (4 * subbands * channels) / 8 +
      ((blocks * bitpool * (1 + dual) + joint * subbands) + 7) / 8;
  if (length < 4 || length > available) {
    return info;
  }

  info.length = length;
  info.sampleRate = rates[frequency];
  info.channels = static_cast<int>(channels);
  return info;
}

snd_pcm_t* openOutputPcm() {
  const char* devices[] = {"oa_dmix", "default", "hw:0,0"};
  for (const char* device : devices) {
    snd_pcm_t* pcm = nullptr;
    if (snd_pcm_open(&pcm, device, SND_PCM_STREAM_PLAYBACK, 0) < 0) {
      continue;
    }

    snd_pcm_hw_params_t* params = nullptr;
    snd_pcm_hw_params_alloca(&params);
    unsigned rate = kOutRate;
    int direction = 0;
    snd_pcm_uframes_t period = 1024;
    snd_pcm_uframes_t buffer = 9600;  // 200 ms at 48 kHz

    const bool ok =
        snd_pcm_hw_params_any(pcm, params) >= 0 &&
        snd_pcm_hw_params_set_access(pcm, params, SND_PCM_ACCESS_RW_INTERLEAVED) >= 0 &&
        snd_pcm_hw_params_set_format(pcm, params, SND_PCM_FORMAT_S16_LE) >= 0 &&
        snd_pcm_hw_params_set_channels(pcm, params, kOutChannels) >= 0 &&
        snd_pcm_hw_params_set_rate_near(pcm, params, &rate, &direction) >= 0 &&
        snd_pcm_hw_params_set_period_size_near(pcm, params, &period, &direction) >= 0 &&
        snd_pcm_hw_params_set_buffer_size_near(pcm, params, &buffer) >= 0 &&
        snd_pcm_hw_params(pcm, params) >= 0 && snd_pcm_prepare(pcm) >= 0;

    if (ok) {
      OPENAUTO_LOG(info) << "[A2dpSink] ALSA output on \"" << device << "\"";
      return pcm;
    }

    OPENAUTO_LOG(debug) << "[A2dpSink] cannot configure ALSA device \"" << device << "\"";
    snd_pcm_close(pcm);
  }

  return nullptr;
}

// AVRCP absolute volume is 0..127 in 0.5 dB steps, where 127 is 0 dB. Convert
// it to the 0..256 fixed point gain SoftwareVolume expects.
int transportVolumeGain(int volume) {
  if (volume <= 0) {
    return 0;
  }
  if (volume >= 127) {
    return 256;
  }
  const double db = (volume - 127) * 0.5;
  const long amplitude = std::lround(std::pow(10.0, db / 20.0) * 256.0);
  return static_cast<int>(std::clamp(amplitude, 0L, 256L));
}

void writePcm(snd_pcm_t* pcm, const uint8_t* data, int frames, int extraGain,
              uint32_t& peak, uint64_t& clipped) {
  // The SBC decoder buffer is ours for the duration of this call, so the gain
  // is applied in place before handing the samples to ALSA.
  int16_t* samples = reinterpret_cast<int16_t*>(const_cast<uint8_t*>(data));
  const int sampleCount = frames * kOutChannels;

  for (int i = 0; i < sampleCount; ++i) {
    const int value = samples[i];
    const uint32_t magnitude =
        static_cast<uint32_t>(value < 0 ? -value : value);
    if (magnitude > peak) {
      peak = magnitude;
    }
    if (magnitude >= 32700) {
      ++clipped;
    }
  }

  audio::SoftwareVolume::apply(samples, sampleCount, extraGain);

  int remaining = frames;

  while (remaining > 0) {
    const snd_pcm_sframes_t written = snd_pcm_writei(pcm, samples, remaining);
    if (written == -EPIPE) {
      snd_pcm_prepare(pcm);
      continue;
    }
    if (written == -EAGAIN) {
      snd_pcm_wait(pcm, 100);
      continue;
    }
    if (written < 0) {
      OPENAUTO_LOG(warning) << "[A2dpSink] ALSA write failed: "
                            << snd_strerror(static_cast<int>(written));
      snd_pcm_recover(pcm, static_cast<int>(written), 1);
      break;
    }
    samples += written * kOutChannels;
    remaining -= static_cast<int>(written);
  }
}

}  // namespace

A2dpSink::A2dpSink(QObject* parent) : QObject(parent) {
  // BlueZ only lets a sink acquire the transport while the phone reports
  // "playing" (MediaTransport1.State == "pending"). Watch that state; when the
  // phone starts a new track, acquire again so bluetoothd hands over the
  // stream instead of suspending it five seconds after the phone's START.
  stateTimer_ = new QTimer(this);
  stateTimer_->setInterval(1000);
  connect(stateTimer_, &QTimer::timeout, this, [this]() { watchTransportState(); });
  stateTimer_->start();
}

A2dpSink::~A2dpSink() { unregister(); }

bool A2dpSink::ensureRegistered(const QString& adapterPath) {
  if (adapterPath.isEmpty()) {
    return false;
  }
  if (registered_ && adapterPath_ == adapterPath) {
    return true;
  }

  QDBusConnection bus = QDBusConnection::systemBus();
  if (!bus.isConnected()) {
    OPENAUTO_LOG(warning) << "[A2dpSink] system D-Bus is not available.";
    return false;
  }

  if (registered_) {
    unregister();
  }
  adapterPath_ = adapterPath;

  bus.unregisterObject(kEndpointPath);
  if (!bus.registerObject(kEndpointPath, this, QDBusConnection::ExportAllSlots)) {
    OPENAUTO_LOG(error) << "[A2dpSink] could not export " << kEndpointPath;
    return false;
  }

  QVariantMap properties;
  properties.insert(QStringLiteral("UUID"), QString::fromLatin1(kA2dpSinkUuid));
  properties.insert(QStringLiteral("Codec"), QVariant::fromValue<uchar>(0x00));
  properties.insert(QStringLiteral("Capabilities"), kSbcCapabilities);

  QDBusMessage call = QDBusMessage::createMethodCall(
      QString::fromLatin1(kBluezService), adapterPath,
      QString::fromLatin1(kMediaInterface), QStringLiteral("RegisterEndpoint"));
  call << QVariant::fromValue(QDBusObjectPath(kEndpointPath)) << properties;

  const QDBusMessage reply = bus.call(call, QDBus::Block, 5000);
  if (reply.type() == QDBusMessage::ErrorMessage) {
    // AlreadyExists means a previous registration survived (for example a
    // bluetoothd restart kept the object), which is what we want anyway.
    if (reply.errorName().endsWith(QStringLiteral("AlreadyExists"))) {
      registered_ = true;
      return true;
    }
    OPENAUTO_LOG(warning) << "[A2dpSink] RegisterEndpoint failed: "
                          << reply.errorName().toStdString() << " "
                          << reply.errorMessage().toStdString();
    return false;
  }

  registered_ = true;
  OPENAUTO_LOG(info) << "[A2dpSink] SBC sink endpoint registered on "
                     << adapterPath.toStdString();
  return true;
}

void A2dpSink::unregister() {
  stopStream();

  if (registered_ && !adapterPath_.isEmpty()) {
    QDBusConnection bus = QDBusConnection::systemBus();
    if (bus.isConnected()) {
      QDBusMessage call = QDBusMessage::createMethodCall(
          QString::fromLatin1(kBluezService), adapterPath_,
          QString::fromLatin1(kMediaInterface), QStringLiteral("UnregisterEndpoint"));
      call << QVariant::fromValue(QDBusObjectPath(kEndpointPath));
      bus.call(call, QDBus::Block, 2000);
    }
  }

  QDBusConnection bus = QDBusConnection::systemBus();
  if (bus.isConnected()) {
    bus.unregisterObject(kEndpointPath);
  }
  registered_ = false;
}

QByteArray A2dpSink::SelectConfiguration(const QByteArray& capabilities) {
  if (capabilities.size() < 4) {
    return QByteArray::fromHex("11850235");
  }

  const auto* caps = reinterpret_cast<const uint8_t*>(capabilities.constData());

  // Sampling rate: prefer 48 kHz (no resampling), then 44.1 kHz.
  const uint8_t frequencies = caps[0] & 0xF0;
  uint8_t frequency = 0x10;
  if (frequencies & 0x10) {
    frequency = 0x10;
  } else if (frequencies & 0x20) {
    frequency = 0x20;
  } else if (frequencies & 0x40) {
    frequency = 0x40;
  } else if (frequencies & 0x80) {
    frequency = 0x80;
  }

  // Channel mode bits are the ones BlueZ uses in a2dp-codec-sbc.c:
  // 0x08 mono, 0x04 dual channel, 0x02 stereo, 0x01 joint stereo. The previous
  // mapping picked 0x08 thinking it was joint stereo, so every phone streamed
  // in mono at half the bitrate.
  const uint8_t modes = caps[0] & 0x0F;
  uint8_t mode = 0x01;
  if (modes & 0x01) {
    mode = 0x01;
  } else if (modes & 0x02) {
    mode = 0x02;
  } else if (modes & 0x04) {
    mode = 0x04;
  } else if (modes & 0x08) {
    mode = 0x08;
  }

  // Block length bits: 0x80 four blocks, 0x40 eight, 0x20 twelve, 0x10 sixteen.
  // Sixteen blocks keeps the packet rate low, which the RK3229 copes with far
  // better than four-block frames.
  uint8_t blocks = 0x10;
  if (caps[1] & 0x10) {
    blocks = 0x10;
  } else if (caps[1] & 0x20) {
    blocks = 0x20;
  } else if (caps[1] & 0x40) {
    blocks = 0x40;
  } else if (caps[1] & 0x80) {
    blocks = 0x80;
  }
  const uint8_t subbands = (caps[1] & 0x08) ? 0x08 : 0x04;
  const uint8_t allocation = (caps[1] & 0x01) ? 0x01 : 0x02;

  uint8_t minBitpool = caps[2] >= 2 ? caps[2] : 2;
  uint8_t maxBitpool = caps[3] == 0 || caps[3] > 53 ? 53 : caps[3];
  if (maxBitpool < minBitpool) {
    maxBitpool = minBitpool;
  }

  QByteArray configuration(4, 0);
  configuration[0] = static_cast<char>(frequency | mode);
  configuration[1] = static_cast<char>(blocks | subbands | allocation);
  configuration[2] = static_cast<char>(minBitpool);
  configuration[3] = static_cast<char>(maxBitpool);

  OPENAUTO_LOG(info) << "[A2dpSink] selected SBC configuration "
                     << configuration.toHex().constData();
  return configuration;
}

void A2dpSink::SetConfiguration(const QDBusObjectPath& transport,
                                const QVariantMap& properties) {
  OPENAUTO_LOG(info) << "[A2dpSink] SetConfiguration for "
                     << transport.path().toStdString() << " (codec "
                     << properties.value(QStringLiteral("Codec")).toInt() << ")";

  stopStream();

  if (!transport_.path().isEmpty() && transport_.path() != transport.path()) {
    QDBusConnection bus = QDBusConnection::systemBus();
    if (bus.isConnected()) {
      QDBusMessage call = QDBusMessage::createMethodCall(
          QString::fromLatin1(kBluezService), transport_.path(),
          QString::fromLatin1(kMediaTransportInterface), QStringLiteral("Release"));
      bus.call(call, QDBus::Block, 2000);
    }
  }

  transport_ = transport;
  transportState_.clear();
  lastAcquireMs_ = 0;
  idleTicks_ = 0;
  transportVolume_.store(127);

  // The phone tells BlueZ its volume through AVRCP; BlueZ republishes it as
  // MediaTransport1.Volume. Track it through PropertiesChanged and pick up the
  // current value once.
  connectTransportSignals(transport.path());
  const QVariantMap current = queryTransportProperties();
  const auto initial = current.constFind(QStringLiteral("Volume"));
  if (initial != current.constEnd()) {
    updateTransportVolume(initial.value());
  }

  // Do not acquire here. BlueZ moves the transport to "pending" only when the
  // phone's AVRCP status becomes "playing"; acquiring before that starts the
  // stream from the wrong side and leaves it without an owner, so bluetoothd
  // suspends it five seconds after the phone begins sending. watchTransportState()
  // acquires as soon as the transport actually becomes pending.
  OPENAUTO_LOG(info) << "[A2dpSink] waiting for the phone to start playing";
}

void A2dpSink::ClearConfiguration(const QDBusObjectPath& transport) {
  OPENAUTO_LOG(info) << "[A2dpSink] ClearConfiguration for "
                     << transport.path().toStdString();

  if (!transport_.path().isEmpty() && transport.path() != transport_.path()) {
    return;
  }

  stopStream();

  QDBusConnection bus = QDBusConnection::systemBus();
  if (bus.isConnected() && !transport_.path().isEmpty()) {
    QDBusMessage call = QDBusMessage::createMethodCall(
        QString::fromLatin1(kBluezService), transport_.path(),
        QString::fromLatin1(kMediaTransportInterface), QStringLiteral("Release"));
    bus.call(call, QDBus::Block, 2000);
  }
  transport_ = QDBusObjectPath();
  transportState_.clear();
  lastAcquireMs_ = 0;
  transportVolume_.store(127);
  disconnectTransportSignals();
}

void A2dpSink::Release() {
  OPENAUTO_LOG(info) << "[A2dpSink] endpoint released by bluetoothd";
  stopStream();
  transport_ = QDBusObjectPath();
  transportState_.clear();
  lastAcquireMs_ = 0;
  transportVolume_.store(127);
  disconnectTransportSignals();
  registered_ = false;
}

QVariantMap A2dpSink::queryTransportProperties() const {
  if (transport_.path().isEmpty()) {
    return {};
  }

  QDBusConnection bus = QDBusConnection::systemBus();
  if (!bus.isConnected()) {
    return {};
  }

  // One round trip returns both State and Volume.
  QDBusMessage call = QDBusMessage::createMethodCall(
      QString::fromLatin1(kBluezService), transport_.path(),
      QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("GetAll"));
  call << QString::fromLatin1(kMediaTransportInterface);

  const QDBusMessage reply = bus.call(call, QDBus::Block, 500);
  if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().isEmpty()) {
    return {};
  }

  QVariantMap properties =
      qdbus_cast<QVariantMap>(reply.arguments().value(0));
  return properties;
}

void A2dpSink::updateTransportVolume(const QVariant& raw) {
  // a{sv} values can arrive wrapped in a QDBusVariant depending on the path.
  QVariant value = raw;
  if (value.userType() == qMetaTypeId<QDBusVariant>()) {
    value = value.value<QDBusVariant>().variant();
  }

  bool ok = false;
  const int volume = value.toInt(&ok);
  if (!ok) {
    return;
  }

  const int clamped = std::clamp(volume, 0, 127);
  if (clamped == transportVolume_.load()) {
    return;
  }
  transportVolume_.store(clamped);

  // AVRCP absolute volume is 0..127 in 0.5 dB steps, 127 = 0 dB.
  const double db = (clamped - 127) * 0.5;
  OPENAUTO_LOG(info) << "[A2dpSink] phone volume " << clamped << "/127 ("
                     << (clamped == 0 ? std::string("-inf")
                                      : std::to_string(static_cast<int>(std::lround(db))))
                     << " dB)";
}

void A2dpSink::onTransportPropertiesChanged(const QString& interfaceName,
                                            const QVariantMap& changedProperties,
                                            const QStringList& invalidatedProperties) {
  if (interfaceName != QString::fromLatin1(kMediaTransportInterface)) {
    return;
  }
  if (invalidatedProperties.contains(QStringLiteral("Volume"))) {
    // Keep the last value; BlueZ re-emits the real one when it is known.
    return;
  }
  const auto it = changedProperties.constFind(QStringLiteral("Volume"));
  if (it != changedProperties.constEnd()) {
    updateTransportVolume(it.value());
  }
}

void A2dpSink::connectTransportSignals(const QString& transportPath) {
  if (transportPath.isEmpty()) {
    return;
  }
  if (signalsTransportPath_ == transportPath) {
    return;
  }

  disconnectTransportSignals();

  const bool connected = QDBusConnection::systemBus().connect(
      QString::fromLatin1(kBluezService), transportPath,
      QStringLiteral("org.freedesktop.DBus.Properties"),
      QStringLiteral("PropertiesChanged"), this,
      SLOT(onTransportPropertiesChanged(QString, QVariantMap, QStringList)));
  if (connected) {
    signalsTransportPath_ = transportPath;
  }
}

void A2dpSink::disconnectTransportSignals() {
  if (signalsTransportPath_.isEmpty()) {
    return;
  }
  QDBusConnection::systemBus().disconnect(
      QString::fromLatin1(kBluezService), signalsTransportPath_,
      QStringLiteral("org.freedesktop.DBus.Properties"),
      QStringLiteral("PropertiesChanged"), this,
      SLOT(onTransportPropertiesChanged(QString, QVariantMap, QStringList)));
  signalsTransportPath_.clear();
}

void A2dpSink::watchTransportState() {
  const QVariantMap properties = queryTransportProperties();
  if (properties.isEmpty()) {
    return;
  }

  const auto volume = properties.constFind(QStringLiteral("Volume"));
  if (volume != properties.constEnd()) {
    updateTransportVolume(volume.value());
  }

  const QString state = properties.value(QStringLiteral("State")).toString();
  if (state.isEmpty()) {
    return;
  }

  if (state != transportState_) {
    OPENAUTO_LOG(info) << "[A2dpSink] transport state " << state.toStdString();
    transportState_ = state;
  }

  if (state == QStringLiteral("pending")) {
    // "pending" means the phone is playing but no sink owns the transport.
    // Acquire now: this cancels bluetoothd's five second suspend timer.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!acquiring_ && now - lastAcquireMs_ >= 1200) {
      retryAcquireNow();
    }
  } else if (state == QStringLiteral("idle")) {
    // The phone paused (or released) the stream; stop holding ALSA open, but
    // only after it stays idle for a few ticks so AVRCP status flaps do not
    // tear the stream down mid-song.
    if (running_.load() && ++idleTicks_ >= 3) {
      stopStream();
      idleTicks_ = 0;
    }
  } else {
    idleTicks_ = 0;
  }
}

void A2dpSink::retryAcquireNow() {
  if (transport_.path().isEmpty() || acquiring_) {
    return;
  }
  acquiring_ = true;
  lastAcquireMs_ = QDateTime::currentMSecsSinceEpoch();
  acquireTransport(transport_.path());
}

void A2dpSink::acquireTransport(const QString& transportPath) {
  if (transportPath.isEmpty() || transport_.path() != transportPath) {
    acquiring_ = false;
    return;
  }

  QDBusConnection bus = QDBusConnection::systemBus();
  QDBusMessage call = QDBusMessage::createMethodCall(
      QString::fromLatin1(kBluezService), transportPath,
      QString::fromLatin1(kMediaTransportInterface), QStringLiteral("Acquire"));

  // Async: Acquire can take a while when bluetoothd is still handshaking, and
  // this runs from the UI thread's state watcher.
  auto* watcher = new QDBusPendingCallWatcher(bus.asyncCall(call, 6000), this);
  connect(watcher, &QDBusPendingCallWatcher::finished, this,
          [this, watcher, transportPath]() {
            watcher->deleteLater();
            acquiring_ = false;

            const QDBusMessage reply = watcher->reply();
            if (reply.type() == QDBusMessage::ErrorMessage ||
                reply.arguments().isEmpty()) {
              // NotAuthorized is normal until the phone reports "playing"; the
              // state watcher retries.
              OPENAUTO_LOG(debug) << "[A2dpSink] Acquire rejected: "
                                  << reply.errorMessage().toStdString();
              return;
            }
            if (transport_.path() != transportPath) {
              return;
            }

            const QDBusUnixFileDescriptor descriptor =
                qdbus_cast<QDBusUnixFileDescriptor>(reply.arguments().at(0));
            if (!descriptor.isValid()) {
              OPENAUTO_LOG(warning)
                  << "[A2dpSink] transport returned an invalid file descriptor.";
              return;
            }

            const int fd = ::dup(descriptor.fileDescriptor());
            if (fd < 0) {
              OPENAUTO_LOG(warning) << "[A2dpSink] could not duplicate transport fd: "
                                    << std::strerror(errno);
              return;
            }

            const uint16_t mtu =
                reply.arguments().size() > 1
                    ? static_cast<uint16_t>(reply.arguments().at(1).toUInt())
                    : 0;

            if (running_.load() && fd_ >= 0) {
              // The reader already owns this transport socket. Keeping it
              // avoids an audible gap; the new descriptor only satisfies
              // BlueZ's ownership bookkeeping.
              ::close(fd);
              OPENAUTO_LOG(info) << "[A2dpSink] transport re-acquired, stream kept";
              return;
            }

            OPENAUTO_LOG(info) << "[A2dpSink] transport acquired";
            startStream(fd, mtu);
          });
}

void A2dpSink::startStream(int fd, uint16_t readMtu) {
  stopStream();
  fd_ = fd;
  readMtu_ = readMtu;
  running_ = true;
  thread_ = std::thread(&A2dpSink::streamLoop, this);
  OPENAUTO_LOG(info) << "[A2dpSink] streaming started (mtu " << readMtu << ")";
}

void A2dpSink::stopStream() {
  running_ = false;
  if (thread_.joinable()) {
    thread_.join();
  }
  if (fd_ >= 0) {
    ::close(fd_);
    fd_ = -1;
  }
}

void A2dpSink::streamLoop() {
  const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_SBC);
  if (codec == nullptr) {
    OPENAUTO_LOG(error) << "[A2dpSink] FFmpeg has no SBC decoder; cannot play "
                           "Bluetooth audio.";
    running_ = false;
    return;
  }

  AVCodecContext* decoder = avcodec_alloc_context3(codec);
  AVFrame* frame = av_frame_alloc();
  AVPacket* packet = av_packet_alloc();
  SwrContext* resampler = nullptr;
  int resamplerRate = 0;
  int resamplerChannels = 0;
  AVSampleFormat resamplerFormat = AV_SAMPLE_FMT_NONE;
  snd_pcm_t* pcm = openOutputPcm();
  std::vector<uint8_t> output;
  bool announced = false;
  quint64 receivedBytes = 0;
  quint64 writtenFrames = 0;
  uint32_t peak = 0;
  uint64_t clipped = 0;
  auto lastStats = std::chrono::steady_clock::now();

  if (decoder == nullptr || avcodec_open2(decoder, codec, nullptr) < 0 ||
      frame == nullptr || packet == nullptr) {
    OPENAUTO_LOG(error) << "[A2dpSink] could not initialise the SBC decoder.";
    running_ = false;
  }

  while (running_) {
    pollfd descriptor{fd_, POLLIN, 0};
    const int ready = poll(&descriptor, 1, 200);
    if (ready < 0) {
      if (errno == EINTR) {
        continue;
      }
      OPENAUTO_LOG(warning) << "[A2dpSink] poll failed: " << std::strerror(errno);
      break;
    }
    if (ready == 0) {
      continue;
    }
    if (!(descriptor.revents & POLLIN)) {
      OPENAUTO_LOG(info) << "[A2dpSink] transport closed (revents "
                         << descriptor.revents << ")";
      break;
    }

    uint8_t buffer[4096];
    const ssize_t received = ::read(fd_, buffer, sizeof(buffer));
    if (received < 0) {
      if (errno == EINTR || errno == EAGAIN) {
        continue;
      }
      OPENAUTO_LOG(warning) << "[A2dpSink] transport read failed: "
                            << std::strerror(errno);
      break;
    }
    if (received == 0) {
      OPENAUTO_LOG(info) << "[A2dpSink] transport reached end of stream";
      break;
    }
    receivedBytes += static_cast<quint64>(received);

    const auto now = std::chrono::steady_clock::now();
    if (now - lastStats >= std::chrono::seconds(15)) {
      OPENAUTO_LOG(info) << "[A2dpSink] stream stats: rx=" << receivedBytes
                         << " bytes, out=" << writtenFrames << " frames, peak="
                         << peak << ", clipped=" << clipped << ", phone volume="
                         << transportVolume_.load() << "/127";
      lastStats = now;
      peak = 0;
      clipped = 0;
    }
    if (received < 12) {
      continue;
    }

    // A2DP media packets carry a 12-byte RTP header (plus CSRCs/extension).
    size_t offset = 12 + 4 * (buffer[0] & 0x0F);
    if ((buffer[0] & 0x10) != 0) {
      if (static_cast<size_t>(received) < offset + 4) {
        continue;
      }
      const unsigned extensionWords =
          (static_cast<unsigned>(buffer[offset + 2]) << 8) | buffer[offset + 3];
      offset += 4 + 4 * extensionWords;
    }
    if (static_cast<size_t>(received) <= offset) {
      continue;
    }

    size_t position = offset;
    while (position + 4 <= static_cast<size_t>(received)) {
      if (buffer[position] != 0x9C) {
        ++position;
        continue;
      }
      const SbcFrameInfo info =
          parseSbcHeader(buffer + position, static_cast<size_t>(received) - position);
      if (info.length == 0) {
        break;
      }

      // The decoder copies this into the frames it hands back and uses it for
      // its own sanity checks; the SBC header is the only place it comes from.
      decoder->sample_rate = info.sampleRate;

      packet->data = buffer + position;
      packet->size = static_cast<int>(info.length);

      int result = avcodec_send_packet(decoder, packet);
      if (result == AVERROR(EAGAIN)) {
        while (avcodec_receive_frame(decoder, frame) == 0) {
          av_frame_unref(frame);
        }
        result = avcodec_send_packet(decoder, packet);
      }
      if (result >= 0) {
        while (avcodec_receive_frame(decoder, frame) == 0) {
          const int inRate =
              frame->sample_rate > 0 ? frame->sample_rate : info.sampleRate;
          const int inChannels = frame->ch_layout.nb_channels > 0
                                     ? frame->ch_layout.nb_channels
                                     : info.channels;
          const auto inFormat = static_cast<AVSampleFormat>(frame->format);
          if (inRate <= 0 || inChannels <= 0) {
            av_frame_unref(frame);
            continue;
          }

          if (!announced) {
            announced = true;
            OPENAUTO_LOG(info) << "[A2dpSink] decoding SBC " << inRate << " Hz, "
                               << inChannels << " ch -> " << kOutRate << " Hz stereo";
          }

          // A new phone (or a new stream from the same phone) can pick another
          // sample rate or channel mode, so rebuild the converter whenever the
          // input format changes instead of reusing a stale one.
          if (resampler == nullptr || inRate != resamplerRate ||
              inChannels != resamplerChannels || inFormat != resamplerFormat) {
            if (resampler != nullptr) {
              swr_free(&resampler);
            }

            AVChannelLayout inLayout{};
            if (frame->ch_layout.nb_channels > 0) {
              av_channel_layout_copy(&inLayout, &frame->ch_layout);
            } else {
              av_channel_layout_default(&inLayout, inChannels);
            }
            AVChannelLayout outLayout{};
            av_channel_layout_default(&outLayout, kOutChannels);

            const bool ok =
                swr_alloc_set_opts2(&resampler, &outLayout, AV_SAMPLE_FMT_S16,
                                    kOutRate, &inLayout, inFormat, inRate, 0,
                                    nullptr) >= 0 &&
                swr_init(resampler) >= 0;
            av_channel_layout_uninit(&inLayout);
            av_channel_layout_uninit(&outLayout);

            if (!ok) {
              OPENAUTO_LOG(error) << "[A2dpSink] cannot initialise the resampler "
                                     "for " << inRate << " Hz, " << inChannels
                                  << " ch.";
              swr_free(&resampler);
              av_frame_unref(frame);
              break;
            }
            resamplerRate = inRate;
            resamplerChannels = inChannels;
            resamplerFormat = inFormat;
          }

          const int capacity = static_cast<int>(av_rescale_rnd(
              swr_get_delay(resampler, resamplerRate) + frame->nb_samples,
              kOutRate, resamplerRate, AV_ROUND_UP));
          output.resize(static_cast<size_t>(capacity + 32) * kOutChannels *
                        sizeof(int16_t));

          uint8_t* outData = output.data();
          const uint8_t* inputs[AV_NUM_DATA_POINTERS] = {};
          for (int channel = 0; channel < inChannels && channel < AV_NUM_DATA_POINTERS;
               ++channel) {
            inputs[channel] = frame->extended_data[channel];
          }
          const int converted =
              swr_convert(resampler, &outData, capacity + 32, inputs, frame->nb_samples);
          if (converted > 0 && pcm != nullptr) {
            writePcm(pcm, output.data(), converted,
                     transportVolumeGain(transportVolume_.load()), peak, clipped);
            writtenFrames += static_cast<quint64>(converted);
          }

          av_frame_unref(frame);
        }
      }

      position += info.length;
    }
  }

  if (pcm != nullptr) {
    snd_pcm_drop(pcm);
    snd_pcm_close(pcm);
  }
  if (resampler != nullptr) {
    swr_free(&resampler);
  }
  av_packet_free(&packet);
  av_frame_free(&frame);
  avcodec_free_context(&decoder);
  running_ = false;
  OPENAUTO_LOG(info) << "[A2dpSink] streaming stopped (rx=" << receivedBytes
                     << " bytes, out=" << writtenFrames << " frames)";
}

}  // namespace f1x::openauto::autoapp::bluetooth
