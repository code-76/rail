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
 *   Shared parser support routines for diagnostics, literal decoding, cloning, and low-level type helpers.
 */

#include "rail/frontend/parser.hpp"
#include "parser_detail.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <limits>
#include <system_error>
#include <utility>

#include "rail/core/diagnostic.hpp"
#include "rail/frontend/lexer.hpp"
#include "rail/frontend/token.hpp"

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
 *   Syntactic analysis for Rail declarations, statements, expressions, types, and annotations.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * Implementation guide:
 *   - This file is one of the busiest front-end paths, so comments focus on grammar boundaries, recovery expectations, and intent.
 *   - Helper functions near the top usually serve parser diagnostics or type-syntax conveniences used by many later rules.
 *   - When editing grammar behavior, keep parse-time costs predictable because both the CLI compiler and the LSP reuse this path heavily.
 */


#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <limits>
#include <system_error>
#include <utility>


/*
 * Section map:
 *   1. File-local helpers and utility routines.
 *   2. Main subsystem implementation entry points.
 *   3. Supporting logic kept close to the code it serves for easier maintenance.
 *
 * Reading tip:
 *   Start with the public-facing entry functions, then work downward into the helper routines they call.
 */

namespace rail::frontend::detail
{
        // Function: encodeTypeChainingQuery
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
        [[nodiscard]] std::string encodeTypeChainingQuery(const std::string &base, const std::vector<std::string> &methods)
        {
            std::string encoded = "__rail_type_chain__|" + base;
            for (const auto &method : methods)
                encoded += "|" + method;
            return encoded;
        }

        // Function: describeTokenForDiagnostic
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
        [[nodiscard]] std::string describeTokenForDiagnostic(const Token &token)
        {
            if (token.kind == TokenKind::EndOfFile)
                return "end of file";

            switch (token.kind)
            {
            case TokenKind::Identifier:
            case TokenKind::IntegerLiteral:
            case TokenKind::FloatingLiteral:
            case TokenKind::StringLiteral:
            case TokenKind::InterpolatedStringLiteral:
            case TokenKind::CharLiteral:
                return "'" + token.lexeme + "'";
            default:
                break;
            }

            if (!token.lexeme.empty())
                return "'" + token.lexeme + "'";

            return tokenKindName(token.kind);
        }

        // Function: expectationHint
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
        [[nodiscard]] std::string expectationHint(TokenKind kind)
        {
            switch (kind)
            {
            case TokenKind::Semicolon:
                return "Rail statements are terminated with ';'.";
            case TokenKind::RParen:
                return "Check whether an earlier '(' was left open in this construct.";
            case TokenKind::RBrace:
                return "Check whether a block, struct, enum, namespace, switch, or match body was left open.";
            case TokenKind::RBracket:
                return "Array indexing and array types must be closed with ']'.";
            case TokenKind::Colon:
                return "Type annotations, field declarations, and labels require ':'.";
            case TokenKind::Comma:
                return "Separate adjacent arguments, parameters, or initializer values with ','.";
            case TokenKind::Identifier:
                return "Write a valid identifier name here.";
            case TokenKind::LParen:
                return "Calls, conditions, and parameter lists must open with '('.";
            case TokenKind::LBrace:
                return "Bodies and literals in this position start with '{'.";
            default:
                return {};
            }
        }

        // Function: typeFromToken
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        // Keep message wording and recovery points intentional when the body below can raise user-facing diagnostics.
        [[nodiscard]] core::TypeRef typeFromToken(TokenKind kind)
        {
            switch (kind)
            {
            case TokenKind::KwVoid:
                return core::TypeRef{core::BuiltinTypeKind::Void, ""};
            case TokenKind::KwBool:
                return core::TypeRef{core::BuiltinTypeKind::Bool, ""};
            case TokenKind::KwInt:
                return core::TypeRef{core::BuiltinTypeKind::Int, ""};
            case TokenKind::KwShort:
                return core::TypeRef{core::BuiltinTypeKind::Short, ""};
            case TokenKind::KwLong:
                return core::TypeRef{core::BuiltinTypeKind::Long, ""};
            case TokenKind::KwUInt:
                return core::TypeRef{core::BuiltinTypeKind::UInt, ""};
            case TokenKind::KwDouble:
                return core::TypeRef{core::BuiltinTypeKind::Double, ""};
            case TokenKind::KwFloat:
                return core::TypeRef{core::BuiltinTypeKind::Float, ""};
            case TokenKind::KwChar:
                return core::TypeRef{core::BuiltinTypeKind::Char, ""};
            case TokenKind::KwByte:
                return core::TypeRef{core::BuiltinTypeKind::Byte, ""};
            case TokenKind::KwString:
                return core::TypeRef{core::BuiltinTypeKind::String, ""};
            default:
                return core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
            }
        }

