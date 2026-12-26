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

#include "decoder.hpp"
#include "bitreader.hpp"
#include "crc.hpp"
#include "definitions.hpp"
#include "lpc.hpp"
#include "membitreader.hpp"
#include "multichannel.hpp"
#include "rice.hpp"
#include "zigzag.hpp"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

std::vector<std::vector<int32_t>> rlac::decoder::decode_internal(
    const uint8_t &num_channels, const uint16_t &file_crc16,
    const std::vector<StereoMode> &stereo_modes, const uint8_t &bits_per_sample,
    const std::vector<uint8_t> &payload) {
  RLAC_MemBitReader bitReader(payload);

  RLAC_CRC crc16(CRC16);

  for (const uint8_t &byte : payload) {
    crc16.add_byte(byte);
  }

  if (file_crc16 != crc16.crc_code) {
    return {};
  }

  std::vector<std::vector<int32_t>> frame_channels(num_channels);

  for (size_t c = 0; c < num_channels; ++c) {
    const bool wasted_bits = bitReader.read_bit();

    uint8_t wasted_bits_shift = 0;

    if (wasted_bits) {
      wasted_bits_shift = bitReader.read_bits(5);

      if (wasted_bits_shift >= bits_per_sample) {
        return {};
      }
    }

    uint16_t num_blocks = bitReader.read_bits(16);

    for (size_t i = 0; i < num_blocks; i++) {
      const uint8_t num_warmups = bitReader.read_bits(8);
      const uint16_t num_residuals = bitReader.read_bits(16);

      std::vector<int32_t> warmups = {};

      for (size_t j = 0; j < num_warmups; j++) {
        warmups.push_back(static_cast<int32_t>(zigzag_out(
            bitReader.read_bits((bits_per_sample - wasted_bits_shift) + 2))));
      }

      const size_t num_partitions =
          (num_residuals + RICE_PARTITION_SIZE - 1) / RICE_PARTITION_SIZE;

      std::vector<uint8_t> ks(num_partitions);

      for (size_t p = 0; p < num_partitions; ++p) {
        ks[p] = bitReader.read_bits(5);
      }

      const uint8_t predictor = bitReader.read_bits(8);

      if (predictor > RAW ||
          num_warmups != rlac::predictor::INFO[predictor].order) {
        return {};
      }

      std::vector<int64_t> predictor_coefficients;

      if (rlac::predictor::INFO[predictor].uses_coefficients) {
        const uint8_t coeff_bits = bitReader.read_bits(5);

        if (coeff_bits == 0 || coeff_bits > 24) {
          return {};
        }

        for (size_t j = 0; j < rlac::predictor::INFO[predictor].order; ++j) {
          int64_t coefficient = zigzag_out(bitReader.read_bits(coeff_bits));

          predictor_coefficients.push_back(coefficient);
        }
      }

      bool use_rle = bitReader.read_bit();

      bitReader.read_bits(2); // Reserved bits

      std::vector<int64_t> ns;

      uint64_t q = 0;

      size_t last_encoded_end = 0;
      for (size_t p = 0; p < num_partitions; ++p) {
        if (ks[p] != 31) {
          last_encoded_end =
              std::min<size_t>(num_residuals, (p + 1) * RICE_PARTITION_SIZE);
        }
      }

      uint8_t current_raw_bits = 0;

      for (size_t j = 0; j < num_residuals; j++) {
        uint8_t k = ks[j / RICE_PARTITION_SIZE];
        if (k == 31) {
          ns.push_back(0);
          continue;
        }

        if (k == 30) {
          if (j % RICE_PARTITION_SIZE == 0) {
            current_raw_bits = bitReader.read_bits(6);

            if (current_raw_bits == 0 || current_raw_bits > 35 ||
                bitReader.eof()) {
              return {};
            }
          }

          ns.push_back(bitReader.read_bits(current_raw_bits));

          continue;
        }

        while (1) {
          if (bitReader.eof()) {
            return {};
          }

          if (bitReader.read_bit() == 1) {
            q++;
          } else {
            break;
          }
        }

        if (use_rle) {
          if (q == 0) {
            return {};
          }

          q--;
        }

        uint64_t r = bitReader.read_bits(ks[j / RICE_PARTITION_SIZE]);

        uint64_t n = rice_decoder(q, r, ks[j / RICE_PARTITION_SIZE]);

        ns.push_back(n);

        q = 0;

        if (use_rle && j + 1 < last_encoded_end) {
          if (bitReader.read_bit() == 0) {
            uint8_t repetititon = bitReader.read_bits(3);

            if (repetititon == 0 || j + repetititon - 1 >= num_residuals) {
              return {};
            }

            for (int k = 0; k < repetititon - 1; k++) {
              ns.push_back(n);
            }

            j += repetititon - 1;
          } else {
            q = 1;
          }
        }
      }

      if (ns.size() == 0) {

        return {};
      }

      ns = zigzag_values_out(ns);

      std::vector<int32_t> samples_obtained = LPC_decoder(
          warmups, ns, predictor, predictor_coefficients, num_residuals);

      for (const int32_t &s : samples_obtained) {
        frame_channels[c].push_back(static_cast<int32_t>(
            static_cast<uint32_t>(s) << wasted_bits_shift));
      }

      if (bitReader.eof()) {
        return {};
      }
    }
  }

  if (frame_channels.empty() || frame_channels[0].empty()) {
    return {};
  }

  for (size_t c = 1; c < num_channels; ++c) {
    if (frame_channels[c].size() != frame_channels[0].size()) {
      return {};
    }
  }

  bitReader.align_byte();

  frame_channels =
      rlac::multichannel::decode_stereo(frame_channels, stereo_modes);

  return frame_channels;
};

