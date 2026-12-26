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

#ifndef RLAC_ENCODER_HPP
#define RLAC_ENCODER_HPP

#include "bitwriter.hpp"
#include "definitions.hpp"
#include "md5.h"
#include "metadata.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rlac::encoder {

struct EncodedStream {
  bool is_float = false;
  uint8_t num_channels = 1;
  uint8_t bits_per_sample = 8;
  uint32_t sample_rate = 44100;
  std::vector<EncodedFrame> frames;
};

EncodedChannel encode_internal(const std::vector<int32_t> &samples,
                               const uint8_t &bits_per_sample,
                               const uint32_t &sample_rate,
                               const RLAC_CompressionSpeed &compression_speed);

// Public API — direct call for int32_t (no conversion needed)
EncodedStream encode(const std::vector<int32_t> &samples,
                     const RLAC_CompressionSpeed &compression_speed,
                     const uint8_t &bits_per_sample,
                     const uint32_t &sample_rate = 44100,
                     const uint8_t &num_channels = 1);

// Public API — accepts any sample type (int16_t, int8_t, etc.)
// The library converts to int32_t internally.
// To support a new type, just make sure it's convertible to int32_t.
template <typename T>
EncodedStream encode(const std::vector<T> &samples,
                     const RLAC_CompressionSpeed &compression_speed,
                     const uint8_t &bits_per_sample,
                     const uint32_t &sample_rate = 44100,
                     const uint8_t &num_channels = 1) {
  std::vector<int32_t> converted(samples.begin(), samples.end());
  return encode(converted, compression_speed, bits_per_sample, sample_rate,
                num_channels);
}

void write_file(const std::string &filename, const EncodedStream &stream,
                const RLAC_Metadata &metadata = {});

void write_frame(RLAC_BitWriter &bitWriter, const EncodedFrame &frame,
                 uint8_t bits_per_sample);

} // namespace rlac::encoder

class RLAC_StreamEncoder {
  std::unique_ptr<RLAC_BitWriter> bitWriter;
  std::streampos num_frames_pos;
  std::vector<int32_t> pending_samples;
  md5cpp::md5 md5_hasher;
  std::streampos md5_pos;
  RLAC_CompressionSpeed compression_speed;
  uint8_t bits_per_sample = 16;
  uint32_t sample_rate = 44100;
  uint8_t num_channels = 1;
  uint32_t total_frames_written = 0;
  size_t batch_sample_limit = 0;
  bool is_float = false;

public:
  RLAC_StatusCode open(const std::string &filename,
                       const RLAC_CompressionSpeed &p_compression_speed,
                       const uint8_t &p_bits_per_sample,
                       const uint32_t &p_sample_rate,
                       const uint8_t &p_num_channels,
                       const RLAC_Metadata &metadata = {},
                       const bool &p_is_float = false);
  RLAC_StatusCode write_samples(const std::vector<int32_t> &chunk);
  RLAC_StatusCode write_samples(const std::vector<float> &chunk);
  void finish();
};

#endif
