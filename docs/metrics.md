# Metrics and interpretation

## The claim being made

For each candidate model M, cx constructs a self-delimiting stream

~~~
header(M) || payload(x | M)
~~~

and reports

~~~
model_bits = 8 * len(header)
data_bits  = 8 * len(payload)
total_bits = model_bits + data_bits
~~~

total_bits is an upper bound on the length of one description of x inside the
model class, because the decoder is fixed. It is not an approximation to
Kolmogorov complexity: an uncomputable minimization over all programs is not
being performed.

Different objects and different models therefore produce different numbers.
That is the intended result. The report gives several complementary facts
instead of hiding them in a single scalar.

## Bound fields

| Field | Meaning |
| --- | --- |
| model | Human-readable model name, for example order-4 or lzss |
| model_bits | Bits in the self-describing stream header |
| data_bits | Bits needed for the encoded payload |
| total_bits | model_bits + data_bits |
| decode_steps | Deterministic decoder-operation count for this stream |
| implicit_model | True when adaptive or algorithmic model state is implied by the decoder rather than transmitted in the header |

implicit_model does not mean that the model cost is free. The decoder code and
its initialization are part of the named model class, which is the unit of
comparison. It does mean that changing this model class is not accounted for
inside the stream.

## Models

### stored

The header plus the original bytes. This is always available and is useful as
a sanity floor on incompressibility.

### order-k

A bitwise adaptive arithmetic model with an order-k byte context. The hashed
table has 1,048,576 entries; each entry carries a tag so collisions do not
silently merge unrelated contexts. Counts are capped at 4096 and rescaled, and
the default analysis uses order 4. Orders 0 through 8 are accepted. The model
is implicit: no frequency table is transmitted.

This is not PPM. It has no escape mechanism, exclusion, or blending. PPM-C and
the context mixture are separate model classes below.

### LZSS

A literal/match LZ parser with a 4 KiB window, 12-bit distances, 12-bit
lengths, and a maximum match of 4098 bytes. Literal/match flags are grouped in
eights. The chosen match must be at least four bytes to beat the token cost.
The parser uses hash chains and a chain cap; it is a valid compressor, not an
optimal parse.

### LZ78

A trie parser with Elias-gamma dictionary indices and a 9-bit symbol field.
Symbol 256 terminates the stream. The reported phrase count excludes that
end marker.

### LZ76

LZ76 is both a **measure** and a **coding bound**. At each position, cx finds
the longest prefix of the remaining text that occurs in the already processed
text. A phrase is that match followed by one literal; if the match reaches the
end of the input, the last byte is kept as the literal. The parser is an exact
incremental suffix automaton. The bound writes:

- Elias-gamma(match + 1);
- a fixed-width source position, using bit_width(position - 1) bits;
- an 8-bit literal.

The decoder copies the source bytes and appends the literal. The phrase count
is exact for inputs up to 1 MiB. Above 1 MiB both the count and the bound are
skipped with a warning.

The test suite compares the phrase parser against a naive exhaustive parser for
every binary string of length 0 through 12, and round-trips the bound on
periodic, random, and Thue-Morse samples.

### PPM-C

PPM-C is a byte-oriented prediction by partial matching model with orders 0
through 6. Contexts are keyed by the exact preceding byte sequence (packed in a
64-bit key, with the order included in the key). A context's escape frequency
is its number of distinct symbols, the standard method-C choice. There is no
exclusion: after an escape, the next lower context may encode any symbol.

All contexts from order 0 through the current highest order are updated after
each symbol. Counts are rescaled when a context total exceeds 8,192. If every
context escapes, the symbol is coded uniformly in 8 bits. The stream header
stores the maximum order. PPM-C is capped at 1 MiB because its context map and
count nodes grow with the number of distinct contexts.

### Context mixture

The mix model codes one bit at a time. Seven binary experts use the previous
0, 1, 2, 3, 4, 6, and 8 bits as contexts. Each expert's probability is a
Laplace-smoothed count. The experts are combined by an integer fixed-point
linear mixture whose weights adapt after every bit. The final probability is
clamped to [1, 4095] and coded with the arithmetic coder at total 4096.

This is an adaptive context mixture, not a PAQ-class compressor: there is no
match model, neural mixer, or secondary symbol estimation. It is capped at
1 MiB.

## Entropy measures

