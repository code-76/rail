# Contributing to Rail

Thanks for contributing.

Rail is a systems-language compiler repository with an integrated language server and LLVM-based backend. Good contributions are usually narrow, reviewable, and easy to validate.

## Before you change code

Start by making sure the repository builds locally.

```bash
make all
```

## Good contribution targets

- frontend correctness
- semantic analysis correctness
- code generation quality
- diagnostics and error reporting
- language-server stability and navigation
- build and packaging improvements
- repository maintenance and documentation accuracy

## Contribution guidelines

- keep changes focused
- avoid unrelated cleanup in the same patch
- preserve explicit behavior
- prefer direct, reviewable implementations
- document user-visible behavior changes
- keep repository information synchronized with actual compiler behavior

## When editing documentation

Repository information should describe what the current tree actually does.

Examples:

- if the compiler accepts `.rr`, documentation should say `.rr`
- if a CLI flag appears in `railc --help`, document it exactly
- do not describe planned behavior as if it is already implemented

## When editing compiler code

A strong patch usually includes at least one of these:

- a concrete bug fix
- a diagnostic improvement
- a behavior-preserving cleanup that improves maintainability
- a measurable tooling or codegen improvement

## Pull request guidance

A good pull request description usually includes:

- what changed
- why it changed
- what behavior is affected
- how it was validated

## Style expectations

- follow the current repository structure
- prefer subsystem-local changes over broad rewrites
- keep naming clear and specific
- avoid mixing refactors with feature additions unless that split is impossible

## Reporting issues

When possible, include:

- the exact command you ran
- the input source file or a reduced reproduction
- the expected behavior
- the actual behavior
- relevant diagnostics or stack traces
