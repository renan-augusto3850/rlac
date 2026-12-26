# `librlac++` C++ API Guide

This guide covers the core streaming, seeking, and metadata APIs provided by `librlac++`.

---

## Streaming Encoding (Integer PCM & Float 32-bit)

```cpp
#include "librlac++/encoder.hpp"

RLAC_Metadata meta;
meta.add_field(META_TITLE, "Example Track");
meta.add_field(META_ARTIST, "Example Artist");
meta.add_lyrics(LYRICS_PLAIN, "en", "Hello lossless world");
meta.add_timed_comment(1500, 4000, "Producer", "Chorus starts here");

RLAC_StreamEncoder encoder;
if (encoder.open("track.rlac", RLAC_SLOW, 16, 44100, 2, meta, /*is_float=*/false) == RLAC_OK) {
    // Feed interleaved int32_t PCM chunks (or std::vector<float> when is_float=true)
    encoder.write_samples(interleaved_int32_chunk);
    encoder.finish(); // Writes remaining samples, patches frame count & PCM MD5
}
```

---

## Streaming Decoding & Integrity Verification

```cpp
#include "librlac++/decoder.hpp"

RLAC_StreamDecoder decoder;
if (decoder.open("track.rlac") == RLAC_OK) {
    // Access metadata immediately after open()
    auto title = decoder.metadata.get_field(META_TITLE);
    auto lyrics = decoder.metadata.get_lyrics();
    auto comments = decoder.metadata.get_timed_comments();

    std::vector<int32_t> batch;
    while (decoder.has_more_frames()) {
        RLAC_StatusCode status = decoder.read_frames(8, batch);
        if (status != RLAC_OK) {
            // CRC-8, CRC-16, structural, or final PCM MD5 mismatch
            break;
        }
        // Consume interleaved samples in `batch`
    }
}
```

---

## Sample-Accurate Seeking

`RLAC_StreamDecoder::seek_to_sample(uint64_t target_sample)` navigates directly to the frame containing `target_sample` using frame byte-length headers without decoding skipped frames:

```cpp
if (decoder.seek_to_sample(44100 * 30) == RLAC_OK) {
    // `decoder.current_sample` now points to the start of the target frame
    std::vector<int32_t> frame_samples;
    decoder.read_frames(1, frame_samples);
}
```

*Note: Calling `seek_to_sample()` disables full-stream MD5 verification for the remainder of that playback session since skipped samples are not decoded; per-frame CRC-8 and CRC-16 remain active.*

---

## In-Memory Convenience API

For small files where streaming is unnecessary, `rlac::decoder::decode(filename)` decodes the entire file into memory in a single call and returns an `RLAC_Result` containing the decoded `RLAC_OutputBuffer` and status code.
