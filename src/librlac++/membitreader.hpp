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

#ifndef RLAC_MEMBITREADER_HPP
#define RLAC_MEMBITREADER_HPP

#include <cstddef>
#include <cstdint>
#include <vector>

class RLAC_MemBitReader {
  uint64_t bit_cache = 0;
  size_t bits_in_cache = 0;
  bool is_eof = false;
  const uint8_t *mem_data = nullptr;
  size_t mem_size = 0;
  size_t mem_pos = 0;

public:
  RLAC_MemBitReader(const std::vector<uint8_t> &input_bytes);

  void align_byte();
  std::vector<uint8_t> read_bytes(size_t n);

  inline uint8_t read_bit();
  inline uint64_t read_bits(size_t size);
  inline void refill();
  inline bool eof() const;
};

inline uint8_t RLAC_MemBitReader::read_bit() {
  if (bits_in_cache == 0)
    refill();

  if (bits_in_cache == 0) {
    is_eof = true;

    return 0;
  }

  uint8_t value = bit_cache >> 63;

  bit_cache <<= 1;

  bits_in_cache--;

  return value;
}

inline uint64_t RLAC_MemBitReader::read_bits(size_t size) {
  if (size == 0)
    return 0;

  if (size > 64) {
    is_eof = true;

    return 0;
  }

  if (bits_in_cache < size)
    refill();

  if (bits_in_cache < size) {
    is_eof = true;

    return 0;
  }

  if (size == 64) {
    uint64_t value = bit_cache;

    bit_cache = 0;

    bits_in_cache = 0;

    return value;
  }

  uint64_t value = bit_cache >> (64 - size);

  bit_cache <<= size;

  bits_in_cache -= size;

  return value;
}

inline void RLAC_MemBitReader::refill() {
  while (bits_in_cache <= 56 && mem_pos < mem_size) {
    uint64_t byte = mem_data[mem_pos++];

    bit_cache |= byte << (56 - bits_in_cache);

    bits_in_cache += 8;
  }
}

inline bool RLAC_MemBitReader::eof() const { return is_eof; }

#endif
