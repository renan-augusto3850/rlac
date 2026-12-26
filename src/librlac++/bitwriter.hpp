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

#ifndef RLAC_BITWRITER_HPP
#define RLAC_BITWRITER_HPP

#include "crc.hpp"
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <vector>

class RLAC_BitWriter {
  std::ofstream file;
  uint8_t current_byte;
  std::vector<uint8_t> bytes_buffer;
  int bit_pos;

public:
  uint64_t bits_writed_count;
  RLAC_CRCModes crc_mode;
  RLAC_CRC crc;
  bool write_to_file = false;

  RLAC_BitWriter(std::ofstream &&file_output);
  RLAC_BitWriter();
  ~RLAC_BitWriter();

  void write_file();
  void fill_byte();
  inline void add_byte_crc(const uint8_t &byte);
  inline void add_bit_crc(const bool &bit);
  void push_byte(const uint8_t &byte);
  inline const std::vector<uint8_t> &get_bytes();
  void write_bytes(const std::vector<uint8_t> &bytes);
  inline void write_bit(bool bit);
  void write_bits(uint64_t value, size_t value_size);
  void write_bits(const std::vector<uint8_t> &values, size_t valid_bits);
  std::streampos tell_byte();
  void patch_u32(std::streampos pos, uint32_t value);
  void patch_bytes(std::streampos pos, const uint8_t *data, size_t len);
};

inline void RLAC_BitWriter::add_byte_crc(const uint8_t &byte) {
  crc.add_byte(byte);
}

inline void RLAC_BitWriter::add_bit_crc(const bool &bit) { crc.add_bit(bit); }

inline const std::vector<uint8_t> &RLAC_BitWriter::get_bytes() {
  return bytes_buffer;
}

inline void RLAC_BitWriter::write_bit(bool bit) {
  current_byte <<= 1;
  current_byte |= bit;

  bit_pos++;
  bits_writed_count++;

  if (bit_pos == 8)
    write_file();
}

#endif
