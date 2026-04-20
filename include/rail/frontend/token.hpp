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
 *   Token kinds and lexical token structures produced by the Rail lexer.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * Token system guide:
 *   - Defines the lexical vocabulary that every later compiler stage depends on.
 *   - Keep token additions minimal, explicit, and stable because parser recovery and LSP diagnostics rely on these names.
 *   - Any token-level compatibility change should be mirrored in lexer diagnostics and documentation.
 */

#include <string>

#include "rail/core/source_location.hpp"

namespace rail::frontend {

enum class TokenKind {
    EndOfFile,

    Identifier,
    IntegerLiteral,
    FloatingLiteral,
    StringLiteral,
    InterpolatedStringLiteral,
    CharLiteral,

    KwExtern,
    KwFn,
    KwContinue,
    KwReturn,
    KwLet,
    KwConst,
    KwIf,
    KwElse,
    KwWhile,
    KwFor,
    KwIn,
    KwDo,
    KwVoid,
    KwBool,
    KwInt,
    KwShort,
    KwLong,
    KwUInt,
    KwDouble,
    KwFloat,
    KwChar,
    KwByte,
    KwString,
    KwTrue,
    KwFalse,
    KwPrivate,
    KwPub,
    KwClass,
    KwGroup,
    KwStatic,
    KwSelf,
    KwSwitch,
    KwCase,
    KwDefault,
    KwMatch,
    KwEnum,
    KwBreak,
    KwExport,
    KwNull,
    KwNamespace,
    KwModule,
    KwMod,
    KwType,
    KwStruct,

    At,
    Hash,
    LParen,
    RParen,
    LBrace,
    RBrace,
    LBracket,
    RBracket,
    Colon,
    Semicolon,
    Comma,
    Question,
    Dot,
    DotDot,
    Assign,
    EqualEqual,
    Bang,
    BangEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    Plus,
    PlusAssign,
    Minus,
    MinusAssign,
    Arrow,
    Star,
    StarEqual,
    Slash,
    Percent,
    Caret,
    ShiftLeft,
    ShiftRight,
    Ampersand,
    AmpAmp,
    Pipe,
    PipePipe,
    Ellipsis,
    PlusPlus,
    MinusMinus
};

// Struct: Token
// Area: frontend parsing and source loading.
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
struct Token {
    TokenKind kind {TokenKind::EndOfFile};
    std::string lexeme;
    core::SourceLocation location;
};

// Function: tokenKindName
// Area: frontend parsing and source loading.
// This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
// Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
// Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
// Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
// Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
// Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
// Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
// This comment block is intentionally written for maintenance, not marketing: it should help the next patch land safely.
// Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
// In optimized host builds, a simple and explicit implementation here is usually better than a clever but opaque abstraction.
// If this function feeds other stages, check both direct compilation behavior and LSP/editor behavior after changes.
// Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
// The implementation below should remain the single source of truth for this behavior, with comments explaining why it exists.
// Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
[[nodiscard]] std::string tokenKindName(TokenKind kind);

}
