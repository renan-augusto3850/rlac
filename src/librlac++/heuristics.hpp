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

#ifndef RLAC_HEURISTICS
#define RLAC_HEURISTICS

#include "definitions.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rlac::heuristics {
Features calculate_features(const std::vector<int32_t> &samples,
                            const uint8_t &bits_per_sample,
                            const size_t &start);
Features calculate_features(const std::vector<int32_t> &samples,
                            const uint8_t &bits_per_sample, const size_t &start,
                            const size_t &end);
float calculate_score(const Features &prev, const Features &current);
} // namespace rlac::heuristics

#endif
