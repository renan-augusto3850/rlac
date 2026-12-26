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

#ifndef RLAC_DURBIN
#define RLAC_DURBIN

#include <cstddef>
#include <cstdint>
#include <vector>

struct DurbinResults {
  std::vector<double> predictor_coefficients;
  std::vector<std::vector<double>> coefficients_by_order;
  std::vector<double> reflection;
  std::vector<double> error_energy;
};

DurbinResults durbin(const std::vector<int32_t> &samples, const size_t &p,
                     const size_t &block_start, const size_t &block_end);

#endif