RLAC_Result rlac::decoder::decode(std::string filename) {
  RLAC_StreamDecoder streamDecoder;

  RLAC_StatusCode open_file_status_code = streamDecoder.open(filename);

  if (open_file_status_code != RLAC_OK) {
    return {{}, open_file_status_code};
  }

  std::vector<int32_t> all_samples;

  all_samples.reserve(static_cast<size_t>(streamDecoder.num_frames) *
                      MAX_SAMPLES_PER_FRAME * streamDecoder.num_channels);

  std::vector<int32_t> batch;

  unsigned int num_threads = std::thread::hardware_concurrency();

  size_t batch_size = std::max((size_t)1, (size_t)num_threads * 4);

  while (streamDecoder.has_more_frames()) {
    RLAC_StatusCode read_frames_status_code =
        streamDecoder.read_frames(batch_size, batch);

    if (read_frames_status_code != RLAC_OK) {
      return {{}, read_frames_status_code};
    }

    all_samples.insert(all_samples.end(), batch.begin(), batch.end());
  }

  int32_t *output_data = new int32_t[all_samples.size()];

  std::copy(all_samples.begin(), all_samples.end(), output_data);

  RLAC_OutputBuffer output = {output_data,
                              streamDecoder.sample_rate,
                              all_samples.size(),
                              streamDecoder.num_channels,
                              streamDecoder.bits_per_sample,
                              streamDecoder.is_float};

  return RLAC_Result{output, RLAC_OK};
}

bool RLAC_StreamDecoder::has_more_frames() {
  return current_frame < num_frames;
}

