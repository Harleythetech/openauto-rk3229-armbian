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

#include <f1x/openauto/autoapp/Audio/SoftwareVolume.hpp>
#include <atomic>
#include <algorithm>

namespace f1x::openauto::autoapp::audio {

namespace {
std::atomic<int> g_percent{80};
constexpr int kUnity = 256;
}  // namespace

void SoftwareVolume::setPercent(int percent) {
  g_percent.store(std::clamp(percent, 0, 100), std::memory_order_relaxed);
}

int SoftwareVolume::percent() {
  return g_percent.load(std::memory_order_relaxed);
}

int SoftwareVolume::gain() {
  return (g_percent.load(std::memory_order_relaxed) * kUnity + 50) / 100;
}

void SoftwareVolume::apply(int16_t* samples, int sampleCount) {
  apply(samples, sampleCount, kUnity);
}

void SoftwareVolume::apply(int16_t* samples, int sampleCount, int extraGain) {
  if (samples == nullptr) {
    return;
  }

  int gain = SoftwareVolume::gain();
  if (extraGain < kUnity) {
    gain = (gain * std::clamp(extraGain, 0, kUnity) + 128) >> 8;
  }
  if (gain >= kUnity) {
    return;
  }
  if (gain <= 0) {
    std::fill(samples, samples + sampleCount, int16_t{0});
    return;
  }
  for (int i = 0; i < sampleCount; ++i) {
    samples[i] = static_cast<int16_t>(
        (static_cast<int32_t>(samples[i]) * gain) >> 8);
  }
}

void SoftwareVolume::apply(int32_t* samples, int sampleCount) {
  apply(samples, sampleCount, kUnity);
}

void SoftwareVolume::apply(int32_t* samples, int sampleCount, int extraGain) {
  if (samples == nullptr) {
    return;
  }

  int gain = SoftwareVolume::gain();
  if (extraGain < kUnity) {
    gain = (gain * std::clamp(extraGain, 0, kUnity) + 128) >> 8;
  }
  if (gain >= kUnity) {
    return;
  }
  if (gain <= 0) {
    std::fill(samples, samples + sampleCount, int32_t{0});
    return;
  }
  for (int i = 0; i < sampleCount; ++i) {
    samples[i] = static_cast<int32_t>(
        (static_cast<int64_t>(samples[i]) * gain) >> 8);
  }
}

}  // namespace f1x::openauto::autoapp::audio
