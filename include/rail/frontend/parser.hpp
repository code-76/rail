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
 *   Parser interfaces, state, and entry points for Rail syntax analysis.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * Parser interface guide:
 *   - Groups all high-level parsing entry points in one place so syntax evolution remains easy to audit.
 *   - The private helpers are organized around declarations, types, expressions, and recovery paths to keep the grammar explicit.
 *   - Comments in this header are meant to help contributors find the correct extension point before changing parser behavior.
 */

#include <deque>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "rail/ast/ast.hpp"
#include "rail/frontend/token.hpp"

namespace rail::frontend
{

    // Owns the state required to transform a token stream into the canonical Rail AST.
    // Class: Parser
    // Area: frontend parsing and source loading.
    // This class groups behavior that needs to stay coherent across compiler stages and public interfaces.
    // Treat it as a boundary object: construction, methods, and internal state together define subsystem structure.
    // Extend it carefully so ownership rules and observable behavior remain obvious to both readers and callers.
    // If this class sits on a hot path, preserve simple control and data flow so the host compiler can optimize it well.
    // Field additions should come with a quick audit of invariants, defaults, and lifetime expectations.
    // Prefer explicit helpers over storing ambiguous state that later maintenance would need to rediscover.
    // Keep the public surface narrow when possible so unrelated compiler areas do not depend on incidental details.
    class Parser
    {
    public:
        // Construction is intentionally lightweight so reparsing stays practical for editor tooling.
        Parser(std::vector<Token> tokens, std::string filePath);

        [[nodiscard]] std::unique_ptr<ast::Program> parseProgram();

    private:
        // Helpers below are arranged by grammar responsibility to keep syntax evolution easy to audit.
        [[nodiscard]] bool atEnd() const noexcept;
        [[nodiscard]] const Token &current() const noexcept;
        [[nodiscard]] const Token &previous() const noexcept;
        [[nodiscard]] const Token &advance() noexcept;
        [[nodiscard]] bool check(TokenKind kind) const noexcept;
        [[nodiscard]] bool match(TokenKind kind) noexcept;
        [[nodiscard]] const Token &expect(TokenKind kind, const std::string &message);
        [[noreturn]] void throwExpectedToken(TokenKind kind, const std::string &message) const;
        void emitParserWarning(const core::SourceLocation &location, const std::string &message, const std::string &hint = {}) const;

        [[nodiscard]] std::unique_ptr<ast::Decl> parseTopLevel();
        void parseNamespaceBlock();
        void parseModuleBlock();
        void qualifyDeclaration(ast::Decl &decl);
        void qualifyStatement(ast::Stmt &stmt);
        [[nodiscard]] std::vector<ast::Annotation> parseAnnotations();
        [[nodiscard]] std::unique_ptr<ast::Decl> parseExternDecl(bool isPrivate);
        [[nodiscard]] std::unique_ptr<ast::FunctionDecl> parseFunctionDecl(bool isExport = false, std::vector<ast::Annotation> annotations = {}, bool isPrivate = false);
        [[nodiscard]] std::unique_ptr<ast::ClassDecl> parseClassDecl(bool isPrivate = false, std::vector<ast::Annotation> annotations = {});
        [[nodiscard]] std::unique_ptr<ast::ClassDecl> parseGroupDecl(bool isPrivate = false, std::vector<ast::Annotation> annotations = {});
        [[nodiscard]] std::unique_ptr<ast::EnumDecl> parseEnumDecl(bool isPrivate = false);
        [[nodiscard]] std::unique_ptr<ast::Decl> parseTypeDecl(bool isPrivate = false);
        [[nodiscard]] std::unique_ptr<ast::Decl> parseStructDecl(bool isPrivate = false, std::vector<ast::Annotation> annotations = {});
        [[nodiscard]] std::unique_ptr<ast::GlobalVarDecl> parseGlobalVarDecl(bool isMutable, bool isExport = false, bool isPrivate = false, std::vector<ast::Annotation> annotations = {});
        [[nodiscard]] std::vector<std::string> parseTemplateParameterList();
        [[nodiscard]] std::vector<core::TypeRef> parseTemplateArgumentList();
        [[nodiscard]] std::vector<ast::Parameter> parseParameterList();
        [[nodiscard]] ast::Parameter parseParameter();
        [[nodiscard]] core::TypeRef parseType(bool allowTypeChaining = true);
        [[nodiscard]] std::vector<ast::FieldDecl> parseClassFields(bool isPrivate, bool isMutable, std::vector<ast::Annotation> annotations = {});
        [[nodiscard]] ast::FieldDecl parseGroupField();
        [[nodiscard]] ast::MemberFunctionDecl parseClassMethod(bool isPrivate, std::vector<ast::Annotation> annotations = {});
        void parseClassExternMember(ast::ClassDecl &decl, bool isPrivate);
        [[nodiscard]] ast::MemberFunctionDecl parseLogicalTypeMethod(bool isPrivate, std::vector<ast::Annotation> annotations = {});
        [[nodiscard]] bool looksLikeLogicalMemberMethodDecl() const noexcept;

