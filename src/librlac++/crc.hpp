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

#ifndef RLAC_CRC_HPP
#define RLAC_CRC_HPP

#include <array>
#include <cstdint>

enum RLAC_CRCModes { CRC8, CRC16 };

constexpr std::array<uint16_t, 256> make_crc16_table() {
  std::array<uint16_t, 256> table{};
  for (uint16_t i = 0; i < 256; ++i) {
    uint16_t c = i << 8;
    for (int bit = 0; bit < 8; ++bit) {
      if (c & 0x8000) {
        c = (c << 1) ^ 0x8005;
      } else {
        c <<= 1;
      }
    }
    table[i] = c;
  }
  return table;
}

constexpr auto CRC16_TABLE = make_crc16_table();

constexpr std::array<uint8_t, 256> make_crc8_table() {
  std::array<uint8_t, 256> table{};
  for (uint16_t i = 0; i < 256; ++i) {
    uint16_t c = i;
    for (int bit = 0; bit < 8; ++bit) {
      if (c & 0x80) {
        c = (c << 1) ^ 0x07;
      } else {
        c <<= 1;
      }
    }
    table[i] = c;
  }
  return table;
}

constexpr auto CRC8_TABLE = make_crc8_table();

class RLAC_CRC {
  RLAC_CRCModes mode;

  uint32_t g();
  const uint8_t convert_mode();

public:
  uint16_t crc_code;

  RLAC_CRC(const RLAC_CRCModes &prefered_mode);

  inline void change_mode(const RLAC_CRCModes &new_mode);
  inline void clear();
  inline void add_byte(const uint8_t &byte);
  void add_bit(const bool &bit);
};

inline void RLAC_CRC::clear() { crc_code = 0; }

inline void RLAC_CRC::change_mode(const RLAC_CRCModes &new_mode) {
  clear();

  mode = new_mode;
}

inline void RLAC_CRC::add_byte(const uint8_t &byte) {
  if (mode == CRC16) {
    crc_code = (crc_code << 8) ^ CRC16_TABLE[((crc_code >> 8) ^ byte) & 0xFF];
  } else {
    crc_code = CRC8_TABLE[(crc_code ^ byte) & 0xFF];
  }
}

#endif
