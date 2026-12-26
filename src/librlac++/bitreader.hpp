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

#ifndef RLAC_BITREADER_HPP
#define RLAC_BITREADER_HPP

#include "crc.hpp"
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <vector>

class RLAC_BitReader {
  uint8_t current_byte = 0;
  uint8_t buffer[4096];
  size_t buf_pos = 0;
  size_t buf_len = 0;
  bool is_eof = false;
  std::ifstream file;
  size_t bit_pos = 8;
  size_t file_size = 0;

public:
  RLAC_CRC crc;

  RLAC_BitReader(std::ifstream &&input_file);
  ~RLAC_BitReader();

  void next_byte();
  void align_byte();
  void skip_bytes(size_t n);
  std::vector<uint8_t> read_bytes(size_t n);
  std::streampos tell_byte();
  void reset_to(std::streampos pos);
  size_t bytes_remaining();

  inline uint8_t read_bit();
  inline uint64_t read_bits(size_t size);
  inline bool eof() const;
};

inline uint8_t RLAC_BitReader::read_bit() {
  if (bit_pos == 8) {
    next_byte();

    bit_pos = 0;
  }

  int shift = 7 - bit_pos;

  uint8_t bit = 1 & (current_byte >> shift);

  bit_pos++;

  return bit;
}

inline uint64_t RLAC_BitReader::read_bits(size_t size) {
  uint64_t value = 0;

  for (size_t i = 0; i < size; i++) {
    uint8_t bit = read_bit();

    value <<= 1;
    value |= bit;
  }

  return value;
}

inline bool RLAC_BitReader::eof() const { return is_eof; }

#endif
