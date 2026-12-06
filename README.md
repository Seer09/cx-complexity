# cx

cx is a small C++20 library and command-line tool for reporting
model-relative complexity facts about bytes, text, source code, images,
arithmetic expressions, numeric series, and graphs.

It deliberately does **not** produce a single complexity score. It reports:

- self-describing code lengths (upper bounds) under several named models;
- entropy and parsing measures;
- a multi-scale block-entropy profile;
- a normalized compression distance (NCD);
- domain-specific descriptive measures.

The central accounting rule is

~~~
C(x) <= L(M) + L(x | M)
~~~

Every coding-bound bit count in a report is an upper bound for one explicitly
named model. Descriptive bit values, estimates, and proxies carry their own
evidence labels. There is no absolute Kolmogorov complexity here.

> **Status:** experimental research code. It is not a production complexity
> oracle, and its proxies are not calibrated against a published benchmark
> suite. Read [Limits and non-goals](#limits-and-non-goals) and
> [docs/research.md](docs/research.md) before using results in a paper.

## Status

This is the 0.1.0 foundation. The following are implemented and tested:

| Area | Implemented |
| --- | --- |
| Coding | 32-bit arithmetic coder, bit I/O, round-trip tests |
| Models | stored, adaptive order-k, LZSS, LZ78, LZ76, PPM-C, adaptive context mixture |
| Parsing measures | LZ76 phrase count and coding bound (exact suffix automaton, 1 MiB cap), LZ78 phrases |
| Measures | byte/conditional entropy, bits per symbol, block-entropy profile, NCD |
| Domains | bytes, UTF-8 text, C-like/Python source, binary PGM/PPM and uncompressed BMP, arithmetic expressions, numeric series, undirected edge lists |
| Output | terminal text, JSON (cx.report.v1), standalone SVG |
| Packaging | CMake install/export, find_package(cx CONFIG REQUIRED) consumer test |

Not implemented yet: BDM/CTM, source AST coding bounds, a dedicated image
coder, expression rewrite search, and a decomposition-based sophistication
proxy. See
[Limits](#limits-and-non-goals).

## Quick start

Requirements: a C++20 compiler, CMake 3.24 or newer, and (optionally)
Ninja. There are no third-party libraries.

On Windows, the checked-in helper locates Visual Studio through vswhere:

~~~bat
scripts\dev.cmd all
build\debug\cx.exe --help
~~~

It uses CX_VCVARS if set, otherwise the latest Visual Studio installation with
the C++ toolchain. It puts the Visual Studio CMake and Ninja on PATH and
supports configure, build, test, release, and all.

A direct CMake build works with any C++20 toolchain:

~~~bat
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCX_WERROR=ON
cmake --build build
ctest --test-dir build --output-on-failure
~~~

With MSVC, the checked-in presets are also available:

~~~bat
cmake --preset msvc-debug
cmake --build --preset msvc-debug
ctest --preset msvc-debug
~~~

Release builds use /WX through preset msvc-release.

### Install and consume

~~~bat
cmake --install build --prefix out\install\cx
~~~

Then a consumer can use:

~~~cmake
find_package(cx CONFIG REQUIRED)
target_link_libraries(app PRIVATE cx::cx)
~~~

and:

~~~cpp
#include <cx/cx.hpp>

#include <vector>

int main() {
    const std::vector<std::uint8_t> data = {'h', 'e', 'l', 'l', 'o'};
    const cx::Report report = cx::analyze_bytes("hello.txt", data);
    return report.bounds.empty() ? 1 : 0;
}
~~~

A source-only archive with the license and research metadata can be produced
from the build tree:

~~~bat
cpack --config build/CPackSourceConfig.cmake -G TGZ
~~~

## CLI

~~~
cx analyze <file|-> [--domain auto|bytes|text|source|image|expr|series|graph]
                     [--profile] [--no-profile] [--json] [--svg <path>]
cx ncd <a> <b> [--json]
cx --help
cx --version
~~~

Examples:

~~~bat
build\debug\cx.exe analyze README.md
build\debug\cx.exe analyze src\cli\main.cpp --json > report.json
build\debug\cx.exe analyze data.pgm --svg out\image.svg
build\debug\cx.exe analyze formula.txt --domain expr --json
build\debug\cx.exe analyze samples.csv --domain series --json
build\debug\cx.exe analyze edges.txt --domain graph --json
build\debug\cx.exe ncd a.bin b.bin --json
~~~

The single dash reads standard input. The CLI caps input at 16 MiB. Exit
codes are 0 for success, 1 for an analysis or I/O error, and 2 for a usage
error.

## What is computed

### Bounds

For inputs at or below 1 MiB, each report contains seven byte-stream bounds:

| Model | Model cost | Payload |
| --- | --- | --- |
| stored | 13-byte header | original bytes |
| order-4 | 13-byte header | adaptive hashed bitwise order-4 arithmetic coding |
| lzss | 13-byte header | LZSS tokens: 4 KiB window, 12-bit distance, 12-bit length |
| lz78 | 13-byte header | trie phrases with Elias-gamma dictionary indices |
| lz76 | 13-byte header | LZ76 phrases: Elias-gamma match length, fixed-width source position, literal |
| ppm-4 | 13-byte header | PPM-C byte contexts with escape coding, order 4 |
| mix | 13-byte header | bitwise mixture of order 0, 1, 2, 3, 4, 6, and 8 experts |

LZ76, PPM-C, and the context mixture are capped at 1 MiB because their
adaptive state grows with the input. Above that cap those three bounds are
skipped and a warning is reported; the remaining four bounds are still
computed.

The header records the format, model, configuration, and original size, so
each stream is self-describing and independently decodable. Adaptive-model
state is implicit; those bounds are marked implicit_model: true in JSON.
best_model is the model with the smallest total bound for this input, not a
claim that it is optimal.

The order-k model accepts orders 0 through 8. The default analysis uses
order 4. A direct cx::bits call can request another order as
ModelSpec{ModelId::order_k, k}. PPM accepts orders 0 through 6 and is selected
with ModelSpec{ModelId::ppm, k}. The context mixture has no order parameter.

### Measures

The report includes when applicable:

- byte_entropy, conditional_entropy_1, conditional_entropy_2;
- best_bits_per_symbol;
- logical_depth_proxy (decoder operations per original symbol for the best
  bound; model-relative, not wall-clock time);
- effective_complexity_proxy plus two_part_profile_scale, _blocks,
  _data_bits, and _total_bits (a profile-based MDL segmentation proxy, not a
  formal sophistication value);
- lz78_phrases and lz76_phrases (the latter below 1 MiB);
- text: character/line/word counts, vocabulary size, word entropy;
- source: token count, vocabulary, token entropy, comment ratio, identifier
  and keyword shares, bracket/indentation nesting, string bytes;
- expression: AST node count, depth, operators, calls, variables, tokens;
- image: dimensions, channels, luminance entropy, left-predictor residual
  entropy, edge density;
- time-series: count, min/max/mean/stddev/range, lag-1 autocorrelation,
  least-squares trend, mean absolute difference, zero-crossing rate;
- graph: node/edge/duplicate/self-loop counts, components, density, average
  and maximum degree, degree entropy.

Every measure has unit, evidence (upper_bound, estimate, proxy, or
metadata), and model fields. See [docs/metrics.md](docs/metrics.md) for
definitions.

### Multi-scale profile

The profile computes the mean within-block byte entropy at powers of two,
divided by block size to express the result in bits per original symbol.
Blocks do not overlap. A point is marked reliable when it contains at least
32 blocks. To keep work bounded, the profile starts at the first power of two
that keeps the block count at or below 65,536. This can skip the smallest
scales for large inputs, and a warning says so.

### NCD

cx::ncd uses the fixed lzss model by default:

~~~
NCD(a, b) = (C(ab) - min(C(a), C(b))) / max(C(a), C(b))
~~~

All three code lengths include their self-describing headers. The result is
clamped to [0, 1]. If exactly one input is empty, cx returns 1.0 by
convention; if both are empty it returns 0.0. Short inputs are dominated by
header cost, so NCD is most meaningful above a few hundred bytes.

NCD of an input with itself is not guaranteed to approach zero. A fixed-window
codec must still encode the second copy, so a long, highly compressible input
can produce a large self-NCD. Treat NCD as a model-relative comparison
statistic, not as a mathematical distance.

## Domains

Domain selection is automatic unless --domain is given:

- binary PGM/PPM or BMP magic selects image;
- known source extensions select source;
- valid, NUL-free UTF-8 selects text;
- otherwise bytes.

Time-series and graph domains are never auto-detected; select them with
--domain series or --domain graph. Their formats are intentionally simple.
The series adapter reads whitespace/comma/semicolon-separated numbers in input
order. The graph adapter reads one undirected edge u v per non-comment line,
with labels separated by whitespace or a comma; a line whose first
non-whitespace character is # is ignored.

The adapters add descriptive measures; the coding bounds remain bounds on
the original byte stream. This is stated in every non-byte report warning.
Domain measures are not substituted for raw-byte code lengths.

Image support is intentionally narrow: binary P5/PGM, binary P6/PPM with
8-bit samples, and uncompressed 24/32-bit BMP. Colour images are reduced to
8-bit luminance for the reported measures; alpha is ignored.

The expression adapter parses a conventional arithmetic grammar with +, -,
*, /, %, unary signs, ^, calls, parentheses, and one optional top-level =.
It reports a parse-tree shape. It does not search rewrites or prove that an
expression is minimal.

## Determinism

The library and CLI use no timestamps, wall-clock measurements, randomized
sampling, or platform-dependent compiler intrinsics in their outputs. Model
choices are fixed by the input and options. Integer and floating-point output
is formatted with the classic locale.

## Limits and non-goals

- There is no universal complexity value, no total score, and no claim that a
  lower bit count means a more important or simpler object.
- The order-k model is a single adaptive hashed bit model. PPM-C and the
  context mixture are separate named model classes, not variants of order-k.
- LZSS/LZ78/LZ76 bounds are model bounds, not optimal grammar inference.
- LZ76, PPM-C, and the context mixture are capped at 1 MiB. The order-k
  hashed table has 1,048,576 entries and collisions are resolved by a
  deterministic tag check.
- Source metrics are lexical only: no AST, type analysis, data-flow analysis,
  or semantic equivalence.
- Image metrics are not perceptual and do not encode images with a dedicated
  image model. Series and graph metrics are descriptive; neither domain has a
  dedicated coding bound yet.
- The CLI limits inputs to 16 MiB by default; the library model layer enforces
  a 512 MiB decoded-output ceiling. Individual adaptive models have lower
  analysis caps, documented above.
- The profile is capped at 65,536 blocks per scale for practical runtime.
- Series input is capped at 1,000,000 values with |v| <= 1e100; graph input
  is capped at 2,000,000 node labels (at most 1,000,000 edges).
- BDM, CTM, source/expression domain coders, and a decomposition-based
  sophistication proxy are future work.

## Layout

~~~text
include/cx/cx.hpp        public API
src/core/bitio.hpp       bit and arithmetic coding primitives
src/core/report.cpp      bounds, measures, profile, JSON/text/SVG
src/core/adapters.*      text/source/expression/image/series/graph adapters
src/models/              model implementations
src/cli/main.cpp         command-line front end
tests/test_main.cpp      round-trip and behavioral tests
docs/metrics.md          definitions and epistemic notes
scripts/dev.cmd          Windows/MSVC build helper
cmake/cxConfig.cmake.in  installed package config
examples/consumer/        find_package(cx) consumer example
.github/workflows/ci.yml Windows MSVC and Linux GCC CI
LICENSE, CHANGELOG.md    license and release history
CITATION.cff             citation metadata
CONTRIBUTING.md          contribution requirements
SECURITY.md              vulnerability reporting
~~~

## Research use

For the claim boundary, a reproducible workflow, and a reporting checklist for
papers and benchmarks, see [docs/research.md](docs/research.md). In short: state
the model class and order for every number, keep the input hash and the full
JSON, never present a proxy as a formal measure, and never aggregate bounds from
different model classes into one score.

## Citing

Citation metadata is in [CITATION.cff](CITATION.cff). For a citable archive,
tag a release (`v0.1.0`) and archive it with a DOI service such as Zenodo, then
add the DOI to `CITATION.cff`.

## Repository layout

| File | Purpose |
| --- | --- |
| `LICENSE` | MIT license |
| `CONTRIBUTING.md` | Build, test, and scientific requirements for changes |
| `SECURITY.md` | How to report parsing or resource-exhaustion issues |
| `CHANGELOG.md` | Release history |
| `CITATION.cff` | Citation metadata |
| `docs/research.md` | Research use, claim boundary, reproducibility |
| `docs/metrics.md` | Metric definitions and epistemic notes |

## Validation

The test suite currently performs 8,882 checks, including:

- arithmetic-coder and bit-I/O round trips;
- all model round trips and malformed-stream rejection;
- exhaustive LZ76 phrase-count comparison against a naive parser for every
  binary string of length 0 through 12;
- PPM and context-mixture round trips, including their 1 MiB safety caps;
- periodic, random, Thue-Morse, and a 256-digit pi fixture analysis check;
- NCD ordering and empty-input conventions;
- adapter metrics for text, source, expression, PGM, BMP, numeric series,
  graphs, and domain errors;
- JSON, text, and SVG smoke checks.

Run:

~~~bat
scripts\dev.cmd test
build\release\cx_tests.exe
~~~

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) for the build/test workflow and the
scientific requirements for new measures. In particular, do not add an
aggregate score or an unqualified performance claim.

## Security

See [SECURITY.md](SECURITY.md) for private vulnerability reporting. cx is not a
sandbox; treat untrusted input as untrusted even though the parsers and model
streams have explicit limits.

## License

MIT. See [LICENSE](LICENSE).

