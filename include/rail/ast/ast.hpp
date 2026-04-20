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
 *   Primary abstract syntax tree definitions shared by the parser, analyzer, code generator, and tooling.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

#include "rail/ast/imports.hpp"

/*
 * AST model guide:
 *   - Contains the canonical syntax tree structures shared across parsing, semantic analysis, code generation, and LSP tooling.
 *   - Layout choices in this file affect serialization, traversal, diagnostics, and feature integration across the entire compiler stack.
 *   - When extending the language, prefer adding expressive fields here before introducing ad-hoc side tables elsewhere.
 */

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <unordered_map>
#include <optional>

#include "rail/core/source_location.hpp"
#include "rail/core/types.hpp"

namespace rail::ast {

// Struct: Node
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
struct Node {
    core::SourceLocation location;
    virtual ~Node() = default;
};

// Struct: Expr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
struct Expr : Node {
    core::TypeRef inferredType {};
    virtual ~Expr() = default;
};

// Struct: Stmt
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
struct Stmt : Node {
    virtual ~Stmt() = default;
};

// Struct: Decl
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
struct Decl : Node {
    virtual ~Decl() = default;
};

// Struct: Annotation
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
struct Annotation {
    std::string name;
    std::string argument;
    std::string secondaryArgument;
    bool gated {false};
    core::SourceLocation location;

