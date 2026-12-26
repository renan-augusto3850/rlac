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

#include "membitreader.hpp"

RLAC_MemBitReader::RLAC_MemBitReader(const std::vector<uint8_t> &input_bytes)
    : mem_data(input_bytes.data()), mem_size(input_bytes.size()), mem_pos(0) {}

void RLAC_MemBitReader::align_byte() {
  size_t remaining = bits_in_cache % 8;

  if (remaining > 0) {
    bit_cache <<= remaining;

    bits_in_cache -= remaining;
  }
}
