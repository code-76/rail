# Rail Philosophy

Rail is built around explicitness, control, and compiler behavior that stays close to what the source actually says.

## Core ideas

### Explicit over implicit

Important behavior should be visible in the source code and in the toolchain surface.

That includes:

- file and module identity
- imports
- build flags
- linking behavior
- performance-sensitive code structure

### Low-level control without unnecessary ceremony

Rail is meant for systems-oriented work where layout, calls, memory behavior, and generated code matter.

### Tooling should match the implementation

Repository documentation, CLI help, sample programs, and LSP behavior should all describe the same reality.

If the compiler still uses `.rr`, repository information should say `.rr`.

### Predictability matters

Users should be able to understand what a command, flag, source file, or build path means without navigating layers of hidden behavior.

### Performance work must stay honest

Performance claims should be grounded in measurable behavior, not only in intent.

That means the repository favors:

- direct compiler options
- transparent build modes
- explicit native-linking controls
- repository layouts that make subsystem boundaries obvious

## Repository-level implication

The project should keep the information files accurate, current, and close to the actual source tree so contributors do not have to guess which document reflects the real compiler state.
