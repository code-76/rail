# Rail FAQ

## What file extension does Rail use in this repository?

The current compiler and tooling in this repository use **`.rr`** source files.

That matches:

- the CLI help examples
- the source loader behavior
- the LSP untitled-file default
- the workspace indexer
- the sample programs in `samples/`

## Which binaries are included here?

The repository contains two main tools:

- `railc` — the compiler
- `rail-lsp` — the language server

## How do I invoke the compiler?

The current CLI exposes these entry forms:

```text
railc <main.rr> [options]
railc build <main.rr> [options]
railc run <main.rr> [options]
```

## Which build profiles exist?

The compiler help lists two build profiles:

- `debug`
- `release`

## Which optimization levels exist?

The current help text lists:

- `-O0`
- `-O1`
- `-O2`
- `-O3`
- `-Ox`

Additional codegen/build flags include `-fno`, `-fstrip`, and `--target-cpu=<name|n|half|all>`.

## How does module discovery work?

From the current CLI notes:

- core implicit modules resolve from `~/.rail/core`
- explicit library imports can come from `~/.rail/lib`
- project-root discovery can be controlled with `--root` and `--no-root`

## Can I disable implicit modules?

Yes. The compiler exposes `--no-implicit`.

## How do warnings work?

The repository help text describes gated warnings through:

- `#[warning("name", "message")]`
- `-W<name>`
- `-Werror`

## How do native libraries get linked?

The current CLI supports several native-linking inputs:

- `-l<name>`
- `-ld<path>`
- `-cl <file>`
- `-d`
- `-sl`

It also accepts native objects and libraries as build inputs.

## Where is the language server installed?

The helper script installs it to:

```text
~/.rail/lsp/rail-lsp
```

## Where did the old `docs/` directory go?

Repository information is now kept in the root markdown files so the top-level documentation stays easier to audit and keep synchronized with the actual compiler behavior.

## Where should I start reading?

A good order is:

1. `README.md`
2. `FAQ.md`
3. `ARCHITECTURE.md`
4. `CONTRIBUTING.md`
5. `ROADMAP.md`
