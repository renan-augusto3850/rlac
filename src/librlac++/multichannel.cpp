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

#include "multichannel.hpp"
#include "definitions.hpp"
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

std::vector<std::vector<int32_t>>
rlac::multichannel::deinterleave(const std::vector<int32_t> &samples,
                                 const uint8_t &num_channels) {
  std::vector<std::vector<int32_t>> channels;

  channels.reserve(num_channels);

  size_t current_channel = 0;

  for (size_t i = 0; i < num_channels; ++i) {
    channels.push_back({});

    channels[i].reserve(samples.size() / num_channels);
  }

  for (size_t i = 0; i < samples.size(); ++i) {
    channels[current_channel].push_back(samples[i]);

    current_channel++;

    if (current_channel == num_channels) {
      current_channel = 0;
    }
  }

  return channels;
}

std::vector<std::vector<int32_t>>
rlac::multichannel::deinterleave(const std::vector<int32_t> &samples,
                                 const uint8_t &num_channels,
                                 const size_t &start, const size_t &end) {
  std::vector<std::vector<int32_t>> channels;

  const size_t size = end - start;

  channels.reserve(num_channels);

  size_t current_channel = 0;

  for (size_t i = 0; i < num_channels; ++i) {
    channels.push_back({});

    channels[i].reserve(size / num_channels);
  }

  for (size_t i = start; i < end; ++i) {
    channels[current_channel].push_back(samples[i]);

    current_channel++;

    if (current_channel == num_channels) {
      current_channel = 0;
    }
  }

  return channels;
}

std::vector<int32_t> rlac::multichannel::interleave(
    const std::vector<std::vector<int32_t>> &channels) {
  if (channels.empty())
    return {};

  size_t num_channels = channels.size();
  size_t num_samples = channels[0].size();

  std::vector<int32_t> samples;
  samples.reserve(num_samples * num_channels);

  for (size_t i = 0; i < num_samples; ++i) {
    for (size_t c = 0; c < num_channels; ++c) {
      samples.push_back(channels[c][i]);
    }
  }

  return samples;
}

MultiChannelData rlac::multichannel::encode_stereo(
    const std::vector<std::vector<int32_t>> &channels,
    const uint8_t &bits_per_sample) {
  MultiChannelData multichannel_data;

  multichannel_data.channels.reserve(channels.size());

  for (size_t c = 0; c + 1 < channels.size(); c += 2) {
    const uint64_t channel_size = channels[c].size();

    multichannel_data.channels.push_back({});
    multichannel_data.channels.push_back({});

    multichannel_data.channels[c].reserve(channel_size);
    multichannel_data.channels[c + 1].reserve(channel_size);

    uint64_t sum_l = 0, sum_r = 0, sum_m = 0, sum_s = 0;
    for (size_t i = 1; i < channel_size; ++i) {
      int32_t l = channels[c][i];
      int32_t p_l = channels[c][i - 1];
      int32_t r = channels[c + 1][i];
      int32_t p_r = channels[c + 1][i - 1];
      int32_t side = l - r;
      int32_t p_side = p_l - p_r;
      int32_t mid = r + (side >> 1);
      int32_t p_mid = p_r + (p_side >> 1);
      sum_l += std::abs(l - p_l);
      sum_r += std::abs(r - p_r);
      sum_m += std::abs(mid - p_mid);
      sum_s += std::abs(side - p_side);
    }
    uint64_t cost_lr = sum_l + sum_r;
    uint64_t cost_ms = sum_m + sum_s;
    uint64_t cost_ls = sum_l + sum_s;
    uint64_t cost_rs = sum_r + sum_s;

    StereoMode best_mode = STEREO_INDEPENDENT;
    uint64_t best_cost = cost_lr;
    if (bits_per_sample != 32) {
      if (cost_ms < best_cost) {
        best_cost = cost_ms;
        best_mode = STEREO_MID_SIDE;
      }
      if (cost_ls < best_cost) {
        best_cost = cost_ls;
        best_mode = STEREO_LEFT_SIDE;
      }
      if (cost_rs < best_cost) {
        best_cost = cost_rs;
        best_mode = STEREO_RIGHT_SIDE;
      }
    }

    if (best_mode == STEREO_MID_SIDE) {

      for (size_t i = 0; i < channel_size; ++i) {
        int32_t l = channels[c][i];
        int32_t r = channels[c + 1][i];

        int32_t side = l - r;
        int32_t mid = r + (side >> 1);

        multichannel_data.channels[c].push_back(mid);
        multichannel_data.channels[c + 1].push_back(side);
      }

      multichannel_data.stereo_modes.push_back(STEREO_MID_SIDE);
    } else if (best_mode == STEREO_LEFT_SIDE) {

      for (size_t i = 0; i < channel_size; ++i) {
        int32_t l = channels[c][i];
        int32_t r = channels[c + 1][i];

        int32_t side = l - r;

        multichannel_data.channels[c].push_back(l);
        multichannel_data.channels[c + 1].push_back(side);
      }

      multichannel_data.stereo_modes.push_back(STEREO_LEFT_SIDE);
    } else if (best_mode == STEREO_RIGHT_SIDE) {

      for (size_t i = 0; i < channel_size; ++i) {
        int32_t l = channels[c][i];
        int32_t r = channels[c + 1][i];

        int32_t side = l - r;

        multichannel_data.channels[c].push_back(r);
        multichannel_data.channels[c + 1].push_back(side);
      }

      multichannel_data.stereo_modes.push_back(STEREO_RIGHT_SIDE);
    } else {
      multichannel_data.channels[c] = channels[c];
      multichannel_data.channels[c + 1] = channels[c + 1];

      multichannel_data.stereo_modes.push_back(STEREO_INDEPENDENT);
    }
  }

  if (channels.size() % 2 != 0) {
    multichannel_data.channels.push_back(channels.back());
  }

  return multichannel_data;
}

