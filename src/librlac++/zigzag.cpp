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

#include "zigzag.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

std::vector<uint64_t>
zigzag_values_in(const std::vector<int64_t> &residuals) {
  std::vector<uint64_t> result;

  for (size_t i = 0; i < residuals.size(); i++) {
    uint64_t unsigned_value = zigzag_in(residuals[i]);

    result.push_back(unsigned_value);
  }

  return result;
}

std::vector<int64_t>
zigzag_values_out(const std::vector<int64_t> &unsigned_values) {
  std::vector<int64_t> result;

  result.reserve(unsigned_values.size());

  for (size_t i = 0; i < unsigned_values.size(); i++) {
    int64_t signed_value = zigzag_out(unsigned_values[i]);

    result.push_back(signed_value);
  }

  return result;
}
