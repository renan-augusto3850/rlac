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

#include "lpc.hpp"
#include "definitions.hpp"
#include "durbin.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

PredictorResults test_predictor(const std::vector<int32_t> &samples,
                                const size_t &block_start,
                                const size_t &block_end, int a1, int a2) {
  uint64_t sum_abs_residuals = 0;
  std::vector<int64_t> residuals;

  size_t samples_limiter = std::min(samples.size(), block_end);
  if (samples_limiter <= block_start + 2) {
    PredictorResults predictor_result;
    predictor_result.predictor = UNDEFINED;
    predictor_result.k = 300;
    return predictor_result;
  }

  residuals.reserve(samples_limiter - (block_start + 2));

  for (size_t i = block_start + 2; i < samples_limiter; i++) {
    int64_t prev = a1 * samples[i - 1] - a2 * samples[i - 2];

    int64_t residual = samples[i] - prev;

    residuals.push_back(residual);

    if (static_cast<size_t>(std::abs(residual)) > MAX_RESIDUAL_THRESHOLD) {
      PredictorResults predictor_result;
      predictor_result.predictor = UNDEFINED;
      predictor_result.k = 300;

      return predictor_result;
    }

    sum_abs_residuals += std::abs(residual);
  }

  int32_t mean = sum_abs_residuals / (samples_limiter - (block_start + 2));

  PredictorResults predictor_result;
  predictor_result.predictor = UNDEFINED;
  predictor_result.k = mean == 0 ? 0 : calculate_k_by_the_mean(mean);
  predictor_result.residuals = residuals;

  return predictor_result;
}

PredictorResults select_best_predictor_alternative(
    const std::vector<int32_t> &samples, const Features &sliding_features,
    const size_t &block_start, const size_t &block_end) {
  PredictorResults predictor_result;
  predictor_result.predictor = UNDEFINED;

  if (sliding_features.norm_delta < 0.5) {
    predictor_result = test_predictor(samples, block_start, block_end, 1, 0);

    if (predictor_result.k == 0) {
      predictor_result.predictor = DELTA;

      return predictor_result;
    }

    predictor_result = test_predictor(samples, block_start, block_end, 2, 1);

    if (predictor_result.k == 0) {
      predictor_result.predictor = COEFF_2;

      return predictor_result;
    }

    predictor_result = test_predictor(samples, block_start, block_end, -1, 0);

    if (predictor_result.k == 0) {
      predictor_result.predictor = COEFF_NEGATIVE_1;

      return predictor_result;
    }
  }

  predictor_result.predictor = UNDEFINED;

  return predictor_result;
}

DurbinResultsPredictor
select_order_by_durbin(const std::vector<int32_t> &samples,
                       const RLAC_CompressionSpeed &compression_speed,
                       const size_t &block_start, const size_t &block_end) {
  if (block_end <= block_start + MAX_ORDER) {
    return {RAW, {}};
  }

  uint8_t max_order = 8;

  if (compression_speed == RLAC_NORMAL) {
    max_order = 16;
  } else if (compression_speed == RLAC_SLOW) {
    max_order = 26;
  }

  DurbinResults durbin_res = durbin(samples, max_order, block_start, block_end);

  if (durbin_res.error_energy.empty() || durbin_res.error_energy[0] <= 1e-9 ||
      durbin_res.coefficients_by_order.empty()) {
    return {RAW, {}};
  }

  const double N = static_cast<double>(block_end - block_start);
  double best_score =
      N * 0.5 * std::log2(std::max(1.0, durbin_res.error_energy[0] / N));
  DurbinResultsPredictor best_pred;
  best_pred.predictor = RAW;
  best_pred.predictor_coefficients = {};

  for (size_t i = 0; i < durbin_res.coefficients_by_order.size(); ++i) {
    double error = durbin_res.error_energy[i + 1] / durbin_res.error_energy[0];
    if (std::isnan(error)) {
      continue;
    }

    const size_t m = i + 1;
    const double residual_bits =
        (N - m) * 0.5 *
        std::log2(std::max(1.0, durbin_res.error_energy[m] / N));
    const double header_bits = m * 33.0;
    const double total_score = residual_bits + header_bits;

    if (best_score > total_score) {
      best_score = total_score;
      best_pred.predictor = static_cast<SelectedPredictor>(i);
      best_pred.predictor_coefficients = durbin_res.coefficients_by_order[i];
    }
  }

  return best_pred;
}

std::vector<int64_t>
LPC_encoder(const std::vector<int32_t> &samples,
            const SelectedPredictor &predictor,
            const std::vector<int64_t> &predictor_coefficients,
            const size_t &block_start, const size_t &end) {
  std::vector<int64_t> result;
  result.reserve(end - block_start);

  for (size_t i = block_start + rlac::predictor::INFO[predictor].order; i < end;
       i++) {

    int64_t pred = predict(predictor, samples, i, predictor_coefficients);

    result.push_back(samples[i] - pred);
  }

  return result;
}

std::vector<int32_t>
LPC_decoder(const std::vector<int32_t> &warmups,
            const std::vector<int64_t> &residuals, const uint8_t &predictor,
            const std::vector<int64_t> &predictor_coefficients,
            const size_t &total_samples) {
  std::vector<int32_t> result(warmups.begin(), warmups.end());

  uint8_t order = rlac::predictor::INFO[predictor].order;

  for (size_t i = order; i < total_samples + warmups.size(); i++) {

    int64_t pred = predict(static_cast<SelectedPredictor>(predictor), result, i,
                           predictor_coefficients);

    result.push_back(static_cast<int32_t>(residuals[i - order] + pred));
  }

  return result;
}

std::vector<int16_t> LPC_2_decoder(const std::vector<int16_t> &samples,
                                   int64_t a1, int64_t a2) {
  std::vector<int16_t> result = {samples[0], samples[1]};

  for (size_t i = 2; i < samples.size(); i++) {
    int prev = (a1 * result[i - 1] + a2 * result[i - 2]) >> S;

    result.push_back(samples[i] + prev);
  }

  return result;
}
