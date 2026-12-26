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

#include "bitreader.hpp"
#include <cstddef>
#include <ios>
#include <iosfwd>
#include <utility>

RLAC_BitReader::RLAC_BitReader(std::ifstream &&input_file)
    : file(std::move(input_file)), crc(CRC16) {
  if (file.is_open()) {
    file.seekg(0, file.end);

    file_size = file.tellg();

    file.seekg(0, file.beg);
  }
}

RLAC_BitReader::~RLAC_BitReader() { file.close(); }

void RLAC_BitReader::next_byte() {
  if (buf_pos == buf_len) {
    file.read(reinterpret_cast<char *>(buffer), sizeof(buffer));
    buf_len = static_cast<size_t>(file.gcount());
    buf_pos = 0;
    if (buf_len == 0) {
      is_eof = true;
    }
  }

  if (!is_eof) {
    current_byte = buffer[buf_pos++];

    crc.add_byte(current_byte);
  }
}

void RLAC_BitReader::align_byte() {
  if (bit_pos > 0) {
    bit_pos = 8;
  }
}

void RLAC_BitReader::skip_bytes(size_t n) {
  align_byte();
  size_t in_buf = buf_len - buf_pos;
  if (n <= in_buf) {
    buf_pos += n;
  } else {
    file.seekg(static_cast<std::streamoff>(n - in_buf), std::ios::cur);
    buf_pos = 0;
    buf_len = 0;
  }
  bit_pos = 8;
}

std::vector<uint8_t> RLAC_BitReader::read_bytes(size_t n) {
  align_byte();

  const size_t from_buf = std::min(n, buf_len - buf_pos);

  std::vector<uint8_t> bytes(n);

  for (size_t i = 0; i < from_buf; ++i) {
    bytes[i] = buffer[buf_pos++];
  }

  const size_t remaining = n - from_buf;

  if (remaining > 0) {
    file.read(reinterpret_cast<char *>(bytes.data() + from_buf), remaining);

    const size_t actually_read = static_cast<size_t>(file.gcount());

    if (actually_read < remaining) {
      is_eof = true;

      bytes.resize(from_buf + actually_read);
    }
  }

  bit_pos = 8;

  return bytes;
}

std::streampos RLAC_BitReader::tell_byte() {
  align_byte();

  file.clear();

  return file.tellg() - static_cast<std::streamoff>(buf_len - buf_pos);
}

void RLAC_BitReader::reset_to(std::streampos pos) {
  file.clear();

  file.seekg(pos);

  buf_pos = 0;
  buf_len = 0;
  bit_pos = 8;
  is_eof = false;
}

size_t RLAC_BitReader::bytes_remaining() {
  std::streampos pos = tell_byte();

  return pos >= file_size ? 0 : file_size - pos;
}
