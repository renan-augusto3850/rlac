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

#include "bitwriter.hpp"
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <utility>
#include <vector>

RLAC_BitWriter::RLAC_BitWriter(std::ofstream &&file_output)
    : file(std::move(file_output)), current_byte(0), bit_pos(0),
      bits_writed_count(0), crc_mode(CRC8), crc(CRC8), write_to_file(true) {
  bytes_buffer.reserve(65536);
}

RLAC_BitWriter::RLAC_BitWriter()
    : current_byte(0), bit_pos(0), bits_writed_count(0), crc_mode(CRC8),
      crc(CRC8), write_to_file(false) {}

RLAC_BitWriter::~RLAC_BitWriter() {
  if (write_to_file) {
    if (bit_pos > 0) {
      current_byte <<= 8 - bit_pos;

      bytes_buffer.push_back(current_byte);
    }

    if (!bytes_buffer.empty()) {
      file.write(reinterpret_cast<char *>(bytes_buffer.data()),
                 bytes_buffer.size());
    }

    file.close();
  }
}

void RLAC_BitWriter::write_file() {
  if (bit_pos == 8) {
    push_byte(current_byte);
  }

  current_byte = 0;
  bit_pos = 0;
}

void RLAC_BitWriter::fill_byte() {
  if (bit_pos > 0) {
    current_byte <<= 8 - bit_pos;
    push_byte(current_byte);
    current_byte = 0;
    bit_pos = 0;
  }
}

void RLAC_BitWriter::push_byte(const uint8_t &byte) {
  bytes_buffer.push_back(byte);
  add_byte_crc(byte);

  if (write_to_file && bytes_buffer.size() >= 65536) {
    file.write(reinterpret_cast<char *>(bytes_buffer.data()),
               bytes_buffer.size());
    bytes_buffer.clear();
  }
}

void RLAC_BitWriter::write_bytes(const std::vector<uint8_t> &bytes) {
  for (const uint8_t &byte : bytes) {
    push_byte(byte);
  }
}

void RLAC_BitWriter::write_bits(uint64_t value, size_t value_size) {
  for (size_t i = 0; i < value_size; i++) {
    int shift = value_size - 1 - i;
    bool bit = (value >> shift) & 1;

    write_bit(bit);
  }
}

void RLAC_BitWriter::write_bits(const std::vector<uint8_t> &values,
                                size_t valid_bits) {
  size_t full_bytes = valid_bits / 8;

  for (size_t i = 0; i < full_bytes; ++i) {
    if (bit_pos == 0) {
      push_byte(values[i]);
    } else {

      current_byte <<= 8 - bit_pos;

      uint8_t value = values[i];

      uint8_t full_byte = current_byte | (value >> bit_pos);

      push_byte(full_byte);

      current_byte = value & ((1 << bit_pos) - 1);
    }
  }

  for (size_t i = full_bytes * 8; i < valid_bits; ++i) {
    int shift = 7 - (i % 8);
    bool bit = (values[full_bytes] >> shift) & 1;
    write_bit(bit);
  }
}

std::streampos RLAC_BitWriter::tell_byte() {
  fill_byte();

  if (!bytes_buffer.empty()) {
    file.write(reinterpret_cast<char *>(bytes_buffer.data()),
               bytes_buffer.size());
    bytes_buffer.clear();
  }

  return file.tellp();
}

void RLAC_BitWriter::patch_u32(std::streampos pos, uint32_t value) {
  fill_byte();

  if (!bytes_buffer.empty()) {
    file.write(reinterpret_cast<char *>(bytes_buffer.data()),
               bytes_buffer.size());
    bytes_buffer.clear();
  }

  std::streampos end_pos = file.tellp();

  file.seekp(pos);

  std::vector<uint8_t> bytes(4);

  bytes[0] = (value >> 24) & 0xFF;
  bytes[1] = (value >> 16) & 0xFF;
  bytes[2] = (value >> 8) & 0xFF;
  bytes[3] = value & 0xFF;

  file.write(reinterpret_cast<char *>(bytes.data()), bytes.size());

  file.seekp(end_pos);
}

void RLAC_BitWriter::patch_bytes(std::streampos pos, const uint8_t *data,
                                 size_t len) {
  fill_byte();

  if (!bytes_buffer.empty()) {
    file.write(reinterpret_cast<char *>(bytes_buffer.data()),
               bytes_buffer.size());
    bytes_buffer.clear();
  }

  std::streampos end_pos = file.tellp();

  file.seekp(pos);

  file.write(reinterpret_cast<const char *>(data), len);

  file.seekp(end_pos);
}
