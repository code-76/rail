/*
 * Rail Programming Language
 * Copyright (c) Code-76
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at:
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * This file is part of the official Rail Programming Language rolling-release
 * distribution maintained under the rail-lang organization.
 * Repository: https://github.com/rail-lang/rail
 * Website: https://rail-lang.xyz
 */

/*
 * Overview:
 *   Source location primitives used throughout diagnostics and AST ownership.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

#include <cstddef>
#include <string>

namespace rail::core {

// Struct: SourceLocation
// Area: core diagnostics and shared runtime support.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
struct SourceLocation {
    std::string file;
    std::size_t line {1};
    std::size_t column {1};
};

}