RLAC_StatusCode RLAC_StreamDecoder::open(std::string filename) {
  bitReader = std::make_unique<RLAC_BitReader>(
      std::ifstream(filename, std::ios::binary));

  uint8_t signature[4] = {82, 76, 65, 67};

  size_t valid_chars = 0;

  for (size_t i = 0; i < 4; i++) {
    uint8_t value = bitReader->read_bits(8);

    if (value == signature[i])
      valid_chars++;
  }

  if (valid_chars != 4)
    return RLAC_FILE_CORRUPTED;

  if (bitReader->read_bits(8) != 1)
    return RLAC_UNSUPPORTED_VERSION;

  num_channels = bitReader->read_bits(8);

  if (num_channels == 0) {
    return RLAC_FILE_CORRUPTED;
  }

  bits_per_sample = bitReader->read_bits(6);

  if (bits_per_sample != 8 && bits_per_sample != 16 && bits_per_sample != 24 &&
      bits_per_sample != 32) {
    return RLAC_FILE_CORRUPTED;
  }

  is_float = bitReader->read_bit();

  if (is_float && bits_per_sample != 32) {
    return RLAC_FILE_CORRUPTED;
  }

  const uint8_t sample_rate_code = bitReader->read_bits(3);

  if (sample_rate_code == 0) {
    sample_rate = 44100;
  } else if (sample_rate_code == 1) {
    sample_rate = 48000;
  } else if (sample_rate_code == 2) {
    sample_rate = 96000;
  } else if (sample_rate_code == 3) {
    sample_rate = 192000;
  } else {
    if (sample_rate_code == 4) {
      sample_rate = bitReader->read_bits(16);
    } else if (sample_rate_code == 5) {
      sample_rate = bitReader->read_bits(32);
    } else {
      return RLAC_FILE_CORRUPTED;
    }
  }

  if (sample_rate == 0) {
    return RLAC_FILE_CORRUPTED;
  }

  bitReader->align_byte();

  num_frames = bitReader->read_bits(32);

  if (static_cast<uint64_t>(num_frames) * 13 > bitReader->bytes_remaining()) {
    return RLAC_FILE_CORRUPTED;
  }

  std::vector<uint8_t> readed_expected_md5 = bitReader->read_bytes(16);

  if (readed_expected_md5.size() != 16)
    return RLAC_FILE_CORRUPTED;

  std::copy(readed_expected_md5.begin(), readed_expected_md5.end(),
            expected_md5.begin());

  if (std::any_of(expected_md5.begin(), expected_md5.end(),
                  [](int x) { return x != 0; })) {

    md5_hasher.initialize();

    md5_active = true;
  }

  uint32_t metadata_total_size = bitReader->read_bits(32);

  if (metadata_total_size > bitReader->bytes_remaining()) {
    return RLAC_FILE_CORRUPTED;
  }

  metadata.fields.clear();

  if (metadata_total_size > 0) {
    auto meta_bytes = bitReader->read_bytes(metadata_total_size);

    if (!metadata.deserialize(meta_bytes))
      return RLAC_FILE_CORRUPTED;
  }

  bitReader->align_byte();

  first_frame_pos = bitReader->tell_byte();

  current_frame = 0;
  current_sample = 0;

  return RLAC_OK;
}