    [[nodiscard]] bool matches(const std::string &propertyName) const noexcept { return name == propertyName; }
    [[nodiscard]] bool matches(const std::string &propertyName, const std::string &propertyArgument) const noexcept { return name == propertyName && argument == propertyArgument; }
};

// Struct: Parameter
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
struct Parameter {
    std::string name;
    core::TypeRef type {};
    bool isVariadic {false};
    bool isCollectionLet {false};
    core::SourceLocation location;
};

// Struct: IntegerLiteralExpr
// Area: compiler infrastructure.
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
struct IntegerLiteralExpr final : Expr {
    std::uint64_t value {0};
    bool forceUnsigned {false};
};

// Struct: DoubleLiteralExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
struct DoubleLiteralExpr final : Expr {
    double value {0.0};
    bool isFloat {false};
};

// Struct: BoolLiteralExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
struct BoolLiteralExpr final : Expr {
    bool value {false};
};

// Struct: StringLiteralExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
struct StringLiteralExpr final : Expr {
    std::string value;
};

// Struct: InterpolatedStringExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
struct InterpolatedStringExpr final : Expr {
    std::vector<std::string> textSegments;
    std::vector<std::unique_ptr<Expr>> expressions;
};

// Struct: CharLiteralExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
struct CharLiteralExpr final : Expr {
    std::uint8_t value {0};
};

// Struct: NullLiteralExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
struct NullLiteralExpr final : Expr {
};

// Struct: CastExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
struct CastExpr final : Expr {
    core::TypeRef targetType {};
    std::unique_ptr<Expr> operand;
};

// Struct: ArrayLiteralExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
struct ArrayLiteralExpr final : Expr {
    std::vector<std::unique_ptr<Expr>> elements;
};

// Struct: MapEntryLiteralExpr
// Area: compiler infrastructure.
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
struct MapEntryLiteralExpr final : Expr {
    std::unique_ptr<Expr> key;
    std::unique_ptr<Expr> value;
};

// Struct: MapLiteralExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
struct MapLiteralExpr final : Expr {
    std::vector<std::unique_ptr<MapEntryLiteralExpr>> entries;
};

// Struct: VariableExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
struct VariableExpr final : Expr {
    std::string name;
};

// Struct: ParenExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
struct ParenExpr final : Expr {
    std::unique_ptr<Expr> operand;
    bool preferVariadicCount {false};
};

// Struct: UnaryExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
struct UnaryExpr final : Expr {
    char op {'\0'};
    std::unique_ptr<Expr> operand;
};

// Struct: BinaryExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
struct BinaryExpr final : Expr {
    std::string op;
    std::unique_ptr<Expr> left;
    std::unique_ptr<Expr> right;
};

// Struct: TernaryExpr
// Area: compiler infrastructure.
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
struct TernaryExpr final : Expr {
    std::unique_ptr<Expr> condition;
    std::unique_ptr<Expr> thenExpr;
    std::unique_ptr<Expr> elseExpr;
};

// Struct: IfExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
struct IfExpr final : Expr {
    std::unique_ptr<Expr> condition;
    std::unique_ptr<Expr> thenExpr;
    std::unique_ptr<Expr> elseExpr;
};

// Struct: CallExpr
// Area: compiler infrastructure.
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
struct CallExpr final : Expr {
    std::string callee;
    std::vector<core::TypeRef> templateArguments;
    std::vector<std::unique_ptr<Expr>> arguments;
};

// Struct: IndexExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
struct IndexExpr final : Expr {
    std::unique_ptr<Expr> object;
    std::unique_ptr<Expr> index;
};

// Struct: SizeExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
struct SizeExpr final : Expr {
    std::unique_ptr<Expr> object;
};

// Struct: ArrayPushExpr
// Area: compiler infrastructure.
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
struct ArrayPushExpr final : Expr {
    std::unique_ptr<Expr> array;
    std::unique_ptr<Expr> value;
    std::unique_ptr<Expr> index;
};

// Struct: ArrayInsertExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
struct ArrayInsertExpr final : Expr {
    std::unique_ptr<Expr> array;
    std::unique_ptr<Expr> index;
    std::unique_ptr<Expr> value;
};

// Struct: ArraySetExpr
// Area: compiler infrastructure.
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
struct ArraySetExpr final : Expr {
    std::unique_ptr<Expr> array;
    std::unique_ptr<Expr> index;
    std::unique_ptr<Expr> value;
};

// Struct: ArrayRemoveExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
struct ArrayRemoveExpr final : Expr {
    std::unique_ptr<Expr> array;
    std::unique_ptr<Expr> index;
};

// Struct: ArrayPopExpr
// Area: compiler infrastructure.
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
struct ArrayPopExpr final : Expr {
    std::unique_ptr<Expr> array;
};

// Struct: VariableDeclStmt
// Area: compiler infrastructure.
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
struct VariableDeclStmt final : Stmt {
    bool isMutable {false};
    bool hasExplicitType {false};
    std::string name;
    core::TypeRef type {};
    std::unique_ptr<Expr> initializer;
    std::vector<Annotation> annotations;
};

// Struct: DeclGroupStmt
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
struct DeclGroupStmt final : Stmt {
    std::vector<std::unique_ptr<Stmt>> statements;
};

// Struct: AssignmentStmt
// Area: compiler infrastructure.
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
struct AssignmentStmt final : Stmt {
    std::string name;
    std::unique_ptr<Expr> value;
};

// Struct: DerefAssignmentStmt
// Area: compiler infrastructure.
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
struct DerefAssignmentStmt final : Stmt {
    std::unique_ptr<Expr> pointer;
    std::unique_ptr<Expr> value;
};

// Struct: ReturnStmt
// Area: compiler infrastructure.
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
struct ReturnStmt final : Stmt {
    std::unique_ptr<Expr> value;
};

// Struct: ExprStmt
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
struct ExprStmt final : Stmt {
    std::unique_ptr<Expr> expr;
};

// Struct: BreakStmt
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
struct BreakStmt final : Stmt {
};

// Struct: ContinueStmt
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
struct ContinueStmt final : Stmt {
};

// Struct: BlockStmt
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
struct BlockStmt final : Stmt {
    std::vector<std::unique_ptr<Stmt>> statements;
};

// Struct: AsmOperand
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
struct AsmOperand {
    core::SourceLocation location;
    std::string targetName;
    std::unique_ptr<Expr> value;
    std::string constraint;
    core::TypeRef inferredType{};
};

// Struct: AsmStmt
// Area: compiler infrastructure.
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
struct AsmStmt final : Stmt {
    std::vector<std::string> lines;
    std::vector<AsmOperand> outputs;
    std::vector<AsmOperand> inputs;
    std::vector<std::string> clobbers;
    bool isVolatile{false};
};

// Struct: LocalFunctionDeclStmt
// Area: compiler infrastructure.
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
struct LocalFunctionDeclStmt final : Stmt {
    std::string name;
    std::vector<Annotation> annotations;
    std::vector<Parameter> parameters;
    core::TypeRef returnType {};
    std::unique_ptr<BlockStmt> body;
    std::string loweredName;
    std::vector<std::string> captures;
};

// Struct: LocalTypeDeclStmt
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
struct LocalTypeDeclStmt final : Stmt {
    std::unique_ptr<Decl> decl;
    std::string loweredName;
};

// Struct: IfStmt
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
struct IfStmt final : Stmt {
    std::unique_ptr<Expr> condition;
    std::unique_ptr<BlockStmt> thenBlock;
    std::unique_ptr<Stmt> elseBranch;
};

// Struct: WhileStmt
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
struct WhileStmt final : Stmt {
    std::unique_ptr<Expr> condition;
    std::unique_ptr<BlockStmt> body;
};

// Struct: DoWhileStmt
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
struct DoWhileStmt final : Stmt {
    std::unique_ptr<BlockStmt> body;
    std::unique_ptr<Expr> condition;
};

// Struct: ForStmt
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
struct ForStmt final : Stmt {
    std::unique_ptr<Stmt> initializer;
    std::unique_ptr<Expr> condition;
    std::unique_ptr<Stmt> increment;
    std::unique_ptr<BlockStmt> body;
};

// Struct: SwitchStmt
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
struct SwitchStmt final : Stmt {
    std::unique_ptr<Stmt> lowered;
};

// Struct: MatchStmt
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
struct MatchStmt final : Stmt {
    std::unique_ptr<Stmt> lowered;
};

// Struct: ExternDecl
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
struct ExternDecl final : Decl {
    std::string abi;
    std::string name;
    std::vector<core::TypeRef> templateArguments;
    std::vector<Parameter> parameters;
    bool isPrivate = false;
    core::TypeRef returnType {};
};

// Struct: FunctionDecl
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
struct FunctionDecl final : Decl {

