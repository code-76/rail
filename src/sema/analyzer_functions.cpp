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
 *   Semantic analyzer implementation partition.
 */

#include "rail/sema/analyzer.hpp"
#include "analyzer_detail.hpp"

#include <algorithm>
#include <optional>
#include <unordered_set>

#include "rail/core/diagnostic.hpp"

namespace rail::sema
{

using namespace detail;


    namespace
    {
        std::vector<std::string> buildNamespaceLookupPrefixes(const std::string &qualifiedName)
        {
            std::vector<std::string> prefixes;
            std::string current = qualifiedName;
            while (!current.empty())
            {
                prefixes.push_back(current);
                const auto split = findLastTopLevelNamespaceSeparator(current);
                if (split == std::string::npos)
                    break;
                current = current.substr(0, split);
            }
            return prefixes;
        }

        std::vector<std::string> namespacePrefixesForFunctionDecl(const ast::FunctionDecl &function)
        {
            const auto split = findLastTopLevelNamespaceSeparator(function.name);
            if (split == std::string::npos)
                return {};
            return buildNamespaceLookupPrefixes(function.name.substr(0, split));
        }

        std::vector<std::string> namespacePrefixesForClassName(const std::string &qualifiedClassName)
        {
            const auto split = findLastTopLevelNamespaceSeparator(qualifiedClassName);
            if (split == std::string::npos)
                return {};
            return buildNamespaceLookupPrefixes(qualifiedClassName.substr(0, split));
        }
    }


    // Function: Analyzer::analyzeFunction
    // Area: semantic analysis and symbol resolution.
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
    void Analyzer::analyzeFunction(ast::FunctionDecl &function)
    {
        const std::unordered_set<std::string> templateParameters(function.templateParameters.begin(), function.templateParameters.end());

        const auto ownerSplit = findLastTopLevelNamespaceSeparator(function.name);
        const ClassSymbol *qualifiedOwnerClass = nullptr;
        auto resolveOwnerClass = [&](const std::string &ownerName) -> const ClassSymbol *
        {
            if (ownerName.empty())
                return nullptr;
            if (auto ownerIt = classes_.find(ownerName); ownerIt != classes_.end())
                return &ownerIt->second;
            const std::string privateKey = function.location.file + "::" + ownerName;
            if (auto privateOwnerIt = privateClasses_.find(privateKey); privateOwnerIt != privateClasses_.end())
                return &privateOwnerIt->second;

            const auto ownerFamily = canonicalClassFamilyName(ownerName);
            auto matchesFamily = [&](const ClassSymbol &symbol) -> bool
            {
                return canonicalClassFamilyName(symbol.name) == ownerFamily &&
                       canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, function.location);
            };

            for (const auto &[key, symbol] : privateClasses_)
            {
                (void)key;
                if (symbol.name == ownerName || matchesFamily(symbol))
                    return &symbol;
            }
            for (const auto &[key, symbol] : classes_)
            {
                (void)key;
                if (symbol.name == ownerName || matchesFamily(symbol))
                    return &symbol;
            }
            return nullptr;
        };
        if (ownerSplit != std::string::npos)
        {
            const auto ownerName = function.name.substr(0, ownerSplit);
            qualifiedOwnerClass = resolveOwnerClass(ownerName);
        }
        if (qualifiedOwnerClass == nullptr && !function.parameters.empty())
        {
            const auto &selfParam = function.parameters.front();
            if ((selfParam.name == "self" || selfParam.name == "this") && selfParam.type.kind == core::BuiltinTypeKind::Class)
                qualifiedOwnerClass = resolveOwnerClass(selfParam.type.name);
        }

        if (function.returnsSelf)
        {
            if (qualifiedOwnerClass == nullptr)
                core::throwDiagnostic(function.location, "'self' return type is only valid for impl/struct methods");
            function.returnType = core::TypeRef{core::BuiltinTypeKind::Class, qualifiedOwnerClass->name};
        }

        function.returnType = resolveAliasType(function.returnType, function.location);
        function.returnType = lowerEnumType(function.returnType, function.location);
        validateKnownType(function.returnType, function.location, &templateParameters);
        for (auto &parameter : function.parameters)
        {
            parameter.type = resolveAliasType(parameter.type, parameter.location);
            parameter.type = lowerEnumType(parameter.type, parameter.location);
            validateKnownType(parameter.type, parameter.location, &templateParameters);
        }

