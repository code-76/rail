# Rail Programming Language

<p align="center">
  <img src="./assets/logo-comb-white.svg" width="220" alt="Rail Programming Language logo">
</p>

<p align="center">
  Native systems programming language tooling focused on explicit semantics, direct control, and an LLVM-based compiler pipeline.
</p>

**Repository:** `https://github.com/code-76/rail`  
**Compiler binary:** `railc`  
**Language server:** `rail-lsp`  
**Compiler help version string:** `1.1.0 release`

## Overview

This repository contains the Rail compiler, the Rail language server, supporting build scripts, samples, and repository-level project documentation.

The current compiler and tooling in this repository operate on **`.rr` source files**. That is the extension used by the CLI help, the source loader, the workspace index, and the sample programs shipped in this tree.

## What is in this repository

- `src/` - compiler, CLI, JSON-RPC, semantic analysis, LLVM codegen, and LSP implementation
- `include/` - headers for the same subsystems
- `samples/` - small `.rr` source examples
- `setup/` - LLVM bootstrap helper scripts
- root `*.md` files - repository information, contributor guidance, support, roadmap, architecture, and policy documents

## Toolchain snapshot

Based on the current repository contents, Rail exposes:

- compiler commands: `railc`, `railc build`, `railc run`
- build profiles: `debug`, `release`
- optimization modes: `-O0`, `-O1`, `-O2`, `-O3`, `-Ox`
- codegen-oriented flags such as `-fno`, `-fstrip`, and `--target-cpu=...`
- project-root module discovery via `--root` and `--no-root`
- optional implicit module injection control via `--no-implicit`
- warning gates through `-W<name>` and `-Werror`
- native linking controls through `-l`, `-ld`, `-cl`, `-d`, and `-sl`

## Quick start

Build the compiler and language server:

```bash
make
```

Show compiler help:

```bash
./build/railc --help
```

Run a sample program:

```bash
./build/railc run samples/hello_world.rr
```

## Minimal example

```rail
pub fn main(): int {
    println("Hello, Rail 1.1.0");
    return 0;
}
```

Save the file with a `.rr` extension, for example `hello.rr`, then build or run it with `railc`.

## Module and lookup behavior

The repository help text and tooling indicate the following lookup model:

- the current project root can be used for module discovery
- `~/.rail/core` is used for the compiler's core implicit modules
- `~/.rail/lib` remains available for explicit `use`-based modules
- native artifacts can be linked from the configured Rail library locations

Use `--root <path>` to set a project root explicitly and `--no-root` to disable automatic project-root module discovery.

## Included repository guides

- `FAQ.md` - common usage and repository questions
- `ARCHITECTURE.md` — compiler and LSP structure
- `CONTRIBUTING.md` — local development and contribution expectations
- `PHILOSOPHY.md` — project design principles
- `ROADMAP.md` — project direction and priorities
- `RELEASE.md` — repository/tooling release snapshot
- `CHANGELOG.md` — notable repository-level changes
- `SUPPORT.md` — where to go for help
- `SECURITY.md` — vulnerability reporting policy
- `CODE_OF_CONDUCT.md` — community expectations

## Notes

- This repository currently ships compiled artifacts in `build/` inside the provided archive.
- The information files in the root are written to match the current compiler behavior in this tree rather than a future file-extension migration.
- No assumptions are made here about unreleased syntax changes that are not reflected in the repository contents.

## License

Rail is distributed under the Apache License 2.0. See `LICENSE` for the full text.

Made by:

[rldev86](https://github.com/rldev86)
![pfp](https://github.com/rldev86.png?size=100)

[Code-76](https://github.com/code-76)
![pfp](https://github.com/code-76.png?size=100)