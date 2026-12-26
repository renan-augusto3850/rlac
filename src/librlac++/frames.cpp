/*
 * Copyright 2026 Renan Augusto
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "frames.hpp"
#include "definitions.hpp"
#include "multichannel.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

std::vector<RawFrame>
rlac::frames::generate_frames_from_samples(const std::vector<int32_t> &samples,
                                           const uint8_t &num_channels,
                                           const uint8_t &bits_per_sample) {
  std::vector<RawFrame> frames;

  const size_t frame_size = MAX_SAMPLES_PER_FRAME * num_channels;

  for (size_t i = 0; i < samples.size(); i += frame_size) {
    size_t slice_size = std::min(frame_size, samples.size() - i);
    uint16_t num_samples = slice_size / num_channels;

    std::vector<std::vector<int32_t>> channels =
        rlac::multichannel::deinterleave(samples, num_channels, i,
                                         i + slice_size);

    MultiChannelData encoded_channels =
        rlac::multichannel::encode_stereo(channels, bits_per_sample);

    frames.push_back(RawFrame{num_samples, encoded_channels});
  }

  return frames;
}
