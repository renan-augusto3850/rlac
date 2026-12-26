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

#ifndef RLAC_RICE_HPP
#define RLAC_RICE_HPP

#include "definitions.hpp"
#include "rle.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

class RiceBitstreamManipulator {
  size_t actual_buffer = 0;
  size_t bit_pos = 0;

public:
  RiceBitstream bit_stream;

  RiceBitstreamManipulator() : bit_stream({{0}, 0}) {}

  void next_buffer() {
    bit_stream.buffer.push_back(0);

    bit_pos = 0;
    actual_buffer++;
  }

  void check_buffer() {
    if (bit_pos == 8) {
      next_buffer();
    }
  }

  bool can_buffer_be_filled() { return bit_pos == 0; }

  void fill_buffer() {
    bit_stream.buffer[actual_buffer] = 0xFF;
    bit_stream.buffer.push_back(0);

    actual_buffer++;
    bit_pos = 0;
    bit_stream.valid_bits += 8;
  }

  void write_bit(bool bit) {
    bit_stream.buffer[actual_buffer] |= bit << (7 - bit_pos);

    bit_pos++;
    bit_stream.valid_bits++;

    check_buffer();
  }

  void write_bits(int64_t value, size_t value_size) {
    for (size_t i = 0; i < value_size; i++) {
      int shift = value_size - 1 - i;
      bool bit = (value >> shift) & 1;

      write_bit(bit);
    }
  }
};

inline void generate_rice_code(RiceBitstreamManipulator &buffer, int64_t n,
                               int k) {
  uint64_t q = n >> k;
  uint64_t r = n & ((uint64_t(1) << k) - 1);

  while (q >= 8 && buffer.can_buffer_be_filled()) {
    buffer.fill_buffer();

    q -= 8;
  }

  for (uint64_t i = 0; i < q; i++) {
    buffer.write_bit(1);
  }

  buffer.write_bit(0);
  buffer.write_bits(r, k);
}

inline void generate_rice_code(RiceBitstreamManipulator &buffer, int64_t n,
                               int k, bool use_rle,
                               RLE_value rle_value = {0, 0, 0}) {
  uint64_t q = n >> k;
  uint64_t r = n & ((uint64_t(1) << k) - 1);

  if (use_rle)
    q++;

  while (q >= 8 && buffer.can_buffer_be_filled()) {
    buffer.fill_buffer();

    q -= 8;
  }

  for (uint64_t i = 0; i < q; i++) {
    buffer.write_bit(1);
  }

  buffer.write_bit(0);
  buffer.write_bits(r, k);

  if (rle_value.repetition > 0) {
    buffer.bit_stream.repetition = rle_value.repetition;
    buffer.write_bit(0);
    buffer.write_bits(rle_value.repetition, 3);
  }
}

uint64_t calculate_block_rice_bits(const std::vector<int32_t> &samples,
                                   const SelectedPredictor &predictor,
                                   const std::vector<int64_t> &coefficients,
                                   const size_t &block_start,
                                   const size_t &block_end,
                                   const std::vector<uint8_t> &ks);

std::vector<uint8_t> calculate_k_by_the_best_cost(
    const std::vector<int32_t> &samples,
    const PredictorResults &selected_predictor, uint64_t &total_bits,
    const uint8_t &bits_per_sample, const size_t &block_start,
    const size_t &block_end);

inline uint64_t rice_decoder(uint64_t q, uint64_t r, size_t k) {
  if (k == 0)
    return q;

  return (q << k) | r;
}

#endif