    std::string name;
    std::vector<std::string> templateParameters;
    std::vector<Parameter> parameters;
    core::TypeRef returnType {};
    std::unique_ptr<BlockStmt> body;
    bool returnsSelf {false};
    bool isExport {false};
    bool isPrivate {false};
    std::vector<Annotation> annotations;
};

// Struct: GlobalVarDecl
// Area: compiler infrastructure.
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
struct GlobalVarDecl final : Decl {
    bool isMutable {false};
    bool isExport {false};
    bool isExtern {false};
    bool isPrivate {false};
    bool hasExplicitType {false};
    std::string abi;
    std::string name;
    core::TypeRef type {};
    std::unique_ptr<Expr> initializer;
    std::vector<Annotation> annotations;
};

// Struct: TypeAliasDecl
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
struct TypeAliasDecl final : Decl {
    std::string name;
    core::TypeRef targetType {};
    bool isPrivate {false};
};


// Struct: EnumItem
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
struct EnumItem {
    std::string name;
    std::int64_t value {0};
    core::SourceLocation location;
};

// Struct: EnumDecl
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
struct EnumDecl final : Decl {
    std::string name;
    std::vector<EnumItem> items;
    bool isPrivate {false};
};

// Struct: FieldDecl
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
struct FieldDecl {
    std::string name;
    core::TypeRef type {};
    bool isPrivate {false};
    bool isMutable {false};
    bool isExtern {false};
    std::string abi;
    const Expr* initializer {nullptr};
    core::SourceLocation location;
    std::vector<Annotation> annotations;
};

// Struct: MemberFunctionDecl
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
struct MemberFunctionDecl {
    std::string name;
    std::vector<Parameter> parameters;
    core::TypeRef returnType {};
    std::unique_ptr<BlockStmt> body;
    bool returnsSelf {false};
    bool isStatic {false};
    bool isPrivate {false};
    bool isExtern {false};
    std::string abi;
    core::SourceLocation location;
    std::vector<Annotation> annotations;
};

// Struct: TypeTemplateDecl
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
struct TypeTemplateDecl final : Decl {
    std::string name;
    std::vector<std::string> templateParameters;
    std::vector<FieldDecl> fields;
    std::vector<MemberFunctionDecl> methods;
    bool isPrivate {false};
    bool requiresInitializer {false};
    bool noInlineInitializer {false};
    std::vector<Annotation> annotations;
    std::string indexField;
};

// Struct: ClassDecl
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
struct ClassDecl final : Decl {
    std::string name;
    bool isPrivate {false};
    bool isStatic {false};
    bool isGroup {false};
    bool requiresInitializer {false};
    bool noInlineInitializer {false};
    std::vector<FieldDecl> fields;
    std::vector<MemberFunctionDecl> methods;
    std::vector<Annotation> annotations;
    std::string indexField;
};

// Struct: Program
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
struct Program final : Node {
    std::vector<std::unique_ptr<Decl>> declarations;
    ImportGraph imports;
};

// Struct: VariadicIndexExpr
// Area: compiler infrastructure.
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
struct VariadicIndexExpr : Expr {
    std::string name;
    std::unique_ptr<Expr> index;

