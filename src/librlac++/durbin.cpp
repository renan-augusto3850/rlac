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

#include "durbin.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

DurbinResults durbin(const std::vector<int32_t> &samples, const size_t &p,
                     const size_t &block_start, const size_t &block_end) {
  DurbinResults results;
  const size_t N = (block_end > block_start) ? (block_end - block_start) : 0;
  if (N <= 1 || p == 0) {
    return results;
  }

  constexpr double kTwoPi = 2.0 * 3.14159265358979323846;
  std::vector<double> windowed(N);
  for (size_t n = 0; n < N; ++n) {
    double w = 0.5 * (1.0 - std::cos(kTwoPi * n / (N - 1)));
    windowed[n] = static_cast<double>(samples[block_start + n]) * w;
  }

  std::vector<double> R(p + 1, 0.0);
  for (size_t n = 0; n < N; ++n) {
    double x_n = windowed[n];
    size_t max_k = std::min(n, p);
    for (size_t k = 0; k <= max_k; ++k) {
      R[k] += x_n * windowed[n - k];
    }
  }

  results.error_energy.push_back(R[0]);
  if (R[0] <= 1e-9) {
    return results;
  }

  std::vector<double> a_previous;
  for (size_t m = 1; m <= p; ++m) {
    double sum = 0.0;
    for (size_t i = 0; i + 1 < m; ++i) {
      sum += a_previous[i] * R[(m - 1) - i];
    }

    double k_m = (R[m] - sum) / results.error_energy[m - 1];
    if (std::abs(k_m) >= 1.0) {
      break;
    }

    results.reflection.push_back(k_m);
    results.predictor_coefficients.clear();

    for (size_t i = 0; i < m - 1; ++i) {
      results.predictor_coefficients.push_back(
          a_previous[i] - k_m * a_previous[(m - 2) - i]);
    }
    results.predictor_coefficients.push_back(k_m);

    a_previous = results.predictor_coefficients;
    results.coefficients_by_order.push_back(results.predictor_coefficients);
    results.error_energy.push_back((1.0 - (k_m * k_m)) *
                                   results.error_energy[m - 1]);
  }

  return results;
}