RLAC_StatusCode
RLAC_StreamDecoder::read_frames(size_t max_frames,
                                std::vector<int32_t> &out_samples) {
  size_t count = std::min(max_frames, (size_t)num_frames - current_frame);

  std::vector<StereoMode> stereo_modes;

  std::vector<RawEncodedFrame> raw_frames(count);

  size_t total_samples = 0;

  std::vector<size_t> frame_offsets(count);

  for (size_t f = 0; f < count; ++f) {
    if (bitReader->eof()) {
      return RLAC_FILE_CORRUPTED;
    }

    bitReader->crc.change_mode(CRC8);

    const uint16_t frame_signature = bitReader->read_bits(16);

    if (frame_signature != FRAME_SYNC_CODE) {
      return RLAC_FILE_CORRUPTED;
    }

    const uint32_t frame_payload_size = bitReader->read_bits(32);

    const uint32_t num_frame_samples = bitReader->read_bits(32);

    if (num_frame_samples == 0 || num_frame_samples > MAX_SAMPLES_PER_FRAME) {
      return RLAC_FILE_CORRUPTED;
    }

    frame_offsets[f] = total_samples;

    total_samples += static_cast<size_t>(num_frame_samples) * num_channels;

    stereo_modes.resize(num_channels / 2);

    for (size_t i = 0; i < num_channels / 2; ++i) {
      stereo_modes[i] = static_cast<StereoMode>(bitReader->read_bits(2));
    }

    bitReader->align_byte();

    const uint8_t expected_crc8 = bitReader->crc.crc_code;

    const uint8_t file_crc8 = bitReader->read_bits(8);

    if (expected_crc8 != file_crc8) {
      return RLAC_FILE_CORRUPTED;
    }

    if (static_cast<uint64_t>(frame_payload_size) + 2 >
        bitReader->bytes_remaining()) {
      return RLAC_FILE_CORRUPTED;
    }

    const std::vector<uint8_t> payload =
        bitReader->read_bytes(frame_payload_size);

    const uint16_t expected_crc16 = bitReader->read_bits(16);

    current_sample += num_frame_samples;
    current_frame++;

    raw_frames[f] = RawEncodedFrame{.num_samples = num_frame_samples,
                                    .stereo_modes = stereo_modes,
                                    .payload = payload,
                                    .file_crc16 = expected_crc16};
  }

  out_samples.resize(total_samples);

  if (count == 1) {
    if (raw_frames[0].num_samples * num_channels == total_samples) {
      std::vector<std::vector<int32_t>> decoded_channels =
          rlac::decoder::decode_internal(num_channels, raw_frames[0].file_crc16,
                                         raw_frames[0].stereo_modes,
                                         bits_per_sample,
                                         raw_frames[0].payload);

      out_samples = rlac::multichannel::interleave(decoded_channels);

      if (out_samples.size() != total_samples) {
        return RLAC_FILE_CORRUPTED;
      }

      if (md5_active) {
        md5_hasher.update(
            reinterpret_cast<const uint8_t *>(out_samples.data()),
            static_cast<uint32_t>(out_samples.size() * sizeof(int32_t)));

        if (!has_more_frames()) {
          uint8_t actual_md5[16];

          md5_hasher.finalize(actual_md5);

          md5_active = false;

          if (std::memcmp(expected_md5.data(), actual_md5, 16) != 0) {
            return RLAC_FILE_CORRUPTED;
          }
        }
      }

      return RLAC_OK;
    }

    return RLAC_INTERNAL_ERROR;
  } else if (count > 1) {
    unsigned int num_threads = std::thread::hardware_concurrency();
    if (num_threads == 0) {
      num_threads = 1;
    }
    num_threads = std::min<unsigned int>(num_threads, raw_frames.size());
    std::atomic<size_t> next_frame{0};
    std::atomic<bool> has_error{false};

    if (num_frames == 0) {
      return RLAC_OK;
    }

    auto worker = [&]() {
      while (true) {
        size_t idx = next_frame.fetch_add(1);
        if (idx >= count || has_error.load()) {
          break;
        }

        std::vector<int32_t> frame =
            rlac::multichannel::interleave(rlac::decoder::decode_internal(
                num_channels, raw_frames[idx].file_crc16,
                raw_frames[idx].stereo_modes, bits_per_sample,
                raw_frames[idx].payload));

        if (frame.size() != raw_frames[idx].num_samples * num_channels) {
          has_error.store(true);
          break;
        }

        std::copy(frame.begin(), frame.end(),
                  out_samples.data() + frame_offsets[idx]);
      }
    };

    std::vector<std::thread> threads;
    threads.reserve(num_threads);
    for (unsigned int t = 0; t < num_threads; ++t) {
      threads.emplace_back(worker);
    }

    for (std::thread &t : threads) {
      t.join();
    }

    if (has_error.load()) {
      return RLAC_INTERNAL_ERROR;
    }

    if (md5_active) {
      md5_hasher.update(
          reinterpret_cast<const uint8_t *>(out_samples.data()),
          static_cast<uint32_t>(out_samples.size() * sizeof(int32_t)));

      if (!has_more_frames()) {
        uint8_t actual_md5[16];

        md5_hasher.finalize(actual_md5);

        md5_active = false;

        if (std::memcmp(expected_md5.data(), actual_md5, 16) != 0) {
          return RLAC_FILE_CORRUPTED;
        }
      }
    }

    return RLAC_OK;
  }

  out_samples.clear();

  return RLAC_INTERNAL_ERROR;
}

RLAC_StatusCode RLAC_StreamDecoder::seek_to_sample(uint64_t target_sample) {
  md5_active = false;

  if (target_sample < current_sample) {
    bitReader->reset_to(first_frame_pos);

    current_frame = 0;
    current_sample = 0;
  }

  while (current_frame < num_frames) {
    std::streampos frame_start = bitReader->tell_byte();

    bitReader->crc.change_mode(CRC8);

    const uint16_t frame_signature = bitReader->read_bits(16);

    if (frame_signature != FRAME_SYNC_CODE) {
      return RLAC_FILE_CORRUPTED;
    }

    const uint32_t frame_payload_size = bitReader->read_bits(32);

    const uint32_t num_frame_samples = bitReader->read_bits(32);

    for (size_t i = 0; i < num_channels / 2; ++i) {
      bitReader->read_bits(2);
    }

    bitReader->align_byte();

    const uint8_t expected_crc8 = bitReader->crc.crc_code;

    const uint8_t file_crc8 = bitReader->read_bits(8);

    if (expected_crc8 != file_crc8) {
      return RLAC_FILE_CORRUPTED;
    }

    if (current_sample + num_frame_samples <= target_sample) {
      bitReader->skip_bytes(frame_payload_size + 2);

      current_sample += num_frame_samples;
      current_frame++;
    } else {
      bitReader->reset_to(frame_start);

      return RLAC_OK;
    }
  }

  return RLAC_FILE_CORRUPTED;
};
