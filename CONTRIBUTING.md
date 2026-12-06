# Contributing to cx

cx is research software. Contributions are welcome when they preserve its
central rule: every reported number must identify the named model that
produced it and state whether it is a coding bound, an estimate, or a proxy.

## Before a substantial change

Open an issue that describes the question, the proposed measure or model, and
the evidence that would distinguish a useful result from a misleading one.
Changes to the report schema, public API, or claim boundary should be discussed
before implementation.

## Build and test

Requirements are a C++20 compiler and CMake 3.24 or newer. There are no
third-party libraries.

On Windows:

~~~bat
scripts\dev.cmd all
~~~

With any toolchain:

~~~bat
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCX_WERROR=ON
cmake --build build
ctest --test-dir build --output-on-failure
~~~

A change is not ready until the tests pass in a warnings-as-errors build.
Integration changes should also be checked through `examples/consumer`.

## Scientific requirements

Every new model, measure, or adapter must include:

- a stable `id`, `family`, `unit`, `evidence`, and `model` in the report;
- a definition and interpretation in `docs/metrics.md`;
- a deterministic test with a stated expected result or invariant;
- an explicit statement of what the number does not mean.

Do not add a single aggregate "complexity score". Do not compare coding
bounds across unrelated model classes as if they were the same measuring
instrument. If a new proxy is heuristic, name it as a proxy and document its
arbitrary constants.

Claims about compression performance require a reproducible corpus, a pinned
commit, the exact command line, and a comparison against a named reference
compressor. A table produced without those is not acceptable evidence.

## Code requirements

- C++20, standard library only unless a dependency is explicitly accepted.
- Keep the library free of timestamps, randomness, and platform-dependent
  output.
- Preserve the self-describing stream format and independent decoder checks.
- Respect the documented input and model caps.
- New parsers need bounds checks, malformed-input tests, and a clear failure
  mode.
- Keep public headers in `include/cx/` and implementation details out of the
  installed API.

## Pull request checklist

- [ ] The change has a focused purpose and an issue or motivation.
- [ ] Debug and release tests pass with warnings treated as errors.
- [ ] New behavior is covered by deterministic tests.
- [ ] User-visible measures and limits are documented.
- [ ] JSON, text, and SVG output remain schema-compatible or the schema
  version is deliberately changed.
- [ ] No generated build output, benchmark artifacts, or untrusted third-party
  data are committed.

## License

By contributing, you agree that your contribution is licensed under the MIT
License in `LICENSE`.
