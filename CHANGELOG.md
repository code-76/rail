## 1.1.0

- Added numeric literal separator sugar with `_` for integer and floating literals, so values such as `1_000`, `0xff_ff`, and `3.141_592f` normalize during parsing without changing runtime behavior.
- Reworked `-I<path>` handling so relative paths remain useful for Rail module discovery while absolute paths from external tooling are accepted as native include paths without hijacking the project root.
- Added a real help-page selector parser for `--help:page=<n>` and `-h:page=<n>`, with native-toolchain compatibility details moved to help page 2.
- Added category-based native flag parsing for external tool output such as `pkg-config`, including `-m...`, `-f...`, `-pthread`, `-Wl,...`, `-Xlinker`, `-D...`, `-U...`, and `-isystem`, without hardcoding individual flag strings.
- Wired generic `-m<feature>` / `-mno-<feature>` toggles into LLVM target features, and mapped `-march=`, `-mcpu=`, and `-mtune=` into target CPU selection.

# Changelog

## 1.1.0 Release

### Language and parser
- Fixed `main(argc, argv)` validation and lowering to use the permanent parameter-array form `argv[]: char*`, removing the obsolete `string[]` wording and old `char*[]` wording from diagnostics.
- Removed the last codegen visitor branch for the deleted interpolated-string AST node.
- Fixed local and global array declarations with brace initializers, including forms like `let arr[2]: char* = {"a", "b"};`.
- Fixed qualified module constant resolution in expression and array-extent contexts, so names like `blake3::BLAKE3_OUT_LEN` resolve correctly through visible module aliases.
- Fixed fixed-array extents in struct and group fields to accept integer constant expressions such as `BLAKE3_OUT_LEN / 4` and `(BLAKE3_MAX_DEPTH + 1) * BLAKE3_OUT_LEN`.
- Added runtime-sized local array extents for declarations such as `let out[n]: byte;` while preserving fixed extents when foldable at compile time.
- Added support for brace-initialized local arrays without regressing the normal declaration path.
- Removed legacy `$"..."` formatted string syntax entirely from the frontend, AST, semantic analysis, and code generation.
- Removed legacy `->let` parsing and diagnostics.
- Removed inline field initializers in `struct` declarations.
- Added immutable function parameters with `const`, following C++-style binding immutability semantics.

### Symbols, modules, and semantic analysis
- Fixed module-qualified constant lookup for variables, struct fields, trait references, and other qualified names.
- Improved constant folding inputs for array extents and declaration analysis.
- Hardened semantic analysis around removed legacy syntax so the compiler reports direct feature errors instead of migration text.

### Linking and artifacts
- Added archive mode `-ar` to build static libraries directly from object inputs.
- Improved static archive linking flow for `.a`, `.o`, and `.so` inputs.
- Added shared-library forcing via `-fl<name>` / `-fl <name>` with Rail shared library resolution.
- Removed legacy `-d` and `-sl` flag handling completely.

### Project structure and maintenance
- Flattened older `imports/` directories into their owning frontend and sema subsystems.
- Reworked driver entry flow so `main.cpp` stays minimal and delegates through the driver pipeline.
- Standardized project credits and copyright strings on `Code-76`.
- Updated compiler and LSP version strings to `1.1.0`.

### Project build
- Removed shared link from `libzstd`
- Structured external libraries at `./vendor/`

### Notes
- This release focuses on parser correctness, qualified symbol resolution, archive and external linking stability, and removal of legacy language surface that no longer belongs in modern Rail.

- Removed `-L=` link profile support entirely, including the old `gtk4` profile path.
- Added `-I<path>` and `-I <path>` as aliases for `--root=<path>`.
- Removed `-cl`; direct `.o`, `.a`, `.so`, `.dll`, and `.dylib` inputs remain the supported path.
- Clarified and preserved `-l<lib>` as native system-library linking through the platform linker.
