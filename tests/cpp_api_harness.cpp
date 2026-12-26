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
#include "definitions.hpp"
#include "encoder.hpp"
#include "metadata.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

bool fail(const std::string &test_name, const std::string &msg) {
  std::cerr << "[FAIL] " << test_name << ": " << msg << "\n";
  return false;
}

bool pass(const std::string &test_name) {
  std::cout << "[PASS] " << test_name << "\n";
  return true;
}

std::vector<int32_t> make_stereo_signal(size_t frames_per_ch) {
  std::vector<int32_t> out(frames_per_ch * 2);
  for (size_t i = 0; i < frames_per_ch; ++i) {
    double t = static_cast<double>(i) / 48000.0;
    int32_t l = static_cast<int32_t>(18000.0 * std::sin(2.0 * 3.141592653589793 * 440.0 * t) +
                                     4000.0 * std::cos(2.0 * 3.141592653589793 * 1320.0 * t));
    int32_t r = static_cast<int32_t>(16000.0 * std::sin(2.0 * 3.141592653589793 * 554.37 * t) -
                                     3000.0 * std::sin(2.0 * 3.141592653589793 * 880.0 * t));
    // Deterministic tag in the low bits to detect any seek offset error
    l = (l & ~0x7) | static_cast<int32_t>(i & 0x7);
    r = (r & ~0x7) | static_cast<int32_t>((i >> 3) & 0x7);
    out[i * 2] = l;
    out[i * 2 + 1] = r;
  }
  return out;
}

bool test_metadata_tlv_roundtrip(const std::string &tmp_path) {
  const std::string name = "api_metadata_tlv_roundtrip";
  RLAC_Metadata meta;
  meta.add_string(META_TITLE, "Atlantic Symphony — Movement I");
  meta.add_string(META_ARTIST, "RLAC Orchestra & Hybrid AI");
  meta.add_string(META_ALBUM, " Lossless Suite 2026 ");
  meta.add_u64(META_PROVENANCE_ID, 0xCAFEBABE12345678ULL);

  std::vector<uint8_t> fake_cover(4096);
  for (size_t i = 0; i < fake_cover.size(); ++i) {
    fake_cover[i] = static_cast<uint8_t>((i * 73 + 19) & 0xFF);
  }
  meta.add_bytes(META_COVER_ART, fake_cover);

  meta.add_lyrics(LYRICS_LRC, "en-US", "[00:01.00] Café résumé naïve — UTF-8 lyrics test\n[00:05.50] End");
  meta.add_lyrics(LYRICS_TXT, "ja-JP", "無損音声コーデックテスト");
  meta.add_timed_comment(500, 1800, "producer", "String section entrance");
  meta.add_timed_comment(10200, 15000, "mastering", "Dynamic peak preserved");

  const size_t n_samples_ch = 40000; // > 1 frame (32768 + 7232)
  std::vector<int32_t> pcm = make_stereo_signal(n_samples_ch);

  RLAC_StreamEncoder enc;
  if (enc.open(tmp_path, RLAC_NORMAL, 16, 48000, 2, meta, false) != RLAC_OK) {
    return fail(name, "StreamEncoder::open failed");
  }
  // Feed irregular chunk sizes to exercise internal buffering
  size_t pos = 0;
  const size_t steps[] = {2, 14, 1026, 19998, 50000, 100000};
  size_t step_idx = 0;
  while (pos < pcm.size()) {
    size_t take = std::min(steps[step_idx % 6], pcm.size() - pos);
    std::vector<int32_t> slice(pcm.begin() + pos, pcm.begin() + pos + take);
    if (enc.write_samples(slice) != RLAC_OK) {
      return fail(name, "write_samples failed");
    }
    pos += take;
    step_idx++;
  }
  enc.finish();

  RLAC_StreamDecoder dec;
  if (dec.open(tmp_path) != RLAC_OK) {
    return fail(name, "StreamDecoder::open failed");
  }

  auto title_f = dec.metadata.get_field(META_TITLE);
  std::string title(title_f.data.begin(), title_f.data.end());
  if (title != "Atlantic Symphony — Movement I") {
    return fail(name, "META_TITLE mismatch: " + title);
  }

  auto prov_f = dec.metadata.get_field(META_PROVENANCE_ID);
  if (prov_f.data.size() != 8) {
    return fail(name, "META_PROVENANCE_ID has incorrect size");
  }
  uint64_t prov_val = 0;
  for (uint8_t b : prov_f.data) {
    prov_val = (prov_val << 8) | b;
  }
  if (prov_val != 0xCAFEBABE12345678ULL) {
    return fail(name, "META_PROVENANCE_ID value mismatch");
  }

  auto cover_f = dec.metadata.get_field(META_COVER_ART);
  if (cover_f.data != fake_cover) {
    return fail(name, "META_COVER_ART binary payload corrupted");
  }

  auto lyrics = dec.metadata.get_lyrics();
  if (lyrics.size() != 2 || lyrics[0].language != "en-US" || lyrics[0].format != LYRICS_LRC ||
      lyrics[1].language != "ja-JP") {
    return fail(name, "META_LYRICS mismatch");
  }

  auto comments = dec.metadata.get_timed_comments();
  if (comments.size() != 2 || comments[0].start_ms != 500 || comments[1].end_ms != 15000 ||
      comments[1].author != "mastering") {
    return fail(name, "META_TIMED_COMMENT mismatch");
  }

  std::vector<int32_t> decoded_all;
  std::vector<int32_t> batch;
  while (dec.has_more_frames()) {
    if (dec.read_frames(4, batch) != RLAC_OK) {
      return fail(name, "read_frames failed after metadata");
    }
    decoded_all.insert(decoded_all.end(), batch.begin(), batch.end());
  }

  if (decoded_all != pcm) {
    return fail(name, "decoded PCM is not bit-exact with original");
  }
  return pass(name);
}

