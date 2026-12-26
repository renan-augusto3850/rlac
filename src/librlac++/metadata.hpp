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

#ifndef RLAC_METADATA_HPP
#define RLAC_METADATA_HPP

#include <cstdint>
#include <string>
#include <vector>

enum MetadataFieldId : uint16_t {
  META_TITLE = 0x0001,
  META_ARTIST,
  META_ALBUM,
  META_GENRE,
  META_DATE,
  META_TRACK_NUMBER,
  META_COVER_ART,

  META_CREATION_METHOD = 0x0100,
  META_PROVENANCE_ID,
  META_PROVENANCE_NAMESPACE,
  META_MODEL_ID,
  META_CREATION_TIMESTAMP,

  META_COPYRIGHT = 0x0200,
  META_LICENSE_ID,
  META_ENCODER_INFO,
  META_LOUDNESS,

  META_VORBIS_COMMENTS = 0x0300,

  META_LYRICS = 0x0400,
  META_TIMED_COMMENT
};

enum LyricsFormat : uint8_t {
  LYRICS_TXT,
  LYRICS_LRC,
  LYRICS_JSON,
  LYRICS_SRT_VTT,
  LYRICS_CUSTOM = 255
};

struct LyricsEntry {
  LyricsFormat format = LYRICS_TXT;
  std::string language;
  std::string content;
};

struct TimedComment {
  uint32_t start_ms = 0;
  uint32_t end_ms = 0;
  std::string author;
  std::string text;
};

enum CreationMethod : uint8_t {
  UNKNOWN,
  HUMAN,
  DAW,
  AI_GENERATED,
  HYBRID,
  SYNTHETIZER
};

struct MetadataField {
  uint16_t id = 0;
  std::vector<uint8_t> data;
};

struct RLAC_Metadata {
  std::vector<MetadataField> fields;

  void add_string(uint16_t id, std::string str);
  void add_u64(uint16_t id, uint64_t val);
  void add_bytes(uint16_t id, const std::vector<uint8_t> &bytes);
  void add_lyrics(LyricsFormat format, const std::string &language,
                  const std::string &content);
  void add_timed_comment(uint32_t start_ms, uint32_t end_ms,
                         const std::string &author, const std::string &text);
  std::vector<TimedComment> get_timed_comments() const;
  std::vector<LyricsEntry> get_lyrics() const;
  MetadataField get_field(uint16_t id) const;
  std::vector<MetadataField> get_fields(uint16_t id) const;
  std::vector<uint8_t> serialize() const;
  bool deserialize(const std::vector<uint8_t> &raw);
};

#endif