        AnalyzerStateGuard stateGuard(*this);
        AnalyzerScopeGuard scopeGuard(*this);

        currentNamespaceLookupPrefixes_ = namespacePrefixesForFunctionDecl(function);
        currentReturnType_ = function.returnType;
        currentReturnTypeRef_ = &function.returnType;
        currentClass_ = qualifiedOwnerClass;

        for (const auto &message : annotationDeclarationWarnings(function.name, function.annotations))
        {
            const auto key = function.location.file + ":" + std::to_string(function.location.line) + ":" + std::to_string(function.location.column) + ":" + message;
            if (emittedAnnotationWarnings_.insert(key).second)
                core::emitWarning(function.location, message);
        }

        for (const auto &parameter : function.parameters)
        {
            if (parameter.isVariadic)
            {
                declareVariable(VariableSymbol{parameter.name, makeUIntType(), true, false, parameter.location.file}, parameter.location);
                declareVariable(VariableSymbol{parameter.name + "_size", makeUIntType(), true, false, parameter.location.file}, parameter.location);
                declareVariable(VariableSymbol{parameter.name + "_data", makeUIntType(), true, false, parameter.location.file}, parameter.location);
                continue;
            }
            declareVariable(VariableSymbol{parameter.name, parameter.type, (!(parameter.type.isArray() || parameter.type.isMap())) || parameter.isCollectionLet, false, parameter.location.file}, parameter.location);
        }

        if (function.body)
        {
            analyzeBlock(*function.body, false);
            if (function.name != "main" && bodyNeedsMissingReturnDiagnostic(function.returnType, *function.body, function.annotations))
                emitMissingReturnDiagnostic(function.body->location, function.returnType, function.annotations, warningsAsErrors_);
        }
        else if (!(hasAnnotation(function.annotations, "Intrinsic") || hasAnnotation(function.annotations, "Builtin")))
        {
            core::throwDiagnostic(function.location, "function declarations without a body require #[intrinsic(...)] or #[builtin(...)]");
        }

        const auto overloadKey = functionOverloadKey(function.name, function.parameters);
        const std::string privateKey = function.location.file + "::" + overloadKey;
        if (auto privateIt = privateFunctions_.find(privateKey); privateIt != privateFunctions_.end())
        {
            privateIt->second.parameters = function.parameters;
            privateIt->second.returnType = function.returnType;
            privateIt->second.decl = &function;
        }
        if (auto functionIt = functions_.find(overloadKey); functionIt != functions_.end())
        {
            functionIt->second.parameters = function.parameters;
            functionIt->second.returnType = function.returnType;
            functionIt->second.decl = &function;
        }

