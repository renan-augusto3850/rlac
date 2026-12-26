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

#ifndef RLAC_ZIGZAG
#define RLAC_ZIGZAG

#include <cstdint>
#include <vector>

inline uint64_t zigzag_in(const int64_t n) {
  return n >= 0 ? n << 1 : -(n << 1) - 1;
}

inline int64_t zigzag_out(const uint64_t n) {
  return static_cast<int64_t>((n >> 1) ^ -(n & 1));
}

std::vector<uint64_t> zigzag_values_in(const std::vector<int64_t> &residuals);

std::vector<int64_t>
zigzag_values_out(const std::vector<int64_t> &unsigned_values);

#endif
