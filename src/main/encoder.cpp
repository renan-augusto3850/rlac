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

#include "../librlac++/encoder.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

struct WavStreamInfo {
  std::ifstream file;
  uint8_t num_channels = 1;
  uint8_t bits_per_sample = 16;
  uint32_t sample_rate = 44100;
  uint32_t data_size = 0;
  uint64_t input_file_size = 0;
  size_t total_samples = 0;
  bool is_float = false;
};

struct WavFmtChunk {
  uint16_t audio_format = 0;
  uint16_t num_channels = 0;
  uint32_t sample_rate = 0;
  uint32_t byte_rate = 0;
  uint16_t block_align = 0;
  uint16_t bits_per_sample = 0;
};

uint16_t read_u16_le(const uint8_t *buf) {
  return static_cast<uint16_t>(buf[0]) | (static_cast<uint16_t>(buf[1]) << 8);
}

uint32_t read_u32_le(const uint8_t *buf) {
  return static_cast<uint32_t>(buf[0]) | (static_cast<uint32_t>(buf[1]) << 8) |
         (static_cast<uint32_t>(buf[2]) << 16) |
         (static_cast<uint32_t>(buf[3]) << 24);
}

bool open_wav_stream(const std::string &path, WavStreamInfo &info,
                     std::string &error_msg) {
  info.file.open(path, std::ios::binary | std::ios::ate);
  if (!info.file.is_open()) {
    error_msg = "Failed to open input WAV file: " + path;
    return false;
  }

  info.input_file_size = static_cast<uint64_t>(info.file.tellg());
  info.file.seekg(0, std::ios::beg);

  char riff_header[12];
  if (!info.file.read(riff_header, sizeof(riff_header))) {
    error_msg = "Invalid or truncated RIFF header.";
    return false;
  }

  if (std::memcmp(riff_header, "RIFF", 4) != 0 ||
      std::memcmp(riff_header + 8, "WAVE", 4) != 0) {
    error_msg = "Invalid RIFF/WAVE signature.";
    return false;
  }

  bool found_fmt = false;
  bool found_data = false;
  WavFmtChunk fmt;
  uint32_t data_size = 0;
  std::streampos data_offset = 0;

  while (info.file.good()) {
    char chunk_id[4];
    uint8_t size_bytes[4];

    if (!info.file.read(chunk_id, 4)) {
      break;
    }
    if (!info.file.read(reinterpret_cast<char *>(size_bytes), 4)) {
      error_msg = "Truncated WAV chunk header.";
      return false;
    }

    uint32_t chunk_size = read_u32_le(size_bytes);

    if (std::memcmp(chunk_id, "fmt ", 4) == 0) {
      if (chunk_size < 16) {
        error_msg = "Invalid 'fmt ' chunk (size smaller than 16 bytes).";
        return false;
      }

      uint8_t fmt_buf[16];
      if (!info.file.read(reinterpret_cast<char *>(fmt_buf), sizeof(fmt_buf))) {
        error_msg = "Failed to read 'fmt ' chunk.";
        return false;
      }

      fmt.audio_format = read_u16_le(fmt_buf);
      fmt.num_channels = read_u16_le(fmt_buf + 2);
      fmt.sample_rate = read_u32_le(fmt_buf + 4);
      fmt.byte_rate = read_u32_le(fmt_buf + 8);
      fmt.block_align = read_u16_le(fmt_buf + 12);
      fmt.bits_per_sample = read_u16_le(fmt_buf + 14);
      found_fmt = true;

      if (chunk_size > 16) {
        info.file.seekg(static_cast<std::streamoff>(chunk_size - 16),
                        std::ios::cur);
      }
    } else if (std::memcmp(chunk_id, "data", 4) == 0) {
      data_size = chunk_size;
      data_offset = info.file.tellg();
      found_data = true;
      info.file.seekg(static_cast<std::streamoff>(chunk_size), std::ios::cur);
    } else {
      info.file.seekg(static_cast<std::streamoff>(chunk_size), std::ios::cur);
    }

    if (chunk_size & 1U) {
      info.file.seekg(1, std::ios::cur);
    }

    if (found_fmt && found_data) {
      break;
    }
  }

  if (!found_fmt || !found_data) {
    error_msg = "WAV file is missing required 'fmt ' or 'data' chunk.";
    return false;
  }

  const bool is_ieee_float = (fmt.audio_format == 3 && fmt.bits_per_sample == 32);
  const bool is_pcm_int =
      (fmt.audio_format == 1 || fmt.audio_format == 0xFFFE) &&
      (fmt.bits_per_sample == 8 || fmt.bits_per_sample == 16 ||
       fmt.bits_per_sample == 24 || fmt.bits_per_sample == 32);

  if ((!is_pcm_int && !is_ieee_float) || fmt.num_channels < 1 ||
      fmt.num_channels > 255 || fmt.sample_rate == 0) {
    error_msg =
        "Unsupported WAV format (expected PCM=1/0xFFFE 8/16/24/32-bit or "
        "IEEE Float=3 32-bit, 1..255 channels, sample_rate > 0). Found: "
        "audio_format=" +
        std::to_string(fmt.audio_format) +
        ", channels=" + std::to_string(fmt.num_channels) +
        ", sample_rate=" + std::to_string(fmt.sample_rate) +
        ", bits_per_sample=" + std::to_string(fmt.bits_per_sample);
    return false;
  }

  const size_t bytes_per_sample = fmt.bits_per_sample / 8;
  if (data_size % bytes_per_sample != 0) {
    error_msg =
        "WAV 'data' chunk size is not a multiple of bytes per sample.";
    return false;
  }

  const size_t total_samples = data_size / bytes_per_sample;
  if (total_samples % fmt.num_channels != 0) {
    error_msg = "Total sample count is not a multiple of channel count.";
    return false;
  }

  info.num_channels = static_cast<uint8_t>(fmt.num_channels);
  info.bits_per_sample = static_cast<uint8_t>(fmt.bits_per_sample);
  info.sample_rate = fmt.sample_rate;
  info.data_size = data_size;
  info.total_samples = total_samples;
  info.is_float = is_ieee_float;

  info.file.clear();
  info.file.seekg(data_offset);
  return true;
}

