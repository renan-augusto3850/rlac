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

#ifndef RLAC_MULTICHANNEL_HPP
#define RLAC_MULTICHANNEL_HPP

#include "definitions.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rlac::multichannel {
std::vector<std::vector<int32_t>>
deinterleave(const std::vector<int32_t> &samples, const uint8_t &num_channels);

std::vector<std::vector<int32_t>>
deinterleave(const std::vector<int32_t> &samples, const uint8_t &num_channels,
             const size_t &start, const size_t &end);

std::vector<int32_t>
interleave(const std::vector<std::vector<int32_t>> &channels);

MultiChannelData
encode_stereo(const std::vector<std::vector<int32_t>> &channels,
              const uint8_t &bits_per_sample);

std::vector<std::vector<int32_t>>
decode_stereo(const std::vector<std::vector<int32_t>> &channels,
              const std::vector<StereoMode> &stereo_modes);
} // namespace rlac::multichannel

#endif
