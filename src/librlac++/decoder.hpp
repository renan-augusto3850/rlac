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

#ifndef RLAC_DECODER_HPP
#define RLAC_DECODER_HPP

#include "bitreader.hpp"
#include "definitions.hpp"
#include "md5.h"
#include "metadata.hpp"
#include <cstdint>
#include <iosfwd>
#include <memory>
#include <string>

namespace rlac::decoder {

RLAC_Result decode(std::string filename);
std::vector<std::vector<int32_t>>
decode_internal(const uint8_t &num_channels, const uint16_t &file_crc16,
                const std::vector<StereoMode> &stereo_modes,
                const uint8_t &bits_per_sample,
                const std::vector<uint8_t> &payload);

} // namespace rlac::decoder

struct RawEncodedFrame {
  uint32_t num_samples;
  std::vector<StereoMode> stereo_modes;
  std::vector<uint8_t> payload;
  uint16_t file_crc16;
};

class RLAC_StreamDecoder {
  std::unique_ptr<RLAC_BitReader> bitReader;

public:
  uint8_t num_channels = 0;
  uint8_t bits_per_sample = 0;
  uint32_t sample_rate = 0;
  uint32_t num_frames = 0;
  uint32_t current_frame = 0;
  uint64_t current_sample = 0;
  std::streampos first_frame_pos;
  RLAC_Metadata metadata;
  md5cpp::md5 md5_hasher;
  std::array<uint8_t, 16> expected_md5;
  bool md5_active = false;
  bool is_float = false;

  RLAC_StatusCode open(std::string filename);
  bool has_more_frames();
  RLAC_StatusCode read_frames(size_t max_frames,
                              std::vector<int32_t> &out_samples);
  RLAC_StatusCode seek_to_sample(uint64_t target_sample);
};

#endif