std::vector<std::vector<int32_t>> rlac::multichannel::decode_stereo(
    const std::vector<std::vector<int32_t>> &channels,
    const std::vector<StereoMode> &stereo_modes) {
  std::vector<std::vector<int32_t>> decoded_channels;

  decoded_channels.resize(channels.size());

  for (size_t c = 0; c + 1 < channels.size(); c += 2) {

    switch (stereo_modes[c / 2]) {
    case STEREO_MID_SIDE: {

      std::vector<int32_t> mid = channels[c];
      std::vector<int32_t> side = channels[c + 1];

      decoded_channels[c].reserve(mid.size());
      decoded_channels[c + 1].reserve(mid.size());

      for (size_t i = 0; i < mid.size(); ++i) {
        int32_t m = mid[i];
        int32_t s = side[i];

        int32_t r = m - (s >> 1);
        int32_t l = r + s;

        decoded_channels[c].push_back(l);
        decoded_channels[c + 1].push_back(r);
      }
      break;
    }

    case STEREO_LEFT_SIDE: {

      std::vector<int32_t> left = channels[c];
      std::vector<int32_t> side = channels[c + 1];

      decoded_channels[c].reserve(left.size());
      decoded_channels[c + 1].reserve(left.size());

      for (size_t i = 0; i < left.size(); ++i) {
        int32_t s = side[i];
        int32_t l = left[i];

        int32_t r = l - s;

        decoded_channels[c].push_back(l);
        decoded_channels[c + 1].push_back(r);
      }
      break;
    }
    case STEREO_RIGHT_SIDE: {

      std::vector<int32_t> right = channels[c];
      std::vector<int32_t> side = channels[c + 1];

      decoded_channels[c].reserve(right.size());
      decoded_channels[c + 1].reserve(right.size());

      for (size_t i = 0; i < right.size(); ++i) {
        int32_t r = right[i];
        int32_t s = side[i];

        int32_t l = r + s;

        decoded_channels[c].push_back(l);
        decoded_channels[c + 1].push_back(r);
      }
      break;
    }
    default: {
      decoded_channels[c] = channels[c];
      decoded_channels[c + 1] = channels[c + 1];
      break;
    }
    }
  }

  if (channels.size() % 2 != 0) {
    decoded_channels.back() = channels.back();
  }

  return decoded_channels;
}
