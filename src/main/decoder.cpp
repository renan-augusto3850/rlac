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

#include "../librlac++/decoder.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

uint64_t get_file_size(const std::string &path) {
  std::ifstream f(path, std::ios::binary | std::ios::ate);
  return f.is_open() ? static_cast<uint64_t>(f.tellg()) : 0;
}

} // namespace

int main(int argc, char *argv[]) {
  const auto t_start = std::chrono::steady_clock::now();

  const std::string input_path = (argc >= 2) ? argv[1] : "v4.rlac";
  const std::string output_path = (argc >= 3) ? argv[2] : "v4.wav";
  const uint64_t in_size = get_file_size(input_path);

  RLAC_StreamDecoder streamDecoder;
  RLAC_StatusCode status = streamDecoder.open(input_path);

  if (status != RLAC_OK) {
    std::cerr << "The decoder failed." << std::endl;
    if (status == RLAC_FILE_CORRUPTED) {
      std::cerr << "The file was corrupted." << std::endl;
    }
    std::cerr << "No file was generated." << std::endl;
    return 1;
  }

  const uint16_t bytes_per_sample = streamDecoder.bits_per_sample / 8;
  if (bytes_per_sample != 1 && bytes_per_sample != 2 && bytes_per_sample != 3 &&
      bytes_per_sample != 4) {
    std::cerr << "Unsupported bits_per_sample: "
              << static_cast<int>(streamDecoder.bits_per_sample) << std::endl;
    return 1;
  }

  std::ofstream file(output_path, std::ios::binary);
  if (!file.is_open()) {
    std::cerr << "Failed to open output file: " << output_path << std::endl;
    return 1;
  }

  struct WAVHeader {
    char riff[4] = {'R', 'I', 'F', 'F'};
    uint32_t file_size = 36;
    char wave[4] = {'W', 'A', 'V', 'E'};

    char fmt[4] = {'f', 'm', 't', ' '};
    uint32_t fmt_size = 16;
    uint16_t audio_format = 1;
    uint16_t channels = 1;
    uint32_t sample_rate = 44100;
    uint32_t byte_rate = 0;
    uint16_t block_align = 0;
    uint16_t bits_per_sample = 16;

    char data[4] = {'d', 'a', 't', 'a'};
    uint32_t data_size = 0;
  };

  WAVHeader header;
  header.audio_format = streamDecoder.is_float ? 3 : 1;
  header.channels = streamDecoder.num_channels;
  header.sample_rate = streamDecoder.sample_rate;
  header.bits_per_sample = streamDecoder.bits_per_sample;
  header.block_align = header.channels * bytes_per_sample;
  header.byte_rate = header.sample_rate * header.block_align;

  // Placeholder header; final sizes are patched at the end.
  file.write(reinterpret_cast<const char *>(&header), sizeof(header));

  const size_t num_threads =
      std::max<unsigned int>(1, std::thread::hardware_concurrency());
  const size_t batch_size = num_threads * 4;

  std::vector<int32_t> batch;
  std::vector<uint8_t> pcm_bytes;
  size_t total_samples = 0;

  while (streamDecoder.has_more_frames()) {
    status = streamDecoder.read_frames(batch_size, batch);
    if (status != RLAC_OK) {
      file.close();
      std::remove(output_path.c_str());
      std::cerr << "The decoder failed." << std::endl;
      if (status == RLAC_FILE_CORRUPTED) {
        std::cerr << "The file was corrupted." << std::endl;
      }
      std::cerr << "No file was generated." << std::endl;
      return 1;
    }

    const size_t batch_samples = batch.size();
    const size_t batch_bytes = batch_samples * bytes_per_sample;
    pcm_bytes.resize(batch_bytes);

    for (size_t i = 0; i < batch_samples; ++i) {
      int32_t sample = batch[i];
      if (bytes_per_sample == 1) {
        pcm_bytes[i] = static_cast<uint8_t>(sample + 128);
      } else if (bytes_per_sample == 2) {
        uint16_t u = static_cast<uint16_t>(static_cast<int16_t>(sample));
        pcm_bytes[i * 2] = static_cast<uint8_t>(u & 0xFF);
        pcm_bytes[i * 2 + 1] = static_cast<uint8_t>((u >> 8) & 0xFF);
      } else if (bytes_per_sample == 3) {
        uint32_t u = static_cast<uint32_t>(sample);
        pcm_bytes[i * 3] = static_cast<uint8_t>(u & 0xFF);
        pcm_bytes[i * 3 + 1] = static_cast<uint8_t>((u >> 8) & 0xFF);
        pcm_bytes[i * 3 + 2] = static_cast<uint8_t>((u >> 16) & 0xFF);
      } else if (streamDecoder.is_float) {
        float f = int32_to_float(sample);
        uint32_t u;
        std::memcpy(&u, &f, sizeof(uint32_t));
        pcm_bytes[i * 4] = static_cast<uint8_t>(u & 0xFF);
        pcm_bytes[i * 4 + 1] = static_cast<uint8_t>((u >> 8) & 0xFF);
        pcm_bytes[i * 4 + 2] = static_cast<uint8_t>((u >> 16) & 0xFF);
        pcm_bytes[i * 4 + 3] = static_cast<uint8_t>((u >> 24) & 0xFF);
      } else {
        uint32_t u = static_cast<uint32_t>(sample);
        pcm_bytes[i * 4] = static_cast<uint8_t>(u & 0xFF);
        pcm_bytes[i * 4 + 1] = static_cast<uint8_t>((u >> 8) & 0xFF);
        pcm_bytes[i * 4 + 2] = static_cast<uint8_t>((u >> 16) & 0xFF);
        pcm_bytes[i * 4 + 3] = static_cast<uint8_t>((u >> 24) & 0xFF);
      }
    }

    file.write(reinterpret_cast<const char *>(pcm_bytes.data()), batch_bytes);
    total_samples += batch_samples;
  }

  if (total_samples == 0) {
    file.close();
    std::remove(output_path.c_str());
    std::cerr << "No file was generated." << std::endl;
    return 1;
  }

  header.data_size = static_cast<uint32_t>(total_samples * bytes_per_sample);
  header.file_size = 36 + header.data_size;

  file.seekp(0, std::ios::beg);
  file.write(reinterpret_cast<const char *>(&header), sizeof(header));
  file.close();

  const auto t_end = std::chrono::steady_clock::now();
  const double elapsed =
      std::chrono::duration<double>(t_end - t_start).count();
  const double duration =
      static_cast<double>(total_samples / streamDecoder.num_channels) /
      static_cast<double>(streamDecoder.sample_rate);
  const double realtime_x = (elapsed > 0.0) ? (duration / elapsed) : 0.0;
  const uint64_t out_size = 44 + static_cast<uint64_t>(header.data_size);

  std::cout << std::fixed << std::setprecision(2)
            << "RLAC Decoder | " << input_path << " -> " << output_path << "\n"
            << "Format : " << streamDecoder.sample_rate << " Hz, "
            << static_cast<int>(streamDecoder.bits_per_sample) << "-bit, "
            << static_cast<int>(streamDecoder.num_channels)
            << " ch | Duration: " << duration << "s\n"
            << "Size   : " << in_size << " B -> " << out_size << " B ("
            << total_samples << " samples)\n"
            << "Speed  : " << std::setprecision(3) << elapsed << "s ("
            << std::setprecision(1) << realtime_x << "x realtime)"
            << std::endl;

  return 0;
}