        // Function: loweredTypeFromName
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        [[nodiscard]] core::TypeRef loweredTypeFromName(const std::string &name)
        {
            if (name == "void")
                return core::TypeRef{core::BuiltinTypeKind::Void, ""};
            if (name == "bool" || name == "i1")
                return core::TypeRef{core::BuiltinTypeKind::Bool, ""};
            if (name == "char" || name == "u8")
                return core::TypeRef{core::BuiltinTypeKind::Char, ""};
            if (name == "byte" || name == "i8")
                return core::TypeRef{core::BuiltinTypeKind::Byte, ""};
            if (name == "string")
                return core::TypeRef{core::BuiltinTypeKind::String, ""};
            if (name == "int" || name == "i16" || name == "i32")
                return core::TypeRef{core::BuiltinTypeKind::Int, ""};
            if (name == "short")
                return core::TypeRef{core::BuiltinTypeKind::Short, ""};
            if (name == "long" || name == "i64")
                return core::TypeRef{core::BuiltinTypeKind::Long, ""};
            if (name == "uint" || name == "u16" || name == "u32" || name == "u64")
                return core::TypeRef{core::BuiltinTypeKind::UInt, ""};
            if (name == "double" || name == "f64")
                return core::TypeRef{core::BuiltinTypeKind::Double, ""};
            if (name == "float" || name == "f32")
                return core::TypeRef{core::BuiltinTypeKind::Float, ""};
            if (name == "undef" || name == "any")
                return core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
            return core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
        }

        // Function: hasAnnotationNamed
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        // Keep message wording and recovery points intentional when the body below can raise user-facing diagnostics.
        [[nodiscard]] bool hasAnnotationNamed(const std::vector<ast::Annotation> &annotations, const std::string &name)
        {
            for (const auto &ann : annotations)
            {
                if (ann.name == name)
                    return true;
            }
            return false;
        }

        // Function: validateGlobalFunctionAnnotation
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        void validateGlobalFunctionAnnotation(const ast::Annotation &ann)
        {
            if (ann.name == "Namespace")
                core::throwDiagnostic(ann.location, "invalid namespace attribute syntax");

            if (ann.name == "inline" || ann.name == "entry")
            {
                if (!ann.argument.empty() || !ann.secondaryArgument.empty())
                    core::throwDiagnostic(ann.location, "#[" + ann.name + "] does not take arguments");
                return;
            }

            if (ann.name == "link")
            {
                if (ann.argument.empty())
                    core::throwDiagnostic(ann.location, "@link(...) requires a link profile string such as @link(\"gtk4\")");
                if (!ann.secondaryArgument.empty())
                    core::throwDiagnostic(ann.location, "#[link(...)] accepts only one link profile string");
                return;
            }

            if (ann.name == "Intrinsic" || ann.name == "Builtin")
            {
                const std::string attrName = ann.name == "Intrinsic" ? "intrinsic" : "builtin";
                if (ann.argument.empty())
                    core::throwDiagnostic(ann.location, "#[" + attrName + "(...)] requires a target name");
                if (!ann.secondaryArgument.empty())
                    core::throwDiagnostic(ann.location, "#[" + attrName + "(...)] accepts only one target name");
                return;
            }
        }

        // Function: validateNonGlobalFunctionAnnotation
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        // Keep message wording and recovery points intentional when the body below can raise user-facing diagnostics.
        void validateNonGlobalFunctionAnnotation(const ast::Annotation &ann)
        {
            if (ann.name == "Namespace")
                core::throwDiagnostic(ann.location, "invalid namespace attribute syntax");
            if (ann.name == "inline" || ann.name == "entry" || ann.name == "link")
                core::throwDiagnostic(ann.location, "#[" + ann.name + "] can only be applied to global functions");
        }

