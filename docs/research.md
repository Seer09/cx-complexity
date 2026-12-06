# Research use and reproducibility

cx is an instrument for producing **model-relative descriptions** of data. It
is not a theory of complexity, a universal compressor ranking, or a substitute
for a formal definition of Kolmogorov complexity.

This page states the claim boundary and gives a reproducible workflow for
using cx in a paper, thesis, or benchmark. Detailed definitions of every
measure are in [`metrics.md`](metrics.md).

## The claim boundary

For a named model `M`, cx constructs a self-delimiting stream

~~~text
header(M) || payload(x | M)
~~~

and reports `model_bits = 8 * len(header)` and
`data_bits = 8 * len(payload)`. Their sum is the code length of one
description of `x` inside that model class:

~~~text
C(x) <= L(M) + L(x | M)
~~~

The decoder is fixed. The reported number is therefore an upper bound for the
chosen model class, not an uncomputable minimization over all programs.
`implicit_model` means that adaptive or algorithmic state is implied by the
decoder rather than transmitted in the header; it does not mean the decoder
or its initialization is free. The named model class is the unit of
comparison.

Descriptive measures such as entropy, phrase counts, NCD, block profiles, and
the logical-depth and effective-complexity proxies are not coding bounds
unless their report entry says so. Read the `evidence` and `model` fields.

## What the current version supports

- Reproducible code lengths under `stored`, adaptive order-k, LZSS, LZ78,
  LZ76, PPM-C, and an adaptive context mixture.
- Within-model comparisons of the same input or corpus.
- A fixed-reference normalized compression distance (NCD).
- Descriptive byte/conditional entropy, LZ phrase counts, and multi-scale
  block-entropy profiles.
- Descriptive domain adapters for text, source, PGM/PPM/BMP luminance images,
  arithmetic expressions, numeric series, and undirected graphs.
- Deterministic JSON suitable for tables, figures, and archival.

## What it does not support

- An absolute Kolmogorov complexity, a universal complexity ranking, or a
  single aggregate score.
- A claim that one model class is a better model of the data merely because
  its bit count is smaller.
- Semantic understanding of source code, images, equations, or graphs. Those
  adapters are descriptive and mostly lexical or structural.
- A causal, aesthetic, or importance judgment from a lower bit count.
- Formal sophistication, Bennett logical depth, BDM, or CTM. The measures
  named `logical_depth_proxy` and `effective_complexity_proxy` are explicitly
  proxies with documented arbitrary choices.
- Statistical confidence intervals. The outputs are deterministic functions
  of the input and options; uncertainty must come from the sampling design of
  the corpus, not from repeated runs of cx.

## Reproducible workflow

### 1. Pin the software

Record the commit hash, release tag, compiler, operating system, build type,
and `CX_WERROR` setting. The report schema is `cx.report.v1`; the software
version is in `include/cx/cx.hpp`.

### 2. Build from a clean checkout

~~~bat
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCX_WERROR=ON
cmake --build build
ctest --test-dir build --output-on-failure
~~~

For an external consumer, install and build the example:

~~~bat
cmake --install build --prefix build/install
cmake -S examples/consumer -B build/consumer -DCMAKE_PREFIX_PATH=build/install
cmake --build build/consumer
~~~

### 3. Record the input

Keep the exact input file, its byte size, and a SHA-256 digest. State whether
the file is bytes, UTF-8 text, source, an image in a supported container, and
so on. Do not silently change the domain between runs.

### 4. Analyze with explicit options

~~~bat
cx analyze input.dat --domain bytes --json > report.json
cx analyze input.pgm --domain image --json > image-report.json
cx ncd a.dat b.dat --json > ncd.json
~~~

The CLI defaults are part of the method. If you use `--no-profile`, a
non-default `--domain`, or a different model order, say so. The JSON report
contains all named bounds and measures; retain it rather than only a
transcribed table.

### 5. Preserve the provenance

Archive the input hashes, commands, environment, full JSON, and the figure or
table generator. A result that cannot be regenerated from those artifacts is
not reproducible.

## Reporting checklist

For each reported number, state:

- the model (`stored`, `order-k`, `lzss`, `lz78`, `lz76`, `ppm`, or `mix`);
- the order for `order-k` or `ppm`;
- the domain and any adapter-specific option;
- whether the value is a coding bound, a descriptive statistic, or a proxy;
- the input size and SHA-256, and the report schema/commit.

For a table of bounds, report all named bounds or explain the selection rule.
`best_model` is a convenience field, not a universal winner. Include the
`stored` baseline when discussing compressibility, and report model and data
bits separately when the model overhead matters.

For NCD, report the compressor model and order, the reference object, and the
fact that headers are included. NCD is a pairwise description-length
comparison, not a metric in the mathematical sense and not proof of
independence.

For the profile proxy, use its full name, `effective_complexity_proxy`, and
report the selected scale, block count, model term, and data term. It is an
MDL-shaped segmentation proxy, not a formal effective complexity. Do not
present it as the total complexity of the object.

## Benchmarking guidance

A publishable comparison needs a corpus you have the right to redistribute (or
a documented retrieval procedure), fixed model and order choices, a pinned
commit, and a named reference compressor. Report per-file results and the
aggregation rule; do not hide variance behind one mean.

Comparisons across model classes are comparisons of different instruments.
If the scientific question is "which model better describes this corpus?",
state the model-selection criterion and its cost. If the question is
"how compressible is this file?", report the named baseline and do not
describe the result as universal complexity.

The repository does not bundle an external benchmark corpus. The deterministic
tests generate their own periodic, random, and Thue-Morse samples; those are
correctness fixtures, not a representative benchmark.

## Validation status

The current suite performs 8,882 checks on the tested MSVC and GCC builds,
including arithmetic-coder and model round trips, malformed-stream rejection,
cap behavior, exhaustive LZ76 comparison through length 12, NCD conventions,
adapter metrics, and deterministic periodic/random/Thue-Morse/pi samples.

It does not yet include fuzzing, sanitizer runs, coverage measurement, an
independent implementation of every codec, or a calibrated external corpus.
Those are validation gaps, not claims of correctness.

## Archiving and citation

Cite the metadata in [`CITATION.cff`](../CITATION.cff). For a stable research
identifier, archive a tagged release with a service such as Zenodo and add the
resulting DOI to `CITATION.cff` before citing it. The source repository alone
is not an archival identifier.

## Extension points

New work should preserve the report contract: a stable id, a family, a unit, an
evidence label, an associated model, and a documented interpretation. New
models should include an independent decoder check and a deterministic
round-trip test. New adapters should say whether their measurements are
descriptive or coding bounds.

See [`CONTRIBUTING.md`](../CONTRIBUTING.md) for the contribution requirements.
