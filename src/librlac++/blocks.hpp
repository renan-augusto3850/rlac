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

#ifndef RLAC_BLOCKS_HPP
#define RLAC_BLOCKS_HPP

#include "definitions.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

class RLAC_Blocks {
  uint32_t block_pos;
  Features previous_features = {0.0, 0.0, 0.0};
  const std::vector<int32_t> &samples;
  const uint8_t bits_per_sample = 16;
  uint8_t factor = 1;
  const RLAC_CompressionSpeed &compression_speed;
  bool pending_recalc = false;

  Features calculate_features(const size_t &i);

  float calculate_correlation(const Features &current_features);

  BlockCorrelation select_block_correlation(const float &score);

  PredictorResults search_best_coefficients_and_predictor(
      const float &, const Features &current_features,
      const size_t &block_start, const size_t &block_end);

  std::vector<uint8_t> search_k(const PredictorResults &selected_predictor,
                                uint64_t &total_bits, const size_t &block_start,
                                const size_t &block_end);

  void add_predictor_and_k_to_block(const size_t &block_start,
                                    const size_t &target_block_pos,
                                    const float &block_correlation,
                                    const Features &current_features);

  void finalize_pending_block(const float &block_correlation,
                              const Features &current_features);

  uint64_t block_header_bits(const SelectedPredictor &predictor);

  void search_best_predictor_and_k_to_block(const size_t &i,
                                            const float &block_correlation,
                                            const Features &current_features,
                                            const size_t min_step);

public:
  std::vector<Block> blocks;

  RLAC_Blocks(const std::vector<int32_t> &samples,
              const uint8_t &bits_per_sample, const uint32_t &sample_rate,
              const RLAC_CompressionSpeed &compression_speed);

  void generate_blocks_from_samples();
};

#endif