uint64_t get_file_size(const std::string &path) {
  std::ifstream f(path, std::ios::binary | std::ios::ate);
  return f.is_open() ? static_cast<uint64_t>(f.tellg()) : 0;
}

std::string resolve_default_input_path() {
  std::ifstream local("test.wav", std::ios::binary);
  if (local.good()) {
    return "test.wav";
  }
  return "src/test.wav";
}

} // namespace

int main(int argc, char *argv[]) {
  const auto t_start = std::chrono::steady_clock::now();

  const std::string input_path =
      (argc >= 2) ? argv[1] : resolve_default_input_path();
  const std::string output_path = (argc >= 3) ? argv[2] : "v4.rlac";
  const std::string compression_speed_string = (argc >= 4) ? argv[3] : "normal";

  WavStreamInfo wav;
  std::string error_msg;

  if (!open_wav_stream(input_path, wav, error_msg)) {
    std::cerr << "Error: " << error_msg << std::endl;
    return 1;
  }

  RLAC_CompressionSpeed compression_speed = RLAC_NORMAL;
  if (compression_speed_string == "fast") {
    compression_speed = RLAC_FAST;
  } else if (compression_speed_string == "slow") {
    compression_speed = RLAC_SLOW;
  }

  auto encoder = std::make_unique<RLAC_StreamEncoder>();
  if (encoder->open(output_path, compression_speed, wav.bits_per_sample,
                    wav.sample_rate, wav.num_channels, {},
                    wav.is_float) != RLAC_OK) {
    std::cerr << "Error: failed to open output file: " << output_path
              << std::endl;
    return 1;
  }

  const size_t bytes_per_sample = wav.bits_per_sample / 8;
  const size_t chunk_samples_cap =
      static_cast<size_t>(MAX_SAMPLES_PER_FRAME) * wav.num_channels;
  std::vector<uint8_t> raw_bytes(chunk_samples_cap * bytes_per_sample);
  std::vector<int32_t> chunk_samples;
  chunk_samples.reserve(chunk_samples_cap);

  size_t samples_remaining = wav.total_samples;
  while (samples_remaining > 0) {
    const size_t to_read = std::min(chunk_samples_cap, samples_remaining);
    const size_t bytes_to_read = to_read * bytes_per_sample;

    if (!wav.file.read(reinterpret_cast<char *>(raw_bytes.data()),
                       bytes_to_read)) {
      encoder.reset();
      std::remove(output_path.c_str());
      std::cerr << "Error: failed to read samples from WAV 'data' chunk."
                << std::endl;
      return 1;
    }

    chunk_samples.resize(to_read);
    for (size_t i = 0; i < to_read; ++i) {
      if (wav.bits_per_sample == 8) {
        chunk_samples[i] = static_cast<int32_t>(raw_bytes[i]) - 128;
      } else if (wav.bits_per_sample == 16) {
        uint16_t u = read_u16_le(&raw_bytes[i * 2]);
        chunk_samples[i] = static_cast<int32_t>(static_cast<int16_t>(u));
      } else if (wav.bits_per_sample == 24) {
        int32_t v = static_cast<int32_t>(raw_bytes[i * 3]) |
                    (static_cast<int32_t>(raw_bytes[i * 3 + 1]) << 8) |
                    (static_cast<int32_t>(raw_bytes[i * 3 + 2]) << 16);
        if (v & 0x800000) {
          v = static_cast<int32_t>(static_cast<uint32_t>(v) | 0xFF000000U);
        }
        chunk_samples[i] = v;
      } else if (wav.is_float) {
        uint32_t u = read_u32_le(&raw_bytes[i * 4]);
        float f;
        std::memcpy(&f, &u, sizeof(float));
        chunk_samples[i] = float_to_int32(f);
      } else {
        chunk_samples[i] = static_cast<int32_t>(read_u32_le(&raw_bytes[i * 4]));
      }
    }

    if (encoder->write_samples(chunk_samples) != RLAC_OK) {
      encoder.reset();
      std::remove(output_path.c_str());
      std::cerr << "Error: encoding failed." << std::endl;
      return 1;
    }

    samples_remaining -= to_read;
  }

  encoder->finish();

  const auto t_end = std::chrono::steady_clock::now();
  const double elapsed =
      std::chrono::duration<double>(t_end - t_start).count();
  const double duration =
      static_cast<double>(wav.total_samples / wav.num_channels) /
      static_cast<double>(wav.sample_rate);
  const double realtime_x = (elapsed > 0.0) ? (duration / elapsed) : 0.0;
  const uint64_t out_size = get_file_size(output_path);
  const double ratio =
      (wav.input_file_size > 0)
          ? (100.0 * static_cast<double>(out_size) / wav.input_file_size)
          : 0.0;

  std::cout << std::fixed << std::setprecision(2)
            << "RLAC Encoder | " << input_path << " -> " << output_path << " ["
            << compression_speed_string << "]\n"
            << "Format : " << wav.sample_rate << " Hz, "
            << static_cast<int>(wav.bits_per_sample) << "-bit, "
            << static_cast<int>(wav.num_channels)
            << " ch | Duration: " << duration << "s\n"
            << "Size   : " << wav.input_file_size << " B -> " << out_size
            << " B (" << ratio << "% | saved " << (100.0 - ratio) << "%)\n"
            << "Speed  : " << std::setprecision(3) << elapsed << "s ("
            << std::setprecision(1) << realtime_x << "x realtime)"
            << std::endl;

  return 0;
}