        (void)stateGuard;
        (void)scopeGuard;
    }

    // Function: Analyzer::analyzeClassFields
    // Area: semantic analysis and symbol resolution.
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
    void Analyzer::analyzeClassFields(ast::ClassDecl &klass)
    {
        AnalyzerStateGuard stateGuard(*this);
        AnalyzerScopeGuard scopeGuard(*this);
        const auto &classSymbol = requireClass(klass.name, klass.location);
        currentClass_ = &classSymbol;
        declareVariable(VariableSymbol{"self", core::TypeRef{core::BuiltinTypeKind::Class, klass.name}, true, false, klass.location.file}, klass.location);
        declareVariable(VariableSymbol{"this", core::TypeRef{core::BuiltinTypeKind::Class, klass.name}, true, false, klass.location.file}, klass.location);
        for (auto &field : klass.fields)
        {
            if (field.type.kind == core::BuiltinTypeKind::TypeQuery)
                core::throwDiagnostic(field.location, "#type(...) is only allowed in variable declarations");
            validateKnownType(field.type, field.location);
            if (field.isExtern)
            {
                if (field.abi != "c" && field.abi != "rail")
                    core::throwDiagnostic(field.location, "unsupported extern ABI: " + field.abi);
                if (!klass.isStatic)
                    core::throwDiagnostic(field.location, "extern type fields currently require a static type");
                if (field.initializer != nullptr)
                    core::throwDiagnostic(field.location, "extern type field declaration cannot have an initializer");
                continue;
            }
            if (field.initializer == nullptr)
            {
                if (containsUnresolvedAny(field.type))
                    core::throwDiagnostic(field.location, "unresolved 'any' requires an initializer to infer a concrete type");
                continue;
            }
            if (auto *arrayLiteral = dynamic_cast<ast::ArrayLiteralExpr *>(const_cast<ast::Expr *>(field.initializer)); arrayLiteral != nullptr && field.type.isArray())
            {
                if (field.type.hasArraySize && arrayLiteral->elements.size() > field.type.arraySize)
                    core::throwDiagnostic(field.location, "cannot initialize field '" + field.name + "' of type " + core::toString(field.type) + " with " + std::to_string(arrayLiteral->elements.size()) + " element(s)");
                if (!arrayLiteral->elements.empty())
                {
                    for (auto &element : arrayLiteral->elements)
                        (void)analyzeExpr(*element);
                    const auto initializerType = analyzeExpr(*arrayLiteral);
                    if (!isImplicitlyConvertibleInContext(initializerType, field.type, field.location))
                        core::throwDiagnostic(field.location, "cannot initialize field '" + field.name + "' of type " + core::toString(field.type) + " with value of type " + core::toString(initializerType));
                }
                applyArrayLiteralExtent(field.type, arrayLiteral->elements.size());
                arrayLiteral->inferredType = makeArrayType(field.type.arrayElementType(), arrayLiteral->elements.size(), field.type.hasArraySize);
                continue;
            }
            if (auto *mapLiteral = dynamic_cast<ast::MapLiteralExpr *>(const_cast<ast::Expr *>(field.initializer)); mapLiteral != nullptr && field.type.isMap())
            {
                const auto initializerType = analyzeExpr(*mapLiteral);
                field.type = specializeUnknownType(field.type, initializerType);
                if (!isImplicitlyConvertibleInContext(initializerType, field.type, field.location))
                    core::throwDiagnostic(field.location, "cannot initialize field '" + field.name + "' of type " + core::toString(field.type) + " with value of type " + core::toString(initializerType));
                mapLiteral->inferredType = field.type;
                continue;
            }
            if (auto *groupLiteral = dynamic_cast<ast::ArrayLiteralExpr *>(const_cast<ast::Expr *>(field.initializer)); groupLiteral != nullptr && field.type.kind == core::BuiltinTypeKind::Class)
            {
                const auto &fieldClass = requireClass(field.type.name, field.location);
                if (!fieldClass.isGroup)
                    core::throwDiagnostic(field.location, "brace initialization for type field requires a struct");
                if (groupLiteral->elements.size() != fieldClass.fields.size())
                    core::throwDiagnostic(field.location, "struct '" + field.type.name + "' expects " + std::to_string(fieldClass.fields.size()) + " initializer value(s)");
                for (std::size_t i = 0; i < fieldClass.fieldOrder.size(); ++i)
                {
                    const auto &groupField = fieldClass.fieldOrder[i];
                    const auto actual = analyzeExpr(*groupLiteral->elements[i]);
                    if (!isImplicitlyConvertibleInContext(actual, groupField.type, groupLiteral->elements[i]->location))
                        core::throwDiagnostic(groupLiteral->elements[i]->location, "struct field '" + groupField.name + "' expects " + core::toString(groupField.type) + ", got " + core::toString(actual));
                }
                groupLiteral->inferredType = field.type;
                continue;
            }
            auto initializerType = analyzeExpr(*const_cast<ast::Expr *>(field.initializer));
            auto expectedType = specializePlaceholderType(field.type, initializerType);
            initializerType = specializePlaceholderType(initializerType, expectedType);
            field.type = expectedType;
            if (!isImplicitlyConvertibleInContext(initializerType, field.type, field.location))
                core::throwDiagnostic(field.location, "cannot initialize field '" + field.name + "' of type " + core::toString(field.type) + " with value of type " + core::toString(initializerType));
        }
        (void)stateGuard;
        (void)scopeGuard;
    }

    // Function: Analyzer::analyzeClassMethod
    // Area: semantic analysis and symbol resolution.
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
    void Analyzer::analyzeClassMethod(ast::ClassDecl &klass, ast::MemberFunctionDecl &method)
    {
        if (method.returnsSelf)
            method.returnType = core::TypeRef{core::BuiltinTypeKind::Class, klass.name};
        method.returnType = resolveAliasType(method.returnType, method.location);
        method.returnType = lowerEnumType(method.returnType, method.location);
        validateKnownType(method.returnType, method.location);
        for (auto &parameter : method.parameters)
        {
            parameter.type = resolveAliasType(parameter.type, parameter.location);
            parameter.type = lowerEnumType(parameter.type, parameter.location);
            validateKnownType(parameter.type, parameter.location);
        }

        if (method.isExtern)
        {
            if (method.abi != "c" && method.abi != "rail")
                core::throwDiagnostic(method.location, "unsupported extern ABI: " + method.abi);
            return;
        }

        const bool isConstructor = (method.name == shortClassName(klass.name));
        if (isConstructor && !method.returnType.isVoid())
            core::throwDiagnostic(method.location, "constructor '" + method.name + "' must return void");

        for (const auto &message : annotationDeclarationWarnings(klass.name + "::" + method.name, method.annotations))
        {
            const auto key = method.location.file + ":" + std::to_string(method.location.line) + ":" + std::to_string(method.location.column) + ":" + message;
            if (emittedAnnotationWarnings_.insert(key).second)
                core::emitWarning(method.location, message);
        }

        AnalyzerStateGuard stateGuard(*this);
        AnalyzerScopeGuard scopeGuard(*this);

        currentNamespaceLookupPrefixes_ = namespacePrefixesForClassName(klass.name);
        currentReturnType_ = method.returnType;
        currentReturnTypeRef_ = nullptr;
        currentClass_ = &requireClass(klass.name, klass.location);

        if (!method.isStatic)
        {
            declareVariable(VariableSymbol{"self", core::TypeRef{core::BuiltinTypeKind::Class, klass.name}, true, false, method.location.file}, method.location);
            declareVariable(VariableSymbol{"this", core::TypeRef{core::BuiltinTypeKind::Class, klass.name}, true, false, method.location.file}, method.location);
        }
        for (const auto &parameter : method.parameters)
        {
            if (parameter.isVariadic)
            {
                declareVariable(VariableSymbol{parameter.name, makeUIntType(), true, false, parameter.location.file}, parameter.location);
                declareVariable(VariableSymbol{parameter.name + "_size", makeUIntType(), true, false, parameter.location.file}, parameter.location);
                declareVariable(VariableSymbol{parameter.name + "_data", makeUIntType(), true, false, parameter.location.file}, parameter.location);
                continue;
            }
            declareVariable(VariableSymbol{parameter.name, parameter.type, (!(parameter.type.isArray() || parameter.type.isMap())) || parameter.isCollectionLet, false, parameter.location.file}, parameter.location);
        }

        analyzeBlock(*method.body, false);
        if (bodyNeedsMissingReturnDiagnostic(method.returnType, *method.body, method.annotations))
            emitMissingReturnDiagnostic(method.body->location, method.returnType, method.annotations, warningsAsErrors_);

        if (method.returnType.kind == core::BuiltinTypeKind::TypeQuery)
            core::throwDiagnostic(method.location, "#type(...) is only allowed in variable declarations");
        for (const auto &param : method.parameters)
        {
            if (param.type.kind == core::BuiltinTypeKind::TypeQuery)
                core::throwDiagnostic(param.location, "#type(...) is only allowed in variable declarations");
        }

        if (method.isStatic)
        {
            const std::string qualifiedName = klass.name + "::" + method.name;
            const auto overloadKey = functionOverloadKey(qualifiedName, method.parameters);
            const std::string privateKey = method.location.file + "::" + overloadKey;
            if (auto privateIt = privateFunctions_.find(privateKey); privateIt != privateFunctions_.end())
            {
                privateIt->second.parameters = method.parameters;
                privateIt->second.returnType = method.returnType;
                privateIt->second.overloadKey = overloadKey;
            }
            if (auto functionIt = functions_.find(overloadKey); functionIt != functions_.end())
            {
                functionIt->second.parameters = method.parameters;
                functionIt->second.returnType = method.returnType;
                functionIt->second.overloadKey = overloadKey;
            }
        }

        (void)stateGuard;
        (void)scopeGuard;
    }

}
