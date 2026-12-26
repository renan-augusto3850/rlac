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

#ifndef RLAC_FRAMES_HPP
#define RLAC_FRAMES_HPP

#include "definitions.hpp"
#include <cstdint>
#include <vector>

namespace rlac::frames {
std::vector<RawFrame>
generate_frames_from_samples(const std::vector<int32_t> &samples,
                             const uint8_t &num_channels,
                             const uint8_t &bits_per_sample = 16);
} // namespace rlac::frames

#endif
