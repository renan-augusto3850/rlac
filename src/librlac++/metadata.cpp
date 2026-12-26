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

#include "metadata.hpp"
#include <cstdint>
#include <vector>

void RLAC_Metadata::add_string(uint16_t id, std::string str) {
  std::vector<uint8_t> bytes(str.size());

  for (size_t i = 0; i < str.size(); ++i) {
    bytes[i] = static_cast<uint8_t>(str[i]);
  }

  fields.push_back(MetadataField{.id = id, .data = bytes});
}

void RLAC_Metadata::add_u64(uint16_t id, uint64_t val) {
  std::vector<uint8_t> bytes(8);

  bytes[0] = (val >> 56) & 0xFF;
  bytes[1] = (val >> 48) & 0xFF;
  bytes[2] = (val >> 40) & 0xFF;
  bytes[3] = (val >> 32) & 0xFF;
  bytes[4] = (val >> 24) & 0xFF;
  bytes[5] = (val >> 16) & 0xFF;
  bytes[6] = (val >> 8) & 0xFF;
  bytes[7] = val & 0xFF;

  fields.push_back(MetadataField{.id = id, .data = bytes});
}

void RLAC_Metadata::add_bytes(uint16_t id, const std::vector<uint8_t> &bytes) {
  fields.push_back(MetadataField{.id = id, .data = bytes});
}

void RLAC_Metadata::add_lyrics(LyricsFormat format, const std::string &language,
                               const std::string &content) {
  std::vector<uint8_t> bytes(2);

  bytes[0] = static_cast<uint8_t>(format);
  bytes[1] = std::min(language.size(), (size_t)255);
  bytes.insert(bytes.end(), language.begin(), language.begin() + bytes[1]);
  bytes.insert(bytes.end(), content.begin(), content.end());

  add_bytes(META_LYRICS, bytes);
}

void RLAC_Metadata::add_timed_comment(uint32_t start_ms, uint32_t end_ms,
                                      const std::string &author,
                                      const std::string &text) {
  std::vector<uint8_t> bytes(9);

  bytes[0] = (start_ms >> 24) & 0xFF;
  bytes[1] = (start_ms >> 16) & 0xFF;
  bytes[2] = (start_ms >> 8) & 0xFF;
  bytes[3] = start_ms & 0xFF;

  bytes[4] = (end_ms >> 24) & 0xFF;
  bytes[5] = (end_ms >> 16) & 0xFF;
  bytes[6] = (end_ms >> 8) & 0xFF;
  bytes[7] = end_ms & 0xFF;

  bytes[8] = std::min(author.size(), (size_t)255);

  bytes.insert(bytes.end(), author.begin(), author.begin() + bytes[8]);
  bytes.insert(bytes.end(), text.begin(), text.end());

  add_bytes(META_TIMED_COMMENT, bytes);
}

std::vector<TimedComment> RLAC_Metadata::get_timed_comments() const {
  std::vector<TimedComment> searched_timed_comments = {};

  for (const MetadataField &field : get_fields(META_TIMED_COMMENT)) {
    if (field.data.size() < 9)
      continue;

    uint32_t start_ms = static_cast<uint32_t>(field.data[0]) << 24 |
                        static_cast<uint32_t>(field.data[1] << 16) |
                        static_cast<uint32_t>(field.data[2] << 8) |
                        field.data[3];

    uint32_t end_ms = static_cast<uint32_t>(field.data[4]) << 24 |
                      static_cast<uint32_t>(field.data[5] << 16) |
                      static_cast<uint32_t>(field.data[6] << 8) | field.data[7];

    uint8_t author_len = field.data[8];

    if (9 + author_len > field.data.size())
      continue;

    std::string author(field.data.begin() + 9,
                       field.data.begin() + 9 + author_len);

    std::string text(field.data.begin() + 9 + author_len, field.data.end());

    searched_timed_comments.push_back(TimedComment{.start_ms = start_ms,
                                                   .end_ms = end_ms,
                                                   .author = author,
                                                   .text = text});
  }

  return searched_timed_comments;
}

std::vector<LyricsEntry> RLAC_Metadata::get_lyrics() const {
  std::vector<LyricsEntry> searched_lyrics = {};

  for (const MetadataField &field : get_fields(META_LYRICS)) {
    if (field.data.size() < 2)
      continue;

    LyricsFormat format = static_cast<LyricsFormat>(field.data[0]);

    size_t lang_len = field.data[1];

    if (2 + lang_len > field.data.size())
      continue;

    std::string language(field.data.begin() + 2,
                         field.data.begin() + 2 + lang_len);

    std::string content(field.data.begin() + 2 + lang_len, field.data.end());

    searched_lyrics.push_back(LyricsEntry{
        .format = format, .language = language, .content = content});
  }

  return searched_lyrics;
}

MetadataField RLAC_Metadata::get_field(uint16_t id) const {
  for (const MetadataField &field : fields) {
    if (field.id == id) {
      return field;
    }
  };

  return MetadataField{};
}

std::vector<MetadataField> RLAC_Metadata::get_fields(uint16_t id) const {
  std::vector<MetadataField> searched_fields = {};

  for (const MetadataField &field : fields) {
    if (field.id == id) {
      searched_fields.push_back(field);
    }
  };

  return searched_fields;
}

std::vector<uint8_t> RLAC_Metadata::serialize() const {
  std::vector<uint8_t> out;

  for (const MetadataField &field : fields) {
    out.push_back((field.id >> 8) & 0xFF);
    out.push_back(field.id & 0xFF);

    uint32_t size = field.data.size();

    out.push_back((size >> 24) & 0xFF);
    out.push_back((size >> 16) & 0xFF);
    out.push_back((size >> 8) & 0xFF);
    out.push_back(size & 0xFF);

    out.insert(out.end(), field.data.begin(), field.data.end());
  }

  return out;
}

bool RLAC_Metadata::deserialize(const std::vector<uint8_t> &raw) {
  size_t pos = 0;

  fields.clear();

  while (pos < raw.size()) {
    if (pos + 6 > raw.size())
      return false;

    uint16_t id = static_cast<uint32_t>(raw[pos] << 8) | raw[pos + 1];

    uint32_t size = static_cast<uint32_t>(raw[pos + 2]) << 24 |
                    static_cast<uint32_t>(raw[pos + 3] << 16) |
                    static_cast<uint32_t>(raw[pos + 4] << 8) | raw[pos + 5];

    pos += 6;

    if (pos + size > raw.size())
      return false;

    MetadataField field;

    field.id = id;
    field.data.insert(field.data.end(), raw.begin() + pos,
                      raw.begin() + pos + size);

    fields.push_back(field);

    pos += size;
  }

  return true;
}
