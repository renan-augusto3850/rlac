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

#ifndef RLAC_LPC_HPP
#define RLAC_LPC_HPP

#include "definitions.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

PredictorResults test_predictor(const std::vector<int32_t> &samples,
                                const size_t &block_start,
                                const size_t &block_end, int a1, int a2);

PredictorResults select_best_predictor_alternative(
    const std::vector<int32_t> &samples, const Features &sliding_features,
    const size_t &block_start, const size_t &block_end);

DurbinResultsPredictor
select_order_by_durbin(const std::vector<int32_t> &samples,
                       const RLAC_CompressionSpeed &compression_speed,
                       const size_t &block_start, const size_t &block_end);

inline int64_t predict(const SelectedPredictor &p,
                       const std::vector<int32_t> &samples, const size_t &i,
                       const std::vector<int64_t> &coeffs) {
  if (p <= LPC_32) {
    int64_t sum = 0;
    for (uint8_t j = 0; j <= static_cast<uint8_t>(p); ++j)
      sum += coeffs[j] * samples[i - j - 1];
    return sum >> S;
  }
  switch (p) {
  case DELTA:
    return samples[i - 1];
  case COEFF_2:
    return 2 * static_cast<int64_t>(samples[i - 1]) -
           static_cast<int64_t>(samples[i - 2]);
  case COEFF_NEGATIVE_1:
    return -static_cast<int64_t>(samples[i - 1]);
  default:
    return 0;
  }
}

std::vector<int64_t>
LPC_encoder(const std::vector<int32_t> &samples,
            const SelectedPredictor &predictor,
            const std::vector<int64_t> &predictor_coefficients,
            const size_t &block_start = 0, const size_t &end = 0);

std::vector<int32_t>
LPC_decoder(const std::vector<int32_t> &warmups,
            const std::vector<int64_t> &residuals, const uint8_t &predictor,
            const std::vector<int64_t> &predictor_coefficients,
            const size_t &total_samples);

std::vector<int16_t> LPC_2_decoder(const std::vector<int16_t> &samples,
                                   int64_t a1, int64_t a2);

#endif
