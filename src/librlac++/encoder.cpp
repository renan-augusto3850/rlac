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

#include "encoder.hpp"
#include "bitwriter.hpp"
#include "blocks.hpp"
#include "crc.hpp"
#include "definitions.hpp"
#include "frames.hpp"
#include "lpc.hpp"
#include "rice.hpp"
#include "rle.hpp"
#include "zigzag.hpp"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

EncodedChannel
rlac::encoder::encode_internal(const std::vector<int32_t> &samples,
                               const uint8_t &bits_per_sample,
                               const uint32_t &sample_rate,
                               const RLAC_CompressionSpeed &compression_speed) {
  EncodedChannel channel;
  bool use_rle = false;

  channel.raw_samples = samples;
  std::vector<Block> blocks;

  RLAC_Blocks blocks_constructor(samples, bits_per_sample, sample_rate,
                                 compression_speed);

  blocks_constructor.generate_blocks_from_samples();

  blocks = blocks_constructor.blocks;

  uint64_t start = 0;

  for (const Block &block : blocks_constructor.blocks) {
    size_t end = start + block.size;

    BlockPayload block_payload = {
        .block_info = block, .start = start, .use_rle = false};

    if (block.predictor == 0 && block.predictor_coefficients.size() == 0) {
      std::cerr << "This is not normal now!" << std::endl;

      exit(1);
    }

    const std::vector<int64_t> lpc_results = LPC_encoder(
        samples, block.predictor, block.predictor_coefficients, start, end);

    const std::vector<uint64_t> zigzag_results = zigzag_values_in(lpc_results);

    std::vector<RLE_value> rle_results = RLE_encoder(zigzag_results, block.ks);

    uint64_t bits_without_rle = 0;
    size_t zigzag_i = 0;
    for (const uint64_t &val : zigzag_results) {
      if (block.ks[zigzag_i / RICE_PARTITION_SIZE] == 31) {
        ++zigzag_i;
        continue;
      }
      bits_without_rle += (val >> block.ks[zigzag_i / RICE_PARTITION_SIZE]) +
                          1 + block.ks[zigzag_i / RICE_PARTITION_SIZE];

      ++zigzag_i;
    }

    bool should_use_rle = false;
    if (!rle_results.empty()) {
      bool no_verbatim = true;
      uint64_t bits_with_rle = 0;
      size_t rle_pos = 0;
      for (size_t i = 0; i < zigzag_results.size(); ++i) {
        if (block.ks[i / RICE_PARTITION_SIZE] == 31) {
          continue;
        }

        if (block.ks[i / RICE_PARTITION_SIZE] == 30) {
          no_verbatim = false;

          break;
        }

        if (rle_pos < rle_results.size() &&
            rle_results[rle_pos].position == i) {
          bits_with_rle +=
              (zigzag_results[i] >> block.ks[i / RICE_PARTITION_SIZE]) + 6 +
              block.ks[i / RICE_PARTITION_SIZE];
          i += rle_results[rle_pos].repetition - 1;
          rle_pos++;
        } else {
          bits_with_rle +=
              (zigzag_results[i] >> block.ks[i / RICE_PARTITION_SIZE]) + 2 +
              block.ks[i / RICE_PARTITION_SIZE];
        }
      }
      should_use_rle = bits_with_rle < bits_without_rle && no_verbatim;
    }

    RiceBitstreamManipulator buffer;

    if (should_use_rle) {
      block_payload.use_rle = true;

      size_t rle_position = 0;
      for (size_t i = 0; i < zigzag_results.size(); i++) {
        uint8_t k = block.ks[i / RICE_PARTITION_SIZE];
        if (k == 31)
          continue;
        if (rle_position < rle_results.size() &&
            rle_results[rle_position].position == i) {
          generate_rice_code(buffer, zigzag_results[i],
                             block.ks[i / RICE_PARTITION_SIZE], true,
                             rle_results[rle_position]);

          i += rle_results[rle_position].repetition - 1;

          rle_position++;
        } else {
          generate_rice_code(buffer, zigzag_results[i],
                             block.ks[i / RICE_PARTITION_SIZE], true);
        }
      }
    } else {
      uint8_t current_raw_bits = 0;

      for (size_t i = 0; i < zigzag_results.size(); i++) {
        uint8_t k = block.ks[i / RICE_PARTITION_SIZE];
        if (k == 31)
          continue;

        if (k == 30) {
          if (i % RICE_PARTITION_SIZE == 0) {
            current_raw_bits = 1;
            uint64_t max_zz = 0;

            for (size_t j = i;
                 j < std::min(zigzag_results.size(), i + RICE_PARTITION_SIZE);
                 ++j) {
              max_zz = std::max(max_zz, zigzag_results[j]);
            }

            while (current_raw_bits < 63 &&
                   max_zz >= (uint64_t(1) << current_raw_bits)) {
              current_raw_bits++;
            }

            buffer.write_bits(current_raw_bits, 6);
          }

          buffer.write_bits(zigzag_results[i], current_raw_bits);

          continue;
        }

        generate_rice_code(buffer, zigzag_results[i],
                           block.ks[i / RICE_PARTITION_SIZE]);
      }
    }

    block_payload.rice_bitstream = std::move(buffer.bit_stream);

    start = end;

    channel.blocks_payload.push_back(block_payload);
  }

  return channel;
}

