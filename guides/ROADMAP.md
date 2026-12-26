# RLAC Future Roadmap

The following capabilities are planned for upcoming versions and are **not yet included** in the current release:

---

## 1. Improved IEEE Float 32-bit Compression
- **Current state:** Bit-exact IEEE 754 Float 32-bit storage is fully supported via reversible integer mapping (preserving `-0.0f`, `> 0 dBFS` headroom, and subnormals).
- **Planned:** Dedicated exponent/mantissa decorrelation and specialized prediction to close the compression gap against dedicated floating-point compressors such as WavPack.

## 2. Object-Based Spatial Audio
- **Current state:** RLAC natively supports up to 255 independent channels and an extensible 16-bit TLV metadata architecture.
- **Planned:** Implement the `0x05xx` spatial metadata specification (`META_SPATIAL_CONFIG` for bed layouts such as 5.1 / 7.1 / 7.1.4 and `META_SPATIAL_OBJECT` for 3D keyframe trajectories), mapping audio objects onto native RLAC channels alongside bed channels and restricting stereo pairing to bed channels.

## 3. Ultra-High Compression Presets (`xslow` / `2xslow`)
- **Current state:** `fast`, `normal`, and `slow` presets provide fast encoding with competitive compression against FLAC and WavPack.
- **Planned:** Introduce deeper search presets (`xslow` and `2xslow`) incorporating multi-stage / adaptive filtering (such as LMS/NLMS and cross-channel correlation) and modern entropy coding (such as rANS) aimed at outperforming `FLAC -12` and `WavPack -hh -x3` on complex material.

## 4. Improved Hi-Res (24-bit / 96–192 kHz) Compression
- **Current state:** `RLAC slow` already outperforms `FLAC -8`, `WavPack -hh -x3`, `TTA`, and `ALAC` on 24-bit / 96 kHz Hi-Res audio while encoding over 3x faster than `FLAC -12`.
- **Planned:** Further tune prediction orders, windowing, and quantization precision specifically for high-resolution 24-bit / 96–192 kHz masters.

## 5. Formal LaTeX Technical Specification
- **Planned:** Publish a formal LaTeX specification documenting the complete RLAC bitstream format, mathematical models, prediction/entropy algorithms, and the `librlac++` library interface.
