# Rail Repository Architecture

This repository is organized as a direct compiler-and-tooling codebase with clear subsystem boundaries.

## High-level layout

### `src/frontend/`

Frontend code for source loading, lexing, parsing, parser helpers, and import graph support.

Key responsibilities include:

- reading source files
- resolving module files
- tokenizing and parsing Rail syntax
- building the internal syntax tree
- preserving source positions for diagnostics and tooling

### `src/sema/`

Semantic analysis and import-resolution logic.

This layer is responsible for validating language structure after parsing, including symbol and expression analysis, statement analysis, collection rules, and import resolution.

### `src/codegen/`

LLVM-backed code generation, lowering, link preparation, runtime helpers, and optimization entry points.

This is the backend responsible for turning analyzed Rail programs into native artifacts.

### `src/lsp/`

Language server implementation.

This subsystem contains:

- protocol handling
- document storage
- compiler bridging
- path utilities
- workspace indexing
- analysis integration

### `src/jsonrpc/`

JSON-RPC support used by the language server.

### `src/cli/`

Command-line interface implementation for `railc`.

### `src/core/`

Diagnostics, source locations, formatting helpers, progress, and foundational compiler infrastructure shared across subsystems.

## Header layout

The `include/rail/` tree mirrors the major repository subsystems:

- `include/rail/frontend/`
- `include/rail/sema/`
- `include/rail/codegen/`
- `include/rail/lsp/`
- `include/rail/jsonrpc/`
- `include/rail/cli/`
- `include/rail/core/`
- `include/rail/ast/`

This makes it easy to locate the public declarations for each implementation area.

## File-extension reality

The current compiler source tree still resolves and advertises **`.rr`** source files.

That behavior is visible in the CLI help, source loader, workspace indexer, and LSP defaults included in this repository. Root documentation should therefore describe `.rr` unless the compiler code itself changes.

## LSP relationship to the compiler

The language server lives in the same repository and shares compiler-facing concepts such as source loading, analysis, path handling, and project indexing.

That co-location is intentional: editor feedback should track the actual compiler behavior instead of relying on a loosely synchronized external implementation.

## Repository documentation policy

Repository-level information lives in the root markdown files so it can be reviewed beside the build scripts and source tree without maintaining a separate duplicated docs hierarchy.