rlac::encoder::EncodedStream
rlac::encoder::encode(const std::vector<int32_t> &samples,
                      const RLAC_CompressionSpeed &compression_speed,
                      const uint8_t &bits_per_sample,
                      const uint32_t &sample_rate,
                      const uint8_t &num_channels) {
  EncodedStream stream;

  stream.num_channels = num_channels;
  stream.sample_rate = sample_rate;
  stream.bits_per_sample = bits_per_sample;

  std::vector<RawFrame> raw_frames = rlac::frames::generate_frames_from_samples(
      samples, num_channels, bits_per_sample);

  stream.frames.resize(raw_frames.size());

  unsigned int num_threads = std::thread::hardware_concurrency();
  if (num_threads == 0) {
    num_threads = 1;
  }
  num_threads = std::min<unsigned int>(num_threads, raw_frames.size());
  std::atomic<size_t> next_frame{0};
  auto worker = [&]() {
    while (true) {
      size_t idx = next_frame.fetch_add(1);
      if (idx >= raw_frames.size()) {
        break;
      }
      RawFrame &raw_frame = raw_frames[idx];
      EncodedFrame encoded_frame;
      encoded_frame.num_samples = raw_frame.num_samples;
      encoded_frame.stereo_modes = raw_frame.encoded_channels.stereo_modes;
      encoded_frame.channels.reserve(num_channels);

      for (size_t c = 0; c < num_channels; ++c) {
        uint32_t or_all = 0;
        for (int32_t s : raw_frame.encoded_channels.channels[c]) {
          or_all |= static_cast<uint32_t>(s);
        }
        uint8_t wasted_bits = 0;
        if (or_all != 0) {
          while ((or_all & 1) == 0) {
            wasted_bits++;
            or_all >>= 1;
          }
        }
        if (wasted_bits > 0) {
          for (int32_t &s : raw_frame.encoded_channels.channels[c]) {
            s >>= wasted_bits;
          }
        }

        EncodedChannel encoded_channel =
            encode_internal(raw_frame.encoded_channels.channels[c],
                            bits_per_sample, sample_rate, compression_speed);

        if (wasted_bits > 0) {
          encoded_channel.wasted_bits = true;
          encoded_channel.wasted_bits_shift = wasted_bits;
        }

        encoded_frame.channels.push_back(std::move(encoded_channel));
      }

      stream.frames[idx] = std::move(encoded_frame);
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

  return stream;
}

void rlac::encoder::write_file(const std::string &filename,
                               const EncodedStream &stream,
                               const RLAC_Metadata &metadata) {
  std::ofstream file(filename, std::ios::binary);

  file << "RLAC";

  RLAC_BitWriter bitWriter(std::move(
      file)); // Now bitWriter assumes the responsability of the file to avoid
              // Write bytes and bits, crashing the bitWriter.
  bitWriter.write_bits(1, 8); // Format version
  bitWriter.write_bits(stream.num_channels, 8);
  bitWriter.write_bits(stream.bits_per_sample, 6);

  bitWriter.write_bit(stream.is_float);

  if (stream.sample_rate == 44100) {
    bitWriter.write_bits(0, 3);
  } else if (stream.sample_rate == 48000) {
    bitWriter.write_bits(1, 3);
  } else if (stream.sample_rate == 96000) {
    bitWriter.write_bits(2, 3);
  } else if (stream.sample_rate == 192000) {
    bitWriter.write_bits(3, 3);
  } else {
    if (stream.sample_rate <= 65535) {
      bitWriter.write_bits(4, 3);

      bitWriter.write_bits(stream.sample_rate, 16);
    } else {
      bitWriter.write_bits(5, 3);

      bitWriter.write_bits(stream.sample_rate, 32);
    }
  }

  bitWriter.fill_byte();
  bitWriter.write_bits(stream.frames.size(), 32);

  bitWriter.write_bytes(std::vector<uint8_t>(16, 0));

  std::vector<uint8_t> meta_bytes = metadata.serialize();

  bitWriter.write_bits(meta_bytes.size(), 32);

  if (!meta_bytes.empty())
    bitWriter.write_bytes(meta_bytes);

  for (const EncodedFrame &frame : stream.frames) {
    RLAC_BitWriter frameWriter;

    frameWriter.crc.change_mode(CRC16);

    for (const EncodedChannel &c : frame.channels) {
      frameWriter.write_bit(c.wasted_bits);

      if (c.wasted_bits) {
        frameWriter.write_bits(c.wasted_bits_shift, 5);
      }

      frameWriter.write_bits(c.blocks_payload.size(), 16);

      for (const BlockPayload &block_payload : c.blocks_payload) {
        uint8_t num_warmups =
            rlac::predictor::INFO[static_cast<uint8_t>(
                                      block_payload.block_info.predictor)]
                .order;

        size_t num_residuals = block_payload.block_info.size - num_warmups;

        // std::cout << num_residuals << '\n';

        frameWriter.write_bits(num_warmups, 8);
        frameWriter.write_bits(num_residuals, 16);

        // std::cout << "Acessing samples: " << start_block << ' ' <<
        // raw_samples.size() << '\n';

        for (size_t i = 0; i < num_warmups; i++) {
          frameWriter.write_bits(
              zigzag_in(c.raw_samples[block_payload.start + i]),
              (stream.bits_per_sample - c.wasted_bits_shift) + 2);
        }

        for (const uint8_t &k : block_payload.block_info.ks) {
          frameWriter.write_bits(k, 5);
        }

        frameWriter.write_bits(block_payload.block_info.predictor,
                               8); // current predictor

        if (!block_payload.block_info.predictor_coefficients.empty()) {
          uint64_t max_zz = 0;

          for (const int64_t &coeff :
               block_payload.block_info.predictor_coefficients) {
            uint64_t zz = zigzag_in(coeff);
            if (zz > max_zz) {
              max_zz = zz;
            }
          }

          uint8_t coeff_bits = 1;
          while (max_zz >= (uint64_t(1) << coeff_bits)) {
            coeff_bits++;
          }

          frameWriter.write_bits(coeff_bits, 5);

          for (const int64_t &coeff :
               block_payload.block_info.predictor_coefficients) {
            frameWriter.write_bits(zigzag_in(coeff), coeff_bits);
          }
        }

        frameWriter.write_bit(block_payload.use_rle);

        frameWriter.write_bits(0, 2); // 2 bits reserved
        // bitWriter.write_bits(65535, 16); // Check

        // std::cout << start_block << ' ' << num_residuals + start_block << '
        // '
        // << rice_bitstream.size() << '\n';

        frameWriter.write_bits(block_payload.rice_bitstream.buffer,
                               block_payload.rice_bitstream.valid_bits);
      }
    }

    frameWriter.fill_byte();

    const std::vector<uint8_t> &frame_payload = frameWriter.get_bytes();

    bitWriter.crc.change_mode(CRC8);

    bitWriter.write_bits(FRAME_SYNC_CODE, 16);

    bitWriter.write_bits(frame_payload.size(), 32);

    bitWriter.write_bits(frame.num_samples, 32);

    for (const uint8_t &p : frame.stereo_modes) {
      bitWriter.write_bits(p, 2);
    }

    bitWriter.fill_byte();

    bitWriter.write_bits(bitWriter.crc.crc_code, 8);

    bitWriter.write_bytes(frame_payload);

    bitWriter.write_bits(frameWriter.crc.crc_code, 16);
  }
}

void rlac::encoder::write_frame(RLAC_BitWriter &bitWriter,
                                const EncodedFrame &frame,
                                uint8_t bits_per_sample) {
  RLAC_BitWriter frameWriter;

  frameWriter.crc.change_mode(CRC16);

  for (const EncodedChannel &c : frame.channels) {
    frameWriter.write_bit(c.wasted_bits);

    if (c.wasted_bits) {
      frameWriter.write_bits(c.wasted_bits_shift, 5);
    }

    frameWriter.write_bits(c.blocks_payload.size(), 16);

    for (const BlockPayload &block_payload : c.blocks_payload) {
      uint8_t num_warmups =
          rlac::predictor::INFO[static_cast<uint8_t>(
                                    block_payload.block_info.predictor)]
              .order;

      size_t num_residuals = block_payload.block_info.size - num_warmups;

      // std::cout << num_residuals << '\n';

      frameWriter.write_bits(num_warmups, 8);
      frameWriter.write_bits(num_residuals, 16);

      // std::cout << "Acessing samples: " << start_block << ' ' <<
      // raw_samples.size() << '\n';

      for (size_t i = 0; i < num_warmups; i++) {
        frameWriter.write_bits(
            zigzag_in(c.raw_samples[block_payload.start + i]),
            (bits_per_sample - c.wasted_bits_shift) + 2);
      }

      for (const uint8_t &k : block_payload.block_info.ks) {
        frameWriter.write_bits(k, 5);
      }

      frameWriter.write_bits(block_payload.block_info.predictor,
                             8); // current predictor

      if (!block_payload.block_info.predictor_coefficients.empty()) {
        uint64_t max_zz = 0;

        for (const int64_t &coeff :
             block_payload.block_info.predictor_coefficients) {
          uint64_t zz = zigzag_in(coeff);
          if (zz > max_zz) {
            max_zz = zz;
          }
        }

        uint8_t coeff_bits = 1;
        while (max_zz >= (uint64_t(1) << coeff_bits)) {
          coeff_bits++;
        }

        frameWriter.write_bits(coeff_bits, 5);

        for (const int64_t &coeff :
             block_payload.block_info.predictor_coefficients) {
          frameWriter.write_bits(zigzag_in(coeff), coeff_bits);
        }
      }

      frameWriter.write_bit(block_payload.use_rle);

      frameWriter.write_bits(0, 2); // 2 bits reserved
      // bitWriter.write_bits(65535, 16); // Check

      // std::cout << start_block << ' ' << num_residuals + start_block << '
      // '
      // << rice_bitstream.size() << '\n';

      frameWriter.write_bits(block_payload.rice_bitstream.buffer,
                             block_payload.rice_bitstream.valid_bits);
    }
  }

  frameWriter.fill_byte();

  const std::vector<uint8_t> &frame_payload = frameWriter.get_bytes();

  bitWriter.crc.change_mode(CRC8);

  bitWriter.write_bits(FRAME_SYNC_CODE, 16);

  bitWriter.write_bits(frame_payload.size(), 32);

  bitWriter.write_bits(frame.num_samples, 32);

  for (const uint8_t &p : frame.stereo_modes) {
    bitWriter.write_bits(p, 2);
  }

  bitWriter.fill_byte();

  bitWriter.write_bits(bitWriter.crc.crc_code, 8);

  bitWriter.write_bytes(frame_payload);

  bitWriter.write_bits(frameWriter.crc.crc_code, 16);
}

RLAC_StatusCode RLAC_StreamEncoder::open(
    const std::string &filename,
    const RLAC_CompressionSpeed &p_compression_speed,
    const uint8_t &p_bits_per_sample, const uint32_t &p_sample_rate,
    const uint8_t &p_num_channels, const RLAC_Metadata &metadata,
    const bool &p_is_float) {
  std::ofstream file(filename, std::ios::binary);

  if (!file.is_open()) {
    return RLAC_FILE_NOT_FOUND;
  }

  file << "RLAC";

  compression_speed = p_compression_speed;
  bits_per_sample = p_bits_per_sample;
  sample_rate = p_sample_rate;
  num_channels = p_num_channels;
  is_float = p_is_float;

  bitWriter = std::make_unique<RLAC_BitWriter>(std::move(
      file)); // Now bitWriter assumes the responsability of the file to avoid
              // Write bytes and bits, crashing the bitWriter.
  bitWriter->write_bits(1, 8); // Format version.
  bitWriter->write_bits(num_channels, 8);
  bitWriter->write_bits(bits_per_sample, 6);

  bitWriter->write_bit(is_float);

  if (sample_rate == 44100) {
    bitWriter->write_bits(0, 3);
  } else if (sample_rate == 48000) {
    bitWriter->write_bits(1, 3);
  } else if (sample_rate == 96000) {
    bitWriter->write_bits(2, 3);
  } else if (sample_rate == 192000) {
    bitWriter->write_bits(3, 3);
  } else {
    if (sample_rate <= 65535) {
      bitWriter->write_bits(4, 3);

      bitWriter->write_bits(sample_rate, 16);
    } else {
      bitWriter->write_bits(5, 3);

      bitWriter->write_bits(sample_rate, 32);
    }
  }

  bitWriter->fill_byte();

  num_frames_pos = bitWriter->tell_byte();

  bitWriter->write_bits(0, 32);

  md5_pos = bitWriter->tell_byte();

  bitWriter->write_bytes(std::vector<uint8_t>(16, 0));

  md5_hasher.initialize();

  std::vector<uint8_t> meta_bytes = metadata.serialize();

  bitWriter->write_bits(meta_bytes.size(), 32);

  if (!meta_bytes.empty())
    bitWriter->write_bytes(meta_bytes);

  total_frames_written = 0;
  pending_samples.clear();

  unsigned int num_threads = std::thread::hardware_concurrency();
  if (num_threads == 0)
    num_threads = 1;

  batch_sample_limit =
      std::max((size_t)1,
               (size_t)num_threads * 4 * MAX_SAMPLES_PER_FRAME * num_channels);

  return RLAC_OK;
}

RLAC_StatusCode
RLAC_StreamEncoder::write_samples(const std::vector<int32_t> &chunk) {
  if (!chunk.empty()) {
    md5_hasher.update(reinterpret_cast<const uint8_t *>(chunk.data()),
                      static_cast<uint32_t>(chunk.size() * sizeof(int32_t)));
  }

  pending_samples.insert(pending_samples.end(), chunk.begin(), chunk.end());

  while (pending_samples.size() >= batch_sample_limit) {

    std::vector<int32_t> batch(pending_samples.begin(),
                               pending_samples.begin() + batch_sample_limit);

    pending_samples.erase(pending_samples.begin(),
                          pending_samples.begin() + batch_sample_limit);

    rlac::encoder::EncodedStream encoded = rlac::encoder::encode(
        batch, compression_speed, bits_per_sample, sample_rate, num_channels);

    for (const EncodedFrame &frame : encoded.frames) {
      rlac::encoder::write_frame(*bitWriter, frame, bits_per_sample);

      total_frames_written++;
    }
  }

  return RLAC_OK;
}

RLAC_StatusCode
RLAC_StreamEncoder::write_samples(const std::vector<float> &chunk) {
  std::vector<int32_t> converted_chunk;

  converted_chunk.reserve(chunk.size());

  for (const float &f : chunk) {
    converted_chunk.push_back(float_to_int32(f));
  }

  return write_samples(converted_chunk);
}

void RLAC_StreamEncoder::finish() {
  if (!pending_samples.empty()) {
    rlac::encoder::EncodedStream encoded =
        rlac::encoder::encode(pending_samples, compression_speed,
                              bits_per_sample, sample_rate, num_channels);

    for (const EncodedFrame &frame : encoded.frames) {
      rlac::encoder::write_frame(*bitWriter, frame, bits_per_sample);

      total_frames_written++;
    }

    pending_samples.clear();
  }

  uint8_t digest[16];

  md5_hasher.finalize(digest);

  bitWriter->patch_bytes(md5_pos, digest, 16);

  bitWriter->patch_u32(num_frames_pos, total_frames_written);

  bitWriter.reset();
}