        [[nodiscard]] std::unique_ptr<ast::BlockStmt> parseBlock();
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseStatement();
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseIfStmt();
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseWhileStmt();
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseForStmt();
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseForInStmt(const core::SourceLocation &location, bool hasParens);
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseDoWhileStmt();
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseSwitchStmt();
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseMatchStmt();
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseVariableDecl(bool isMutable, bool expectSemicolon = true, std::vector<ast::Annotation> annotations = {});
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseReturnStmt();
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseBreakStmt();
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseContinueStmt();
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseAsmStmt();
        [[nodiscard]] bool looksLikeLocalFunctionDecl() const noexcept;
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseLocalFunctionDecl(std::vector<ast::Annotation> annotations = {});
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseLocalModuleBlock();
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseLocalStructDecl(std::vector<ast::Annotation> annotations = {});
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseLocalClassDecl(std::vector<ast::Annotation> annotations = {});
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseLocalGroupDecl(std::vector<ast::Annotation> annotations = {});
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseIdentifierLedStatement(bool expectSemicolon = true);
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseExpressionStatement(bool expectSemicolon = true);
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseForInitializer();
        [[nodiscard]] std::unique_ptr<ast::Stmt> parseForIncrement();

        [[nodiscard]] std::unique_ptr<ast::Expr> parseExpression();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseConditional();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseLogicalOr();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseBitwiseOr();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseLogicalAnd();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseBitwiseXor();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseBitwiseAnd();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseEquality();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseComparison();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseShift();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseAdditive();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseMultiplicative();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseUnary();
        [[nodiscard]] std::unique_ptr<ast::Expr> parsePrimary();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseIfExpression();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseMatchExpression();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseIfExpressionArm();
        [[nodiscard]] std::unique_ptr<ast::MapEntryLiteralExpr> parseMapEntryLiteral();
        [[nodiscard]] std::unique_ptr<ast::Expr> parseStringLiteralToken(const Token &token);
        [[nodiscard]] std::vector<std::unique_ptr<ast::Expr>> parseArgumentList();
        [[nodiscard]] bool isCastTypeStart() const noexcept;
        [[nodiscard]] bool isBuiltinDataTypeArgumentStart() const noexcept;
        [[nodiscard]] std::unique_ptr<ast::Expr> parseBuiltinDataExpr();
        [[nodiscard]] std::string currentNamespacePrefix() const;
        [[nodiscard]] std::string parseQualifiedIdentifier(bool allowSelf = false);
        [[nodiscard]] std::string resolveTypeName(const std::string &rawName) const;
        [[nodiscard]] bool isQualifiedTypeStart() const noexcept;
        [[nodiscard]] std::unique_ptr<ast::Expr> parseConstructorInitializer(const core::TypeRef &type, const core::SourceLocation &location);
        [[nodiscard]] std::unique_ptr<ast::Expr> parseTypeInitializerMethod(const core::TypeRef &type, const core::SourceLocation &location);
        [[nodiscard]] std::unique_ptr<ast::Expr> parseDeclarationInitializer(const core::TypeRef &declaredType);
        [[nodiscard]] std::unique_ptr<ast::Expr> parseObjectInitializer(const core::TypeRef &declaredType, const core::SourceLocation &location);
        [[nodiscard]] std::optional<std::uint64_t> evaluateConstUIntExpr(const ast::Expr &expr) const;
        [[nodiscard]] std::size_t parseFixedArrayExtent(const std::string &diagnosticContext);
        void recordConstIntegerBinding(const std::string &name, const ast::Expr *initializer);
        [[nodiscard]] bool commaStartsSiblingDeclaration() const noexcept;

        std::vector<Token> tokens_;
        std::string filePath_;
        std::size_t index_{0};
        std::deque<std::unique_ptr<ast::Decl>> pendingDeclarations_;
        std::unordered_set<std::string> knownTypeNames_;
        std::unordered_map<std::string, std::uint64_t> constIntegerValues_;
        std::vector<std::string> namespaceStack_;
        std::size_t templateArgumentDepth_{0};
        std::vector<std::unordered_set<std::string>> typeTemplateParameterScopes_;
        std::size_t functionDepth_{0};
        std::size_t controlHeaderExpressionDepth_{0};
    };

}