All entropy values are plug-in maximum-likelihood estimates from the observed
counts. No bias correction, smoothing, or confidence interval is applied.

### byte_entropy

The order-0 empirical entropy of the byte histogram, in bits per byte.

### conditional_entropy_1

The empirical conditional entropy of the current byte given the previous byte:

~~~
H(X_t | X_{t-1})
~~~

computed as the joint entropy of adjacent pairs minus the marginal entropy of
the first byte of each pair. This is a descriptive estimate, not a coding
bound.

### conditional_entropy_2

The analogous estimate conditioned on the two preceding bytes. It becomes
unreliable quickly on small samples because most contexts occur once.

### best_bits_per_symbol

total_bits of the best bound divided by the number of original bytes. It is an
upper-bound rate, not an entropy estimate.

### logical_depth_proxy

decode_steps of the best bound divided by the number of original symbols.
Decoder steps are counted differently by different models (for example,
order-k counts decoded bits while LZSS counts emitted bytes and matches).
Consequently this number is only comparable within one model class. It is a
deterministic work proxy, not wall-clock time and not a physical depth.

## Multi-scale block profile

For each power-of-two block size s, cx partitions the input into non-
overlapping blocks of s bytes, with a final shorter block when n is not a
multiple of s, and computes the empirical byte entropy of each block. The
reported value is

~~~
sum_block_entropy / n
~~~

in bits per original byte. When all blocks have length s this equals
mean_block_entropy / s. At s = 1 every block contains one symbol, so its
entropy is zero; that point means only that there is no within-symbol
uncertainty at that resolution. The profile is a shape description, not a
causal or fractal claim.

A point is marked reliable only when it has at least 32 blocks. The profile
starts at the first power of two that keeps the block count at or below
65,536. The report warns when this skips fine scales.

### effective_complexity_proxy and the two-part profile

Among reliable profile points with at least 32 blocks, cx selects the scale
that minimizes

~~~
16 * blocks + bits_per_symbol * size_bytes
~~~

The first term is a deliberately crude stand-in for the cost of selecting and
describing one distribution per block; it is not a transmitted model and not a
rigorous stochastic-complexity model cost. The second term is the sum of the
plug-in block entropies. The selected model term is reported as
effective_complexity_proxy (bits), the data term as
two_part_profile_data_bits, and their sum as two_part_profile_total_bits. The
selected scale and block count are reported as metadata.

This is an **MDL-shaped segmentation proxy**, not a formal sophistication
measure. It can be driven by the profile's block cap, and plug-in entropy
underestimates the cost of small samples. Use it to compare profiles of similar
inputs, not as an absolute effective complexity.

## NCD

For fixed compressor C:

~~~
NCD(a, b) = (C(ab) - min(C(a), C(b))) / max(C(a), C(b))
~~~

cx includes the self-describing stream headers in all three sizes. The
default compressor is LZSS. Values are clamped to [0, 1]. The empty-input
conventions are:

- both empty: 0.0;
- exactly one empty: 1.0.

NCD is not a metric in the mathematical sense, and a value near one does not
prove independence. Header overhead dominates very short inputs; use NCD on
inputs of at least a few hundred bytes when possible. Self-NCD need not be
zero: a fixed-window codec still pays to encode a second copy, and a long,
highly compressible input can therefore have a large self-NCD.

## Domain measures

### Text

Input is decoded as strict UTF-8 for character counting. If it is not valid
UTF-8, a warning is emitted and byte-contiguous word runs are still measured.
Lines count newline characters plus a final partial line. Words are maximal
runs of ASCII letters/digits/underscore or non-ASCII bytes. Word entropy is
the plug-in entropy of the exact word spellings; no stemming or case folding
is applied.

### Source

The lexer recognizes C-like comments and strings, or Python comments and
strings when the filename ends in .py or .pyw. It emits identifiers, numbers,
string tokens, and punctuation, skipping whitespace and comments. Reported
values are lexical only:

- token and vocabulary counts;
- token entropy;
- comment-byte fraction;
- identifier share of tokens;
- keyword share of identifiers;
- maximum bracket depth (C-like) or indentation level (Python);
- string-literal bytes.

There is no AST, macro expansion, name resolution, type checking, or semantic
equivalence test.

### Expression

