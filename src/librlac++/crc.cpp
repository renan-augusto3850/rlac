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

#include "crc.hpp"

uint32_t RLAC_CRC::g() {
  switch (mode) {
  case CRC8:
    return 0x07;
  case CRC16:
    return 0x8005;
  default:
    return 1;
  }
}

const uint8_t RLAC_CRC::convert_mode() {
  switch (mode) {
  case CRC8:
    return 8;
  case CRC16:
    return 16;
  default:
    return 1;
  }
}

RLAC_CRC::RLAC_CRC(const RLAC_CRCModes &prefered_mode) {
  mode = prefered_mode;

  crc_code = 0;
}

void RLAC_CRC::add_bit(const bool &bit) {
  const uint8_t x = convert_mode();

  bool invert = ((crc_code >> (x - 1)) & 1) ^ bit;

  bool bit_discarted = crc_code >> (x - 1) & 0xFF;

  crc_code = (crc_code << 1);

  if (bit_discarted == 1) {
    crc_code ^= g();
  }
}
