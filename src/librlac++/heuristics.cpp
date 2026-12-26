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

#include "heuristics.hpp"
#include "definitions.hpp"
#include <cmath>
#include <cstdint>
#include <vector>

template <typename S> void calculate_energy(int64_t *energy, S sample) {
  *energy += (uint64_t)sample * sample;
}

template <typename S>
void calculate_delta(int64_t *delta, const S actual_sample,
                     const S past_sample) {

  *delta += std::abs(actual_sample - past_sample);
}

template <typename S>
void check_zcr(uint64_t *zcr, const S actual_sample, const S past_sample) {

  int64_t product = (uint64_t)actual_sample * past_sample;

  if (product < 0) {
    (*zcr)++;
  }
}

void normalize_energy(float *norm_energy, const int64_t &energy,
                      const uint8_t &bits_per_sample, const size_t &total) {
  double rms = total > 0 ? std::sqrt(static_cast<double>(energy) / total) : 0.0;
  *norm_energy = static_cast<float>(
      std::min(1.0, rms / std::ldexp(1.0, bits_per_sample - 1)));
}

void normalize_zcr(float *norm_zcr, const size_t &zcr, const size_t &total) {
  *norm_zcr = total > 0 ? static_cast<float>(zcr) / total : 0.0f;
}

void normalize_delta(double *norm_delta, const int64_t &delta,
                     const uint64_t &energy, const size_t &total) {
  if (total <= 1) {
    *norm_delta = 0.0;
    return;
  }

  double delta_avg = (double)delta / (total - 1);
  double energy_avg = (double)energy / total;
  double delta_rel = delta_avg / (std::sqrt(energy_avg) + E);

  *norm_delta = delta_rel / (delta_rel + C);
}

float rlac::heuristics::calculate_score(const Features &previous_features,
                                        const Features &actual_features) {

  float diff_delta = previous_features.norm_delta - actual_features.norm_delta;
  float diff_energy =
      previous_features.norm_energy - actual_features.norm_energy;
  float diff_zcr = previous_features.norm_zcr - actual_features.norm_zcr;

  return W1 * std::abs(diff_delta) + W2 * std::abs(diff_energy) +
         W3 * std::abs(diff_zcr);
}

Features
rlac::heuristics::calculate_features(const std::vector<int32_t> &samples,
                                     const uint8_t &bits_per_sample,
                                     const size_t &start, const size_t &end) {

  // raw values
  int64_t energy = 0;
  int64_t delta = 0;
  uint64_t zcr = 0;

  // normalized values
  float norm_energy = 0;
  double norm_delta = 0;
  float norm_zcr = 0;

  for (size_t i = start + 1; i < end; i++) {
    calculate_energy(&energy, samples[i]);
    calculate_delta(&delta, samples[i], samples[i - 1]);
    check_zcr(&zcr, samples[i], samples[i - 1]);
  }

  const size_t total = end > start ? (end - start) : 0;
  normalize_delta(&norm_delta, delta, energy, total);
  normalize_energy(&norm_energy, energy, bits_per_sample, total);
  normalize_zcr(&norm_zcr, zcr, total);

  return {norm_delta, norm_energy, norm_zcr};
}

Features
rlac::heuristics::calculate_features(const std::vector<int32_t> &samples,
                                     const uint8_t &bits_per_sample,
                                     const size_t &start) {

  const size_t end = std::min(samples.size(), start + MAX_TEST_SAMPLES);

  // raw values
  int64_t energy = 0;
  int64_t delta = 0;
  uint64_t zcr = 0;

  // normalized values
  float norm_energy = 0;
  double norm_delta = 0;
  float norm_zcr = 0;

  for (size_t i = start + 1; i < end; i++) {
    calculate_energy(&energy, samples[i]);
    calculate_delta(&delta, samples[i], samples[i - 1]);
    check_zcr(&zcr, samples[i], samples[i - 1]);
  }

  const size_t total = end > start ? (end - start) : 0;
  normalize_delta(&norm_delta, delta, energy, total);
  normalize_energy(&norm_energy, energy, bits_per_sample, total);
  normalize_zcr(&norm_zcr, zcr, total);

  return {norm_delta, norm_energy, norm_zcr};
}