bool test_seek_accuracy(const std::string &tmp_path) {
  const std::string name = "api_seek_to_sample";
  // 4 full frames + 1 partial frame = 32768 * 4 + 5000 = 136072 samples/channel
  const size_t total_ch_samples = 32768 * 4 + 5000;
  std::vector<int32_t> pcm = make_stereo_signal(total_ch_samples);

  RLAC_StreamEncoder enc;
  if (enc.open(tmp_path, RLAC_FAST, 16, 48000, 2) != RLAC_OK) {
    return fail(name, "encoder open failed");
  }
  enc.write_samples(pcm);
  enc.finish();

  RLAC_StreamDecoder dec;
  if (dec.open(tmp_path) != RLAC_OK) {
    return fail(name, "decoder open failed");
  }

  // Target sequence: forward, exact frame boundary, backward, start (0), last frame
  const uint64_t targets[] = {
      65536,          // exact start of frame 2
      70000,          // middle of frame 2
      32768,          // seek backward -> frame 1
      131072 + 4999,  // last sample in file (frame 4)
      0,              // seek back to absolute start (frame 0)
      32767,          // last sample of frame 0
  };

  for (uint64_t target : targets) {
    if (dec.seek_to_sample(target) != RLAC_OK) {
      return fail(name, "seek_to_sample failed for target=" + std::to_string(target));
    }
    // seek_to_sample positions at the start of the frame containing target
    uint64_t expected_frame_start = (target / 32768ULL) * 32768ULL;
    if (dec.current_sample != expected_frame_start) {
      return fail(name, "incorrect current_sample after seek: got=" +
                            std::to_string(dec.current_sample) +
                            " expected=" + std::to_string(expected_frame_start));
    }

    std::vector<int32_t> frame_pcm;
    if (dec.read_frames(1, frame_pcm) != RLAC_OK) {
      return fail(name, "read_frames(1) failed after seek");
    }

    size_t offset_in_frame = static_cast<size_t>(target - expected_frame_start);
    if ((offset_in_frame + 1) * 2 > frame_pcm.size()) {
      return fail(name, "decoded frame smaller than target offset");
    }

    int32_t got_l = frame_pcm[offset_in_frame * 2];
    int32_t got_r = frame_pcm[offset_in_frame * 2 + 1];
    int32_t exp_l = pcm[target * 2];
    int32_t exp_r = pcm[target * 2 + 1];
    if (got_l != exp_l || got_r != exp_r) {
      return fail(name, "sample mismatch after seek at target=" + std::to_string(target));
    }
  }

  // Seeking past EOF must return an error without crashing
  if (dec.seek_to_sample(total_ch_samples) == RLAC_OK) {
    return fail(name, "out-of-bounds seek (>= total_samples) should fail");
  }
  if (dec.seek_to_sample(total_ch_samples + 999999ULL) == RLAC_OK) {
    return fail(name, "seek far past EOF should fail");
  }

  return pass(name);
}

bool test_in_memory_decode_api(const std::string &tmp_path) {
  const std::string name = "api_in_memory_encode_decode";
  const size_t n_samples = 12345;
  std::vector<int32_t> pcm = make_stereo_signal(n_samples);

  auto stream = rlac::encoder::encode(pcm, RLAC_NORMAL, 16, 48000, 2);
  rlac::encoder::write_file(tmp_path, stream);

  RLAC_Result res = rlac::decoder::decode(tmp_path);
  if (res.status != RLAC_OK || res.output.data == nullptr) {
    return fail(name, "rlac::decoder::decode failed");
  }

  bool ok = (res.output.sample_count == pcm.size()) &&
            (res.output.sample_rate == 48000) &&
            (res.output.num_channels == 2) &&
            (res.output.bits_per_sample == 16) &&
            (std::memcmp(res.output.data, pcm.data(), pcm.size() * sizeof(int32_t)) == 0);
  delete[] res.output.data;

  if (!ok) {
    return fail(name, "buffer returned by rlac::decoder::decode differs from original");
  }
  return pass(name);
}

} // namespace

int main(int argc, char *argv[]) {
  std::string tmp_dir = (argc >= 2) ? argv[1] : "/tmp";
  int failures = 0;

  if (!test_metadata_tlv_roundtrip(tmp_dir + "/api_meta.rlac"))
    failures++;
  if (!test_seek_accuracy(tmp_dir + "/api_seek.rlac"))
    failures++;
  if (!test_in_memory_decode_api(tmp_dir + "/api_mem.rlac"))
    failures++;

  return failures == 0 ? 0 : 1;
}
