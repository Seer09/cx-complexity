# Security policy

cx parses files supplied by the user. Treat every input as untrusted unless
you have verified it.

## Supported versions

Security fixes are intended for the latest 0.1.x release. Pre-1.0 releases may
change the public API.

## Reporting a vulnerability

Once this repository is public, use the repository Security tab and choose
**Report a vulnerability** for a private report. If private reporting is not
enabled, open a minimal public issue asking for a private channel; do not
include exploit details, secrets, or sensitive input in that issue.

Include:

- the commit or version;
- operating system and compiler;
- the exact command line and a minimal reproducer;
- expected and observed behavior;
- whether the issue is a crash, hang, excessive allocation, incorrect result,
  or output-injection problem.

## Scope and model

cx does not execute input, make network requests, or intentionally write
outside the requested output path. It is not a sandbox. Parsing and analysis
can still consume CPU and memory up to the documented limits.

The relevant attack surface includes the arithmetic decoder, model stream
readers, text and expression parsers, image headers, numeric-series parsing,
graph parsing, and the CLI. The library rejects truncated and malformed model
streams, but the project does not yet claim a fuzzing or formal-verification
guarantee.

Do not attach a sensitive file to a public report. Reduce it to the smallest
input that reproduces the problem.
