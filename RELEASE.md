# Release Snapshot

This repository currently presents itself through the compiler help output as:

```text
Rail Compiler (1.1.0 release)
```

## Included tools

- `railc`
- `rail-lsp`

## Current source-file convention

The current tree uses **`.rr`** source files.

That convention appears in:

- CLI usage examples
- sample programs
- source-loader logic
- workspace indexing
- LSP untitled-file defaults

## Current build surface

The compiler currently documents:

- `debug` and `release` profiles
- optimization levels `-O0` through `-Ox`
- flags such as `-fno`, `-fstrip`, and `--target-cpu=...`
- object, shared-library, and native-library linking controls
- project-root discovery flags
- gated warnings through `-W<name>` and `-Werror`

## Repository note

This snapshot is written to match the contents of the repository as provided, without assuming unreleased behavior changes.
