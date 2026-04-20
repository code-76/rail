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
 *   Token vocabulary lookups and user-facing token naming.
 */

#include "rail/frontend/lexer.hpp"

#include <unordered_map>

#include "lexer_detail.hpp"

namespace rail::frontend::detail
{
    // Function: keywordKind
    // Area: frontend parsing and source loading.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    TokenKind keywordKind(const std::string &text)
    {
        static const std::unordered_map<std::string, TokenKind> keywords{
            {"extern", TokenKind::KwExtern},
            {"fn", TokenKind::KwFn},
            {"return", TokenKind::KwReturn},
            {"continue", TokenKind::KwContinue},
            {"const", TokenKind::KwConst},
            {"let", TokenKind::KwLet},
            {"if", TokenKind::KwIf},
            {"else", TokenKind::KwElse},
            {"while", TokenKind::KwWhile},
            {"for", TokenKind::KwFor},
            {"in", TokenKind::KwIn},
            {"do", TokenKind::KwDo},
            {"void", TokenKind::KwVoid},
            {"bool", TokenKind::KwBool},
            {"int", TokenKind::KwInt},
            {"short", TokenKind::KwShort},
            {"long", TokenKind::KwLong},
            {"uint", TokenKind::KwUInt},
            {"double", TokenKind::KwDouble},
            {"float", TokenKind::KwFloat},
            {"char", TokenKind::KwChar},
            {"byte", TokenKind::KwByte},
            {"string", TokenKind::KwString},
            {"true", TokenKind::KwTrue},
            {"false", TokenKind::KwFalse},
            {"private", TokenKind::KwPrivate},
            {"pub", TokenKind::KwPub},
            {"static", TokenKind::KwStatic},
            {"self", TokenKind::KwSelf},
            {"switch", TokenKind::KwSwitch},
            {"case", TokenKind::KwCase},
            {"default", TokenKind::KwDefault},
            {"match", TokenKind::KwMatch},
            {"enum", TokenKind::KwEnum},
            {"break", TokenKind::KwBreak},
            {"export", TokenKind::KwExport},
            {"null", TokenKind::KwNull},
            {"namespace", TokenKind::KwNamespace},
            {"module", TokenKind::KwModule},
            {"mod", TokenKind::KwMod},
            {"type", TokenKind::KwType},
            {"struct", TokenKind::KwStruct}};

        if (const auto it = keywords.find(text); it != keywords.end())
            return it->second;
        return TokenKind::Identifier;
    }
}

namespace rail::frontend
{
    // Function: tokenKindName
    // Area: frontend parsing and source loading.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    std::string tokenKindName(TokenKind kind)
    {
        switch (kind)
        {
        case TokenKind::EndOfFile: return "end of file";
        case TokenKind::Identifier: return "identifier";
        case TokenKind::IntegerLiteral: return "integer literal";
        case TokenKind::FloatingLiteral: return "floating literal";
        case TokenKind::StringLiteral: return "string literal";
        case TokenKind::InterpolatedStringLiteral: return "interpolated string literal";
        case TokenKind::CharLiteral: return "char literal";
        case TokenKind::KwExtern: return "extern";
        case TokenKind::KwFn: return "fn";
        case TokenKind::KwReturn: return "return";
        case TokenKind::KwContinue: return "continue";
        case TokenKind::KwConst: return "const";
        case TokenKind::KwLet: return "let";
        case TokenKind::KwIf: return "if";
        case TokenKind::KwElse: return "else";
        case TokenKind::KwWhile: return "while";
        case TokenKind::KwFor: return "for";
        case TokenKind::KwIn: return "in";
        case TokenKind::KwDo: return "do";
        case TokenKind::KwVoid: return "void";
        case TokenKind::KwBool: return "bool";
        case TokenKind::KwInt: return "int";
        case TokenKind::KwShort: return "short";
        case TokenKind::KwLong: return "long";
        case TokenKind::KwUInt: return "uint";
        case TokenKind::KwDouble: return "double";
        case TokenKind::KwFloat: return "float";
        case TokenKind::KwChar: return "char";
        case TokenKind::KwByte: return "byte";
        case TokenKind::KwString: return "string";
        case TokenKind::KwTrue: return "true";
        case TokenKind::KwFalse: return "false";
        case TokenKind::KwPrivate: return "private";
        case TokenKind::KwPub: return "pub";
        case TokenKind::KwClass: return "<class>";
        case TokenKind::KwGroup: return "<group>";
        case TokenKind::KwStatic: return "static";
        case TokenKind::KwSelf: return "self";
        case TokenKind::KwSwitch: return "switch";
        case TokenKind::KwCase: return "case";
        case TokenKind::KwDefault: return "default";
        case TokenKind::KwMatch: return "match";
        case TokenKind::KwEnum: return "enum";
        case TokenKind::KwBreak: return "break";
        case TokenKind::KwExport: return "export";
        case TokenKind::KwNull: return "null";
        case TokenKind::KwNamespace: return "namespace";
        case TokenKind::KwModule: return "module";
        case TokenKind::KwMod: return "mod";
        case TokenKind::KwType: return "type";
        case TokenKind::KwStruct: return "struct";
        case TokenKind::At: return "@";
        case TokenKind::LParen: return "(";
        case TokenKind::RParen: return ")";
        case TokenKind::LBrace: return "{";
        case TokenKind::RBrace: return "}";
        case TokenKind::LBracket: return "[";
        case TokenKind::RBracket: return "]";
        case TokenKind::Colon: return ":";
        case TokenKind::Semicolon: return ";";
        case TokenKind::Comma: return ",";
        case TokenKind::Question: return "?";
        case TokenKind::Dot: return ".";
        case TokenKind::DotDot: return "..";
        case TokenKind::Assign: return "=";
        case TokenKind::EqualEqual: return "==";
        case TokenKind::Bang: return "!";
        case TokenKind::BangEqual: return "!=";
        case TokenKind::Less: return "<";
        case TokenKind::LessEqual: return "<=";
        case TokenKind::Greater: return ">";
        case TokenKind::GreaterEqual: return ">=";
        case TokenKind::Plus: return "+";
        case TokenKind::PlusAssign: return "+=";
        case TokenKind::Minus: return "-";
        case TokenKind::MinusAssign: return "-=";
        case TokenKind::Arrow: return "->";
        case TokenKind::Star: return "*";
        case TokenKind::StarEqual: return "*=";
        case TokenKind::Slash: return "/";
        case TokenKind::Percent: return "%";
        case TokenKind::Caret: return "^";
        case TokenKind::ShiftLeft: return "<<";
        case TokenKind::ShiftRight: return ">>";
        case TokenKind::Ampersand: return "&";
        case TokenKind::AmpAmp: return "&&";
        case TokenKind::Pipe: return "|";
        case TokenKind::PipePipe: return "||";
        case TokenKind::Ellipsis: return "...";
        case TokenKind::PlusPlus: return "++";
        case TokenKind::MinusMinus: return "--";
        case TokenKind::Hash: return "#";
        }
        return "<unknown token>";
    }
}