    VariadicIndexExpr(std::string n, std::unique_ptr<Expr> i)
        : name(std::move(n)), index(std::move(i)) {}
};

// Struct: VariadicSizeExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
struct VariadicSizeExpr : Expr {
    std::string name;

    explicit VariadicSizeExpr(std::string n)
        : name(std::move(n)) {}
};

// Struct: VariadicForwardExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
struct VariadicForwardExpr : Expr {
    std::string name;

    explicit VariadicForwardExpr(std::string n)
        : name(std::move(n)) {}
};

// Struct: MemberExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
struct MemberExpr : Expr {
    std::unique_ptr<Expr> object;
    std::string member;
};

// Struct: MethodCallExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
struct MethodCallExpr : Expr {
    std::unique_ptr<Expr> object;
    std::string method;
    std::string resolvedOverloadKey;
    std::vector<std::unique_ptr<Expr>> arguments;
    bool returnsSelf {false};
};

// Struct: MemberAssignmentStmt
// Area: compiler infrastructure.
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
struct MemberAssignmentStmt : Stmt {
    std::unique_ptr<Expr> object;
    std::string member;
    std::unique_ptr<Expr> value;
};

// Struct: BuiltinDataExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
struct BuiltinDataExpr final : Expr {
    std::string name;
    std::vector<std::unique_ptr<Expr>> arguments;
    std::optional<core::TypeRef> typeArgument;
};

// Struct: ConstructorCallExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
struct ConstructorCallExpr final : Expr {
    core::TypeRef targetType {};
    std::string initializerMethod;
    std::vector<std::unique_ptr<Expr>> arguments;
};

// Struct: ObjectInitExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
struct ObjectInitExpr final : Expr {
    core::TypeRef targetType {};
    std::vector<std::string> fieldNames;
    std::vector<std::unique_ptr<Expr>> fieldValues;
};

// Struct: AggregateMemberInitExpr
// Area: compiler infrastructure.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
struct AggregateMemberInitExpr final : Expr {
    std::unique_ptr<Expr> object;
    std::string member;
    std::unique_ptr<Expr> value;
    core::TypeRef targetType {};
};


}
