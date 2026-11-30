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

#include <cstdint>

namespace f1x::openauto::autoapp::audio {

// Process-wide software volume.
//
// The RK3229 HDMI/analog cards expose no ALSA mixer controls, so "amixer set
// Master" silently does nothing. Every PCM path in the app (Android Auto,
// Bluetooth A2DP and the local player) runs its samples through this gain
// instead, which also means the slider works regardless of the output device.
class SoftwareVolume {
 public:
  // percent is clamped to 0..100.
  static void setPercent(int percent);
  static int percent();

  // In-place gain for interleaved signed 16-bit samples.
  static void apply(int16_t* samples, int sampleCount);
  // In-place gain for interleaved signed 32-bit samples.
  static void apply(int32_t* samples, int sampleCount);

  // Same, with a second gain in the 0..256 range (256 = no extra attenuation)
  // multiplied into the configured percent. Used by the Bluetooth A2DP path to
  // follow the phone's own volume slider on top of the head unit volume.
  static void apply(int16_t* samples, int sampleCount, int extraGain);
  static void apply(int32_t* samples, int sampleCount, int extraGain);

 private:
  // 0..256, where 256 is unity gain.
  static int gain();
};

}  // namespace f1x::openauto::autoapp::audio