        // Function: parseUnsignedIntegerLiteral
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        // Keep message wording and recovery points intentional when the body below can raise user-facing diagnostics.
        [[nodiscard]] std::uint64_t parseUnsignedIntegerLiteral(const Token &token)
        {
            std::string text = token.lexeme;
            int base = 10;

            if ((text.rfind("F0x", 0) == 0) || (text.rfind("f0x", 0) == 0))
            {
                text = text.substr(1);
            }

            if ((text.rfind("0x", 0) == 0) || (text.rfind("0X", 0) == 0))
            {
                base = 16;
                text = text.substr(2);
            }

            std::uint64_t value = 0;
            const auto *begin = text.data();
            const auto *end = text.data() + text.size();
            const auto result = std::from_chars(begin, end, value, base);
            if (result.ec != std::errc{} || result.ptr != end)
            {
                core::throwDiagnostic(token.location, "invalid integer literal: " + token.lexeme);
            }
            return value;
        }

        // Function: cloneExprForCompoundAssignment
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        // Keep message wording and recovery points intentional when the body below can raise user-facing diagnostics.
        [[nodiscard]] std::unique_ptr<ast::Expr> cloneExprForCompoundAssignment(const ast::Expr &expr)
        {
            if (const auto *var = dynamic_cast<const ast::VariableExpr *>(&expr))
            {
                auto copy = std::make_unique<ast::VariableExpr>();
                copy->location = var->location;
                copy->inferredType = var->inferredType;
                copy->name = var->name;
                return copy;
            }
            if (const auto *member = dynamic_cast<const ast::MemberExpr *>(&expr))
            {
                auto copy = std::make_unique<ast::MemberExpr>();
                copy->location = member->location;
                copy->inferredType = member->inferredType;
                copy->object = cloneExprForCompoundAssignment(*member->object);
                copy->member = member->member;
                return copy;
            }
            if (const auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr))
            {
                auto copy = std::make_unique<ast::UnaryExpr>();
                copy->location = unary->location;
                copy->inferredType = unary->inferredType;
                copy->op = unary->op;
                copy->operand = cloneExprForCompoundAssignment(*unary->operand);
                return copy;
            }
            core::throwDiagnostic(expr.location, "invalid compound assignment target");
        }

        // Function: envTargetMatches
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        // Keep message wording and recovery points intentional when the body below can raise user-facing diagnostics.
        [[nodiscard]] bool envTargetMatches(const std::string &value)
        {
#if defined(_WIN32)
            return value == "windows";
#elif defined(__APPLE__)
            return value == "mac";
#elif defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__) || defined(__DragonFly__)
            return value == "bsd";
#elif defined(__linux__)
            return value == "linux";
#else
            return false;
#endif
        }

        // Function: hexDigitValue
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        // Keep message wording and recovery points intentional when the body below can raise user-facing diagnostics.
        [[nodiscard]] int hexDigitValue(char c) noexcept
        {
            if (c >= '0' && c <= '9')
                return c - '0';
            if (c >= 'a' && c <= 'f')
                return 10 + (c - 'a');
            if (c >= 'A' && c <= 'F')
                return 10 + (c - 'A');
            return -1;
        }

        // Function: decodeStringEscapes
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        [[nodiscard]] std::string decodeStringEscapes(const std::string &text, const core::SourceLocation &location)
        {
            std::string out;
            out.reserve(text.size());
            for (std::size_t i = 0; i < text.size(); ++i)
            {
                const char c = text[i];
                if (c != '\\')
                {
                    out.push_back(c);
                    continue;
                }
                if (i + 1 >= text.size())
                    core::throwDiagnostic(location, "unterminated string escape");
                const char esc = text[++i];
                switch (esc)
                {
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case '0': out.push_back('\0'); break;
                case 'a': out.push_back('\a'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'v': out.push_back('\v'); break;
                case '?': out.push_back('?'); break;
                case '\\': out.push_back('\\'); break;
                case '"': out.push_back('"'); break;
                case '\'': out.push_back('\''); break;
                case 'x':
                {
                    int value = 0;
                    bool saw = false;
                    while ((i + 1) < text.size())
                    {
                        const int hex = hexDigitValue(text[i + 1]);
                        if (hex < 0)
                            break;
                        saw = true;
                        value = (value << 4) | hex;
                        ++i;
                    }
                    if (!saw)
                        core::throwDiagnostic(location, "expected hexadecimal digits after \\x in string literal");
                    out.push_back(static_cast<char>(value & 0xFF));
                    break;
                }
                default:
                    out.push_back(esc);
                    break;
                }
            }
            return out;
        }

}
