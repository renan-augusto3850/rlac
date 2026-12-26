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

#ifndef RLAC_DEFINITIONS_HPP
#define RLAC_DEFINITIONS_HPP

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

constexpr uint8_t S = 12;

constexpr double ERROR_THRESHOLD = 0.3;

constexpr size_t MAX_ORDER = 32;

constexpr uint16_t MIN_SAMPLES_PER_BLOCK = 512;
constexpr uint16_t MAX_SAMPLES_PER_BLOCK = 4096;
constexpr uint16_t MAX_SAMPLES_PER_FRAME = 32768;

constexpr uint16_t FRAME_SYNC_CODE = 0xFFF8;

constexpr uint16_t RICE_PARTITION_SIZE = MIN_SAMPLES_PER_BLOCK;

constexpr size_t MAX_TEST_SAMPLES = 512;

constexpr size_t MAX_RESIDUAL_THRESHOLD = 500;

constexpr float W1 = 0.5;
constexpr float W2 = 0.3;
constexpr float W3 = 0.2;

constexpr uint8_t E = 1;
constexpr float C = 1.0;

constexpr float SIMILAR_SCORE_THRESHOLD = 0.02;
constexpr float MEDIUM_SCORE_THRESHOLD = 0.08;
constexpr float DIFFERENT_SCORE_THRESHOLD = 0.8;

enum BlockCorrelation { SIMILAR_BLOCK, UNCERTAIN_BLOCK, DIFFERENT_BLOCK };

enum SelectedPredictor {
  LPC_1,
  LPC_2,
  LPC_3,
  LPC_4,
  LPC_5,
  LPC_6,
  LPC_7,
  LPC_8,
  LPC_9,
  LPC_10,
  LPC_11,
  LPC_12,
  LPC_13,
  LPC_14,
  LPC_15,
  LPC_16,
  LPC_17,
  LPC_18,
  LPC_19,
  LPC_20,
  LPC_21,
  LPC_22,
  LPC_23,
  LPC_24,
  LPC_25,
  LPC_26,
  LPC_27,
  LPC_28,
  LPC_29,
  LPC_30,
  LPC_31,
  LPC_32,
  DELTA,
  COEFF_2,
  COEFF_NEGATIVE_1,
  RAW,
  UNDEFINED
};

namespace rlac::predictor {
struct PredictorInfo {
  uint8_t order;
  bool uses_coefficients;
};

constexpr PredictorInfo INFO[] = {
    /* LPC_1            */ {1, true},
    /* LPC_2            */ {2, true},
    /* LPC_3            */ {3, true},
    /* LPC_4            */ {4, true},
    /* LPC_5            */ {5, true},
    /* LPC_6            */ {6, true},
    /* LPC_7            */ {7, true},
    /* LPC_8            */ {8, true},
    /* LPC_9            */ {9, true},
    /* LPC_10           */ {10, true},
    /* LPC_11           */ {11, true},
    /* LPC_12           */ {12, true},
    /* LPC_13           */ {13, true},
    /* LPC_14           */ {14, true},
    /* LPC_15           */ {15, true},
    /* LPC_16           */ {16, true},
    /* LPC_17           */ {17, true},
    /* LPC_18           */ {18, true},
    /* LPC_19           */ {19, true},
    /* LPC_20           */ {20, true},
    /* LPC_21           */ {21, true},
    /* LPC_22           */ {22, true},
    /* LPC_23           */ {23, true},
    /* LPC_24           */ {24, true},
    /* LPC_25           */ {25, true},
    /* LPC_26           */ {26, true},
    /* LPC_27           */ {27, true},
    /* LPC_28           */ {28, true},
    /* LPC_29           */ {29, true},
    /* LPC_30           */ {30, true},
    /* LPC_31           */ {31, true},
    /* LPC_32           */ {32, true},
    /* DELTA            */ {1, false},
    /* COEFF_2          */ {2, false},
    /* COEFF_NEGATIVE_1 */ {1, false},
    /* RAW              */ {0, false},
};
} // namespace rlac::predictor

enum StereoMode : uint8_t {
  STEREO_MID_SIDE,
  STEREO_LEFT_SIDE,
  STEREO_RIGHT_SIDE,
  STEREO_INDEPENDENT
};

enum RLAC_StatusCode {
  RLAC_OK,
  RLAC_UNSUPPORTED_VERSION,
  RLAC_FILE_CORRUPTED,
  RLAC_INTERNAL_ERROR,
  RLAC_FILE_NOT_FOUND
};

enum RLAC_CompressionSpeed { RLAC_FAST, RLAC_NORMAL, RLAC_SLOW };

struct RLAC_OutputBuffer {
  int32_t *data;
  uint32_t sample_rate = 44100;
  size_t sample_count;
  uint8_t num_channels = 1;
  uint8_t bits_per_sample = 16;
  bool is_float = false;
};

struct RLAC_Result {
  RLAC_OutputBuffer output;
  RLAC_StatusCode status = RLAC_OK;
};

struct MultiChannelData {
  std::vector<std::vector<int32_t>> channels;
  std::vector<StereoMode> stereo_modes;
};

struct RiceBitstream {
  std::vector<uint8_t> buffer;
  uint8_t repetition;
  size_t valid_bits;
};

struct DurbinResultsPredictor {
  SelectedPredictor predictor = RAW;
  std::vector<double> predictor_coefficients;
};

struct PredictorResults {
  SelectedPredictor predictor = RAW;
  std::vector<int64_t> predictor_coefficients;
  std::vector<int64_t> residuals;
  size_t k;

  PredictorResults() : k(0) {}
};

struct Features {
  double norm_delta;
  float norm_energy;
  float norm_zcr;
};

struct Block {
  SelectedPredictor predictor = RAW;
  std::vector<int64_t> predictor_coefficients;
  uint64_t rice_bits = 0;
  uint64_t end_sample;
  std::vector<uint8_t> ks;
  size_t size;
};

struct BlockPayload {
  RiceBitstream rice_bitstream;
  Block block_info;
  uint64_t start;
  bool use_rle = false;
};

struct EncodedChannel {
  std::vector<BlockPayload> blocks_payload;
  std::vector<int32_t> raw_samples;
  uint8_t wasted_bits_shift = 0;
  bool use_rle = false;
  bool wasted_bits = false;
};

struct EncodedFrame {
  uint16_t num_samples = 0;
  std::vector<StereoMode> stereo_modes;
  std::vector<EncodedChannel> channels;
};

struct RawFrame {
  uint16_t num_samples = 0;
  MultiChannelData encoded_channels;
};

inline size_t calculate_k_by_the_mean(int64_t mean) {
  size_t k = std::log2(mean);

  return k > 31 ? 31 : k;
}

inline int32_t float_to_int32(float f) {
  uint32_t u;
  std::memcpy(&u, &f, sizeof(uint32_t));
  if ((u & 0x80000000U) != 0) {
    u ^= 0x7FFFFFFFU;
  }
  return static_cast<int32_t>(u);
}

inline float int32_to_float(int32_t v) {
  uint32_t u = static_cast<uint32_t>(v);
  if ((u & 0x80000000U) != 0) {
    u ^= 0x7FFFFFFFU;
  }
  float f;
  std::memcpy(&f, &u, sizeof(float));
  return f;
}

#endif
