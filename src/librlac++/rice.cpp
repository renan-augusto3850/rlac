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

#include "rice.hpp"
#include "definitions.hpp"
#include "lpc.hpp"
#include "zigzag.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

uint64_t calculate_block_rice_bits(const std::vector<int32_t> &samples,
                                   const SelectedPredictor &predictor,
                                   const std::vector<int64_t> &coefficients,
                                   const size_t &block_start,
                                   const size_t &block_end,
                                   const std::vector<uint8_t> &ks) {
  uint64_t total_bits = 0;
  uint8_t order = rlac::predictor::INFO[predictor].order;

  for (size_t i = block_start + order; i < block_end; i++) {
    const size_t res_idx = i - (block_start + order);
    const uint8_t k = ks[res_idx / RICE_PARTITION_SIZE];

    int64_t pred = predict(predictor, samples, i, coefficients);
    uint64_t residual = zigzag_in(samples[i] - pred);
    total_bits += (residual >> k) + k + 1;
  }

  return total_bits;
}

std::vector<uint8_t> calculate_k_by_the_best_cost(
    const std::vector<int32_t> &samples,
    const PredictorResults &selected_predictor, uint64_t &total_bits,
    const uint8_t &bits_per_sample, const size_t &block_start,
    const size_t &block_end) {
  uint64_t costs[32] = {0};

  std::vector<uint8_t> ks;

  uint8_t order = rlac::predictor::INFO[selected_predictor.predictor].order;

  size_t num_res = (block_end - block_start) - order;
  ks.reserve((num_res + RICE_PARTITION_SIZE - 1) / RICE_PARTITION_SIZE);

  for (size_t part_start = block_start + order; part_start < block_end;
       part_start += RICE_PARTITION_SIZE) {
    size_t part_end = std::min(block_end, part_start + RICE_PARTITION_SIZE);

    size_t part_size = part_end - part_start;

    memset(costs, 0, sizeof(costs));

    const uint8_t max_k = std::min(30, bits_per_sample + 2);

    uint64_t max_zz = 0;

    for (size_t i = part_start; i < part_end; ++i) {

      int64_t pred = predict(selected_predictor.predictor, samples, i,
                             selected_predictor.predictor_coefficients);
      uint64_t residual = zigzag_in(samples[i] - pred);

      max_zz = std::max(max_zz, residual);

      for (size_t k = 0; k < max_k; k++) {
        costs[k] += (residual >> k) + k + 1;
      }
    }

    if (costs[0] == (part_size)) {
      ks.push_back(31);
      continue;
    }

    uint64_t best_cost = UINT64_MAX;
    size_t best_k = 0;

    uint8_t raw_bits = 0;

    while (raw_bits < 63 && max_zz >= (uint64_t(1) << raw_bits)) {
      raw_bits++;
    }

    for (size_t k = 0; k < max_k; k++) {
      if (costs[k] < best_cost) {
        best_cost = costs[k];
        best_k = k;
      }
    }

    uint64_t verbatim_cost = 6 + (part_size * raw_bits);

    if (verbatim_cost < best_cost) {
      best_k = 30;
      best_cost = verbatim_cost;
    }

    total_bits += best_cost;

    ks.push_back(best_k);
  }

  return ks;
}
