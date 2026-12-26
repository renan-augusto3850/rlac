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

#include "blocks.hpp"
#include "definitions.hpp"
#include "heuristics.hpp"
#include "lpc.hpp"
#include "quantization.hpp"
#include "rice.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

Features RLAC_Blocks::calculate_features(const size_t &i) {
  return rlac::heuristics::calculate_features(samples, bits_per_sample, i);
}

float RLAC_Blocks::calculate_correlation(const Features &current_features) {
  return rlac::heuristics::calculate_score(previous_features, current_features);
}

BlockCorrelation RLAC_Blocks::select_block_correlation(const float &score) {
  if (score < SIMILAR_SCORE_THRESHOLD) {
    return SIMILAR_BLOCK;
  } else if (score < MEDIUM_SCORE_THRESHOLD) {
    return UNCERTAIN_BLOCK;
  } else {
    return DIFFERENT_BLOCK;
  }
}

PredictorResults RLAC_Blocks::search_best_coefficients_and_predictor(
    const float &, const Features &current_features, const size_t &block_start,
    const size_t &block_end) {
  PredictorResults selected_predictor = select_best_predictor_alternative(
      samples, current_features, block_start, block_end);

  if (selected_predictor.predictor == UNDEFINED) {
    DurbinResultsPredictor durbin_results = select_order_by_durbin(
        samples, compression_speed, block_start, block_end);

    selected_predictor.predictor = durbin_results.predictor;

    selected_predictor.predictor_coefficients.resize(
        durbin_results.predictor_coefficients.size());

    for (size_t i = 0; i < durbin_results.predictor_coefficients.size(); ++i) {
      selected_predictor.predictor_coefficients[i] =
          quantize_number(durbin_results.predictor_coefficients[i]);
    }
  }

  return selected_predictor;
}

std::vector<uint8_t>
RLAC_Blocks::search_k(const PredictorResults &selected_predictor,
                      uint64_t &total_bits, const size_t &block_start,
                      const size_t &block_end) {
  return calculate_k_by_the_best_cost(samples, selected_predictor, total_bits,
                                      bits_per_sample, block_start, block_end);
}

void RLAC_Blocks::add_predictor_and_k_to_block(
    const size_t &block_start, const size_t &target_block_pos,
    const float &block_correlation, const Features &current_features) {
  const size_t block_end = block_start + blocks[target_block_pos].size;

  PredictorResults selected_predictor;

  if (compression_speed != RLAC_FAST) {
    selected_predictor = search_best_coefficients_and_predictor(
        block_correlation, current_features, block_start, block_end);
  }

  uint64_t total_bits = 0;
  const std::vector<uint8_t> ks =
      search_k(selected_predictor, total_bits, block_start, block_end);

  if (compression_speed != RLAC_FAST) {
    blocks[target_block_pos].predictor = selected_predictor.predictor;
    blocks[target_block_pos].predictor_coefficients =
        selected_predictor.predictor_coefficients;
  }

  blocks[target_block_pos].rice_bits = total_bits;
  blocks[target_block_pos].ks = ks;
}

void RLAC_Blocks::finalize_pending_block(const float &block_correlation,
                                         const Features &current_features) {
  if (pending_recalc && block_pos > 0) {
    const size_t full_start =
        blocks[block_pos - 1].end_sample - blocks[block_pos - 1].size;
    add_predictor_and_k_to_block(full_start, block_pos - 1, block_correlation,
                                 current_features);
    pending_recalc = false;
  }
}

uint64_t RLAC_Blocks::block_header_bits(const SelectedPredictor &predictor) {
  const uint8_t order = rlac::predictor::INFO[predictor].order;
  const bool uses_coeffs = rlac::predictor::INFO[predictor].uses_coefficients;
  return 39 + 16 * static_cast<uint64_t>(order) +
         24 * static_cast<uint64_t>(uses_coeffs ? order : 0);
}