The parser accepts one optional top-level equality and a conventional
arithmetic grammar. It reports AST node count, AST depth, binary/unary
operator count, call count, distinct variable names, and lexer-token count.
Calls are represented as nodes and their argument expressions contribute to
depth. Numeric literals are validated for digits and exponents.

No rewrite search, algebraic simplification, or shortest-form proof is
performed.

### Image

Supported inputs are binary P5 PGM, binary P6 PPM with max value at most 255,
and uncompressed 24/32-bit BMP. The adapter reduces RGB to 8-bit luminance
with the integer weights 299/587/114. It reports:

- width, height, channels, pixel count, and source maximum value;
- luminance entropy in bits per pixel;
- entropy of the left-predictor residual (modulo 256);
- edge density: fraction of horizontal/vertical neighbour comparisons whose
  absolute luminance difference exceeds 16.

Alpha is ignored. These measures are not perceptual and are not a substitute
for an image codec.

### Time series

The time-series adapter is selected explicitly with --domain series (or
time-series/timeseries). Input is text containing finite decimal numbers
separated by whitespace, commas, or semicolons. Each token is parsed with
std::from_chars; a leading plus sign is accepted. Thousands separators,
brackets, timestamps, and non-numeric labels are not supported. At most
1,000,000 values are read, and values must satisfy |v| <= 1e100.

For n >= 1 values it reports count, minimum, maximum, mean, population
standard deviation, and range. For n >= 2 it also reports:

- lag-1 autocorrelation: Pearson correlation between consecutive values;
  a constant series is defined to have autocorrelation 1;
- trend slope: ordinary least-squares slope per sample index;
- mean absolute consecutive difference;
- zero-crossing rate, counting a change between negative and non-negative
  values.

These are descriptive statistics. They do not fit an ARIMA/state-space model,
detect a generating process, or provide a coding bound for the series. The
report's byte-stream bounds still describe the original text file.

### Graph

The graph adapter is selected explicitly with --domain graph (or edges).
Every non-empty line is one undirected edge with exactly two node labels,
separated by whitespace and/or a comma. A line whose first non-whitespace
character is # is a comment. Node labels may not contain whitespace or commas.
At most 2,000,000 labels (therefore at most 1,000,000 edges) are accepted.

The adapter reports:

- node count (endpoints only), raw edge count, unique undirected edge count,
  duplicate count, and unique self-loop count;
- connected components over unique edges;
- simple density: unique non-loop edges divided by n*(n-1)/2, clamped to
  [0, 1] and defined as 0 for n < 2;
- average and maximum degree; a unique self-loop contributes two to its
  node's degree;
- plug-in entropy of the degree distribution, in bits per node.

Duplicate edges do not add weight. There is no directed, weighted, bipartite,
or temporal graph model, no graph grammar, and no graph coding bound. The
byte-stream bounds still describe the original edge-list text.

## Evidence labels

| Label | Meaning |
| --- | --- |
| upper_bound | A real self-delimiting code length under the named model |
| estimate | A descriptive statistic with sampling/model caveats |
| proxy | A deliberately indirect stand-in, such as decoder work |
| metadata | A parsed header or format property |

The report-level field upper_bound is true because every reported coding
bound is a valid self-delimiting stream length. It does not make the estimates
exact, and it does not assert optimality.

## Determinism and reproducibility

No timestamps, elapsed-time values, random seeds, locale-dependent number
formatting, or compiler intrinsics enter the report. The context-mixture
weights and probabilities are integer fixed-point values, and PPM context
coding does not depend on hash-table iteration order. The same input and
options produce the same byte-level report on a conforming implementation.
Floating-point derived values are formatted to ten significant digits in JSON
and are descriptive, not bit-exact mathematical constants.

## Safety limits

| Limit | Value |
| --- | --- |
| Default CLI/library analysis input | 16 MiB |
| Model decoder hard ceiling | 512 MiB |
| Order-k maximum order | 8 |
| LZSS window | 4096 bytes |
| LZSS maximum match | 4098 bytes |
| LZ76 bound and measure input | 1 MiB |
| PPM-C input | 1 MiB |
| PPM-C maximum order | 6 |
| Context-mixture input | 1 MiB |
| Context-mixture expert orders | 0, 1, 2, 3, 4, 6, 8 |
| Profile blocks per scale | 65536 |
| Image pixels | 100 megapixels |
| Time-series values | 1,000,000 |
| Time-series magnitude | 1e100 |
| Graph node labels | 2,000,000 |
