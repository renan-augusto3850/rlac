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

#include "rle.hpp"
#include "definitions.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

size_t count_value(const std::vector<uint64_t> &samples, uint64_t value,
                   size_t i, const std::vector<uint8_t> &ks) {
  size_t repetition_value = 1;
  for (size_t j = i; j + 1 < samples.size(); j++) {
    if (ks[(j + 1) / RICE_PARTITION_SIZE] >= 30) {
      break;
    }
    if (value == samples[j + 1]) {
      repetition_value++;
    } else {
      break;
    }
  }
  return repetition_value;
}

void emit_rle(std::vector<RLE_value> &result, size_t repetition_value,
              size_t position_value, const uint64_t &value, const uint8_t k) {
  const uint64_t q = value >> k;
  const uint64_t rle_cost = q + 6 + k;

  while (repetition_value > 7) {
    const uint64_t raw_rice_cost = (q + 2 + k) * 7;
    if (rle_cost < raw_rice_cost) {
      result.push_back({7, position_value, value});
    }
    position_value += 7;
    repetition_value -= 7;
  }

  if (repetition_value >= 2) {
    const uint64_t raw_rice_cost = (q + 2 + k) * repetition_value;
    if (rle_cost < raw_rice_cost) {
      result.push_back({repetition_value, position_value, value});
    }
  }
}

std::vector<RLE_value> RLE_encoder(const std::vector<uint64_t> &samples,
                                   const std::vector<uint8_t> &ks) {
  std::vector<RLE_value> result;
  if (samples.size() < 2) {
    return result;
  }

  for (size_t i = 0; i < samples.size() - 1; i++) {
    if (ks[i / RICE_PARTITION_SIZE] >= 30) {
      continue;
    }
    uint64_t value = samples[i];
    size_t repetition_value = count_value(samples, value, i, ks);

    if (repetition_value >= 2) {
      emit_rle(result, repetition_value, i, value, ks[i / RICE_PARTITION_SIZE]);
    }

    i += repetition_value - 1;
  }

  return result;
}
