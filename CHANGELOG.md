# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and the project uses
semantic versioning with pre-1.0 API caveats.

## Unreleased

## 0.1.0 - 2026-12-06

### Added

- C++20 library and `cx` command-line tool for model-relative complexity
  reports.
- Self-describing coding bounds for stored, adaptive order-k, LZSS, LZ78,
  LZ76, PPM-C, and adaptive context-mixture models.
- Arithmetic coding with independent decoder validation and malformed-stream
  rejection.
- Byte and conditional entropy, LZ phrase measures, normalized compression
  distance, block-entropy profiles, logical-depth proxy, and MDL-shaped
  effective-complexity proxy.
- Domain adapters for bytes, UTF-8 text, source, PGM/PPM/BMP images,
  expressions, numeric series, and undirected graphs.
- Text, JSON (`cx.report.v1`), and standalone SVG output.
- CMake install/export, `find_package(cx)` consumer example, and Windows
  MSVC plus Linux GCC CI.
- MIT license, citation metadata, research-use guide, contribution guide, and
  security policy.

### Validation

- 8,882 deterministic checks pass in the tested MSVC and GCC builds.
- Round trips for every model; exhaustive LZ76 comparison through length 12;
  malformed-stream and cap tests; periodic, random, Thue-Morse, and pi samples.

### Known limitations

- No external benchmark corpus or calibrated comparison with established
  compressors is bundled.
- Effective complexity and logical depth are proxies, not formal measures.
- LZ76, PPM-C, and the context mixture are capped at 1 MiB; the CLI default
  input limit is 16 MiB.
- No dedicated image or source/expression coding model.
