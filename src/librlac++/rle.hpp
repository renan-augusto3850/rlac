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

#ifndef RLAC_RLE_HPP
#define RLAC_RLE_HPP

#include <cstddef>
#include <cstdint>
#include <vector>

struct RLE_value {
  size_t repetition;
  size_t position;
  uint64_t value;
};

size_t count_value(const std::vector<uint64_t> &samples, uint64_t value,
                   size_t i, const std::vector<uint8_t> &ks);

void emit_rle(std::vector<RLE_value> &result, size_t repetition_value,
              size_t position_value, const uint64_t &value, const uint8_t k);

std::vector<RLE_value> RLE_encoder(const std::vector<uint64_t> &samples,
                                   const std::vector<uint8_t> &ks);

#endif