void RLAC_Blocks::search_best_predictor_and_k_to_block(
    const size_t &i, const float &block_correlation,
    const Features &current_features, const size_t min_step) {
  finalize_pending_block(block_correlation, current_features);

  const size_t previous_block_start = i - blocks[block_pos - 1].size;
  const size_t previous_block_end =
      previous_block_start + blocks[block_pos - 1].size;

  const size_t new_block_start = previous_block_end;
  const size_t new_block_end = new_block_start + min_step;

  const PredictorResults new_block_selected_predictor =
      search_best_coefficients_and_predictor(
          block_correlation, current_features, new_block_start, new_block_end);
  const PredictorResults merged_block_selected_predictor =
      search_best_coefficients_and_predictor(
          block_correlation, current_features, previous_block_start,
          new_block_end);

  uint64_t new_bits = 0;
  uint64_t merged_cost = 0;

  const std::vector<uint8_t> new_block_ks = search_k(
      new_block_selected_predictor, new_bits, new_block_start, new_block_end);
  const std::vector<uint8_t> merged_block_ks =
      search_k(merged_block_selected_predictor, merged_cost,
               previous_block_start, new_block_end);

  const uint64_t prev_bits = blocks[block_pos - 1].rice_bits;

  uint64_t separate_cost =
      prev_bits + new_bits +
      block_header_bits(new_block_selected_predictor.predictor);

  if (separate_cost < merged_cost) {
    Block block = {.predictor = new_block_selected_predictor.predictor,
                   .predictor_coefficients =
                       new_block_selected_predictor.predictor_coefficients,
                   .rice_bits = new_bits,
                   .end_sample = new_block_end,
                   .ks = new_block_ks,
                   .size =
                       static_cast<uint16_t>(new_block_end - new_block_start)};

    blocks.push_back(block);
    block_pos++;
  } else {
    blocks[block_pos - 1].predictor = merged_block_selected_predictor.predictor;
    blocks[block_pos - 1].predictor_coefficients =
        merged_block_selected_predictor.predictor_coefficients;
    blocks[block_pos - 1].end_sample = new_block_end;
    blocks[block_pos - 1].rice_bits = merged_cost;
    blocks[block_pos - 1].ks = merged_block_ks;
    blocks[block_pos - 1].size += min_step;
  }
}

RLAC_Blocks::RLAC_Blocks(const std::vector<int32_t> &samples,
                         const uint8_t &bits_per_sample,
                         const uint32_t &sample_rate,
                         const RLAC_CompressionSpeed &compression_speed)
    : block_pos(0), samples(samples), bits_per_sample(bits_per_sample),
      compression_speed(compression_speed) {
  if (sample_rate == 96000) {
    factor = 2;
  } else if (sample_rate == 192000) {
    factor = 4;
  }
}

void RLAC_Blocks::generate_blocks_from_samples() {
  Features last_features = {0.0, 0.0, 0.0};
  float last_score = 0.0f;

  for (size_t i = 0; i < samples.size(); ++i) {
    const Features current_features = calculate_features(i);
    const float block_correlation_score =
        calculate_correlation(current_features);

    const size_t min_step = std::min(static_cast<size_t>(MIN_SAMPLES_PER_BLOCK),
                                     samples.size() - i);

    BlockCorrelation block_correlation = DIFFERENT_BLOCK;
    if (i != 0) {
      block_correlation = select_block_correlation(block_correlation_score);
    }

    if (block_correlation == SIMILAR_BLOCK &&
        blocks[block_pos - 1].size + min_step <=
            (MAX_SAMPLES_PER_BLOCK * factor)) {
      blocks[block_pos - 1].size += min_step;
      blocks[block_pos - 1].end_sample = i + min_step;

      pending_recalc = true;

      if (blocks[block_pos - 1].size + min_step >
          (MAX_SAMPLES_PER_BLOCK * factor)) {
        finalize_pending_block(block_correlation_score, current_features);
      }
    } else if (block_correlation == UNCERTAIN_BLOCK &&
               blocks[block_pos - 1].size + min_step <=
                   (MAX_SAMPLES_PER_BLOCK * factor)) {
      search_best_predictor_and_k_to_block(i, block_correlation_score,
                                           current_features, min_step);
    } else {
      finalize_pending_block(last_score, last_features);

      Block block = {.predictor = RAW,
                     .predictor_coefficients = {},
                     .end_sample = i + min_step,
                     .ks = {0},
                     .size = static_cast<uint16_t>(min_step)};

      blocks.push_back(block);
      add_predictor_and_k_to_block(i, block_pos, block_correlation_score,
                                   current_features);
      block_pos++;
    }

    i += min_step - 1;
    previous_features = current_features;
    last_features = current_features;
    last_score = block_correlation_score;
  }

  finalize_pending_block(last_score, last_features);
}
