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
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include "rail/core/diagnostic.hpp"
#include "rail/sema/imports/resolution.hpp"

namespace rail::sema
{


using namespace detail;

namespace
{
    [[nodiscard]] std::size_t countNamedTemplateParameterUses(const core::TypeRef &type,
                                                             const std::unordered_set<std::string> &templateParameters)
    {
        std::size_t count = 0;
        if (type.kind == core::BuiltinTypeKind::Class && templateParameters.contains(type.name))
            ++count;
        if (type.isArray())
            count += countNamedTemplateParameterUses(type.arrayElementType(), templateParameters);
        if (type.isMap())
        {
            count += countNamedTemplateParameterUses(type.mapKeyType(), templateParameters);
            count += countNamedTemplateParameterUses(type.mapValueType(), templateParameters);
        }
        for (const auto &arg : type.genericArguments)
            count += countNamedTemplateParameterUses(arg, templateParameters);
        return count;
    }

    [[nodiscard]] std::size_t parameterTemplatePlaceholderPenalty(const std::vector<ast::Parameter> &parameters,
                                                                  const std::vector<std::string> &templateParameters)
    {
        if (parameters.empty() || templateParameters.empty())
            return 0;

        std::unordered_set<std::string> names(templateParameters.begin(), templateParameters.end());
        std::size_t penalty = 0;
        for (const auto &parameter : parameters)
            penalty += countNamedTemplateParameterUses(parameter.type, names);
        return penalty;
    }

}


    // Function: Analyzer::analyzeExpr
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
    core::TypeRef Analyzer::analyzeExpr(ast::Expr &expr)
    {
        const auto makeCharPointerType = [&]() -> core::TypeRef
        {
            core::TypeRef out{core::BuiltinTypeKind::Char, ""};
            out.pointerDepth = 1;
            return out;
        };

        const auto specializeMemberTypeForObject = [&](const ClassSymbol &klass,
                                                       const core::TypeRef &objectType,
                                                       const core::TypeRef &memberType,
                                                       const core::SourceLocation &location) -> core::TypeRef
        {
            if (objectType.genericArguments.empty())
                return memberType;

            const std::string family = canonicalClassFamilyName(klass.name);
            const ast::TypeTemplateDecl *tmpl = nullptr;
            if (const auto it = typeTemplates_.find(family); it != typeTemplates_.end())
                tmpl = it->second.decl;
            else
            {
                const std::string privateKey = location.file + "::" + family;
                if (const auto it = privateTypeTemplates_.find(privateKey); it != privateTypeTemplates_.end())
                    tmpl = it->second.decl;
                else
                {
                    for (const auto &[key, symbol] : privateTypeTemplates_)
                    {
                        (void)key;
                        if (symbol.name == family && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                        {
                            tmpl = symbol.decl;
                            break;
                        }
                    }
                }
            }

            if (tmpl == nullptr || tmpl->templateParameters.size() != objectType.genericArguments.size())
                return memberType;

            std::unordered_map<std::string, core::TypeRef> replacements;
            for (std::size_t i = 0; i < tmpl->templateParameters.size(); ++i)
                replacements.emplace(tmpl->templateParameters[i], objectType.genericArguments[i]);
            auto specialized = cloneTypeWithTypeSubst(memberType, replacements);
            if (specialized.kind == core::BuiltinTypeKind::Class && !specialized.genericArguments.empty())
                specialized.name = concretizeClassTypeName(specialized);
            return specialized;
        };
        if (auto *literal = dynamic_cast<ast::IntegerLiteralExpr *>(&expr))
        {
            if (literal->forceUnsigned)
                return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::UInt, ""};
            if (literal->value <= static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()))
                return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Int, ""};
            return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Long, ""};
        }
        if (auto *doubleLiteral = dynamic_cast<ast::DoubleLiteralExpr *>(&expr))
            return expr.inferredType = core::TypeRef{doubleLiteral->isFloat ? core::BuiltinTypeKind::Float : core::BuiltinTypeKind::Double, ""};
        if (dynamic_cast<ast::NullLiteralExpr *>(&expr) != nullptr)
            return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
        if (dynamic_cast<ast::BoolLiteralExpr *>(&expr) != nullptr)
            return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Bool, ""};
        if (dynamic_cast<ast::StringLiteralExpr *>(&expr) != nullptr)
            return expr.inferredType = makeCharPointerType();
        if (auto *interpolated = dynamic_cast<ast::InterpolatedStringExpr *>(&expr))
        {
            for (const auto &embedded : interpolated->expressions)
            {
                const auto type = analyzeExpr(*embedded);
                const bool supported = type.isNumeric() || type.isBool() || type.isChar() || type.isPointer() || type.kind == core::BuiltinTypeKind::Unknown || type.isString();
                if (!supported)
                    core::throwDiagnostic(embedded->location, "interpolated string expression has unsupported type: " + core::toString(type));
            }
            return expr.inferredType = makeCharPointerType();
        }
        if (auto *ctor = dynamic_cast<ast::ConstructorCallExpr *>(&expr))
        {
            ctor->targetType = resolveTypeQuery(ctor->targetType, ctor->location);
            resolveUsingQualifiedType(ctor->targetType, ctor->location.file);
            ctor->targetType = resolveAliasType(ctor->targetType, ctor->location);
            validateKnownType(ctor->targetType, ctor->location);

            const auto &klass = requireClass(ctor->targetType.name, ctor->location);
            emitClassWarningsHelper(klass, ctor->location, emittedAnnotationWarnings_);
            ctor->targetType.name = klass.name;

            std::vector<core::TypeRef> ctorArgumentTypes;
            ctorArgumentTypes.reserve(ctor->arguments.size());
            for (auto &argument : ctor->arguments)
                ctorArgumentTypes.push_back(analyzeExpr(*argument));

            const ast::MemberFunctionDecl *decl = nullptr;
            if (klass.requiresInitializer && ctor->initializerMethod.empty())
                core::throwDiagnostic(ctor->location, "struct '" + klass.name + "' requires a static initializer call with '::'");
            std::string callableName = shortClassName(klass.name);
            if (!ctor->initializerMethod.empty())
                callableName = ctor->initializerMethod;

            decl = findConstructor(klass, callableName, ctorArgumentTypes, ctor->location);

            if (decl == nullptr)
            {
                if (!ctor->initializerMethod.empty())
                    core::throwDiagnostic(ctor->location, "unknown type initializer method '" + callableName + "' for type '" + klass.name + "'");
                if (!ctor->arguments.empty())
                    core::throwDiagnostic(ctor->location, "type '" + klass.name + "' has no constructor but arguments were provided");
                return expr.inferredType = ctor->targetType;
            }

            if (!ctor->initializerMethod.empty())
            {
                const bool isInitializer = hasAnnotation(decl->annotations, "struct", "Initializer") || hasAnnotation(decl->annotations, "struct", "Initialize");
                if (!isInitializer)
                    core::throwDiagnostic(ctor->location, "type initializer syntax requires #[CONSTRUCTOR] on method '" + callableName + "' in type '" + klass.name + "'");
            }

            return expr.inferredType = ctor->targetType;
        }
        if (auto *objectInit = dynamic_cast<ast::ObjectInitExpr *>(&expr))
        {
            objectInit->targetType = resolveTypeQuery(objectInit->targetType, objectInit->location);
            resolveUsingQualifiedType(objectInit->targetType, objectInit->location.file);
            objectInit->targetType = resolveAliasType(objectInit->targetType, objectInit->location);
            validateKnownType(objectInit->targetType, objectInit->location);

            const auto &klass = requireClass(objectInit->targetType.name, objectInit->location);
            emitClassWarningsHelper(klass, objectInit->location, emittedAnnotationWarnings_);
            objectInit->targetType.name = klass.name;
            if (klass.noInlineInitializer)
                core::throwDiagnostic(objectInit->location, "#[NOINLINE] forbids inline initialization for struct '" + klass.name + "'");

            std::unordered_set<std::string> seenFields;
            for (std::size_t i = 0; i < objectInit->fieldNames.size(); ++i)
            {
                const auto &fieldName = objectInit->fieldNames[i];
                if (!seenFields.insert(fieldName).second)
                    core::throwDiagnostic(objectInit->fieldValues[i]->location, "duplicate field in inline initializer: " + fieldName);
                const auto fieldIt = klass.fields.find(fieldName);
                if (fieldIt == klass.fields.end())
                    core::throwDiagnostic(objectInit->fieldValues[i]->location, "unknown field in inline initializer: " + fieldName);
                const auto actual = analyzeExpr(*objectInit->fieldValues[i]);
                const auto expected = fieldIt->second.type;
                if (!core::isImplicitlyConvertible(actual, expected))
                    core::throwDiagnostic(objectInit->fieldValues[i]->location, "cannot initialize field '" + fieldName + "' of type " + core::toString(expected) + " with value of type " + core::toString(actual));
            }

            return expr.inferredType = objectInit->targetType;
        }
        if (dynamic_cast<ast::CharLiteralExpr *>(&expr) != nullptr)
            return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Char, ""};
        if (auto *aggregate = dynamic_cast<ast::AggregateMemberInitExpr *>(&expr))
        {
            const auto *objectVar = dynamic_cast<ast::VariableExpr *>(aggregate->object.get());
            if (objectVar == nullptr || (objectVar->name != "this" && objectVar->name != "self"))
                core::throwDiagnostic(aggregate->location, "aggregate return initializer requires 'this.<member>{value}'");
            if (currentReturnType_.kind != core::BuiltinTypeKind::Class)
                core::throwDiagnostic(aggregate->location, "aggregate return initializer requires the function to return a type or struct");

            const auto &klass = requireClass(currentReturnType_.name, aggregate->location);
            emitClassWarningsHelper(klass, aggregate->location, emittedAnnotationWarnings_);
            auto it = klass.fields.find(aggregate->member);
            if (it == klass.fields.end())
                core::throwDiagnostic(aggregate->location, "unknown field: " + aggregate->member);

            const auto valueType = analyzeExpr(*aggregate->value);
            if (!core::isImplicitlyConvertible(valueType, it->second.type))
                core::throwDiagnostic(aggregate->value->location, "cannot initialize field '" + aggregate->member + "' of type " + core::toString(it->second.type) + " with value of type " + core::toString(valueType));

            aggregate->targetType = currentReturnType_;
            return expr.inferredType = currentReturnType_;
        }
        if (auto *array = dynamic_cast<ast::ArrayLiteralExpr *>(&expr))
        {
            if (array->elements.empty())
                core::throwDiagnostic(expr.location, "empty array literals require an explicit array type on the variable");
            auto elementType = analyzeExpr(*array->elements[0]);
            for (std::size_t i = 1; i < array->elements.size(); ++i)
            {
                const auto nextType = analyzeExpr(*array->elements[i]);
                if (elementType.isNumeric() && nextType.isNumeric())
                    elementType = core::usualArithmeticType(elementType, nextType);
                else if (nextType != elementType)
                    core::throwDiagnostic(array->elements[i]->location, "array literal element type mismatch: expected " + core::toString(elementType) + ", got " + core::toString(nextType));
            }
            return expr.inferredType = makeArrayType(elementType, array->elements.size(), true);
        }
        if (auto *entry = dynamic_cast<ast::MapEntryLiteralExpr *>(&expr))
        {
            const auto keyType = analyzeExpr(*entry->key);
            core::TypeRef valueType{core::BuiltinTypeKind::Unknown, ""};
            if (entry->value)
                valueType = analyzeExpr(*entry->value);
            if (!isMapKeyHashable(keyType) || !isMapKeyComparable(keyType))
                core::throwDiagnostic(entry->key->location, "map key type is not supported for hashing/comparison: " + core::toString(keyType));
            return expr.inferredType = makeMapType(keyType, valueType);
        }
        if (auto *map = dynamic_cast<ast::MapLiteralExpr *>(&expr))
        {
            if (map->entries.empty() && !expr.inferredType.isMap())
                core::throwDiagnostic(expr.location, "empty map literals require an explicit Map<K, V> type");
            core::TypeRef keyType = expr.inferredType.isMap() ? expr.inferredType.mapKeyType() : core::TypeRef{};
            core::TypeRef valueType = expr.inferredType.isMap() ? expr.inferredType.mapValueType() : core::TypeRef{};
            bool haveKey = expr.inferredType.isMap() && keyType.kind != core::BuiltinTypeKind::Unknown;
            bool haveValue = expr.inferredType.isMap() && valueType.kind != core::BuiltinTypeKind::Unknown;
            for (auto &entry : map->entries)
            {
                const auto entryType = analyzeExpr(*entry);
                const auto actualKey = entryType.mapKeyType();
                const auto actualValue = entryType.mapValueType();
                if (!haveKey && actualKey.kind != core::BuiltinTypeKind::Unknown)
                {
                    keyType = actualKey;
                    haveKey = true;
                }
                else if (haveKey && actualKey.kind != core::BuiltinTypeKind::Unknown && !core::isImplicitlyConvertible(actualKey, keyType))
                {
                    core::throwDiagnostic(entry->key->location, "map literal key type mismatch: expected " + core::toString(keyType) + ", got " + core::toString(actualKey));
                }
                if (entry->value)
                {
                    if (!haveValue && actualValue.kind != core::BuiltinTypeKind::Unknown)
                    {
                        valueType = actualValue;
                        haveValue = true;
                    }
                    else if (haveValue && actualValue.kind != core::BuiltinTypeKind::Unknown && !core::isImplicitlyConvertible(actualValue, valueType))
                    {
                        core::throwDiagnostic(entry->value->location, "map literal value type mismatch: expected " + core::toString(valueType) + ", got " + core::toString(actualValue));
                    }
                }
            }
            if (!haveKey)
                keyType = core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
            if (!haveValue)
                valueType = core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
            return expr.inferredType = makeMapType(keyType, valueType);
        }
        if (auto *variable = dynamic_cast<ast::VariableExpr *>(&expr))
        {
            if (const auto enumPos = variable->name.rfind("::"); enumPos != std::string::npos)
            {
                const std::string enumOwner = variable->name.substr(0, enumPos);
                const std::string enumItem = variable->name.substr(enumPos + 2);

                std::vector<std::string> enumCandidates;
                enumCandidates.push_back(enumOwner);
                if (const auto usingResolved = resolveUsingEnumName(enumOwner, variable->location); usingResolved)
                {
                    if (std::find(enumCandidates.begin(), enumCandidates.end(), *usingResolved) == enumCandidates.end())
                        enumCandidates.push_back(*usingResolved);
                }
                if (const auto ownerLeafPos = enumOwner.rfind("::"); ownerLeafPos != std::string::npos)
                {
                    const auto ownerLeaf = enumOwner.substr(ownerLeafPos + 2);
                    if (std::find(enumCandidates.begin(), enumCandidates.end(), ownerLeaf) == enumCandidates.end())
                        enumCandidates.push_back(ownerLeaf);
                }

                for (const auto &resolvedEnum : enumCandidates)
                {
                    if (const auto enumIt = enums_.find(resolvedEnum); enumIt != enums_.end() && enumIt->second.items.contains(enumItem))
                    {
                        variable->name = resolvedEnum + "::" + enumItem;
                        return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Int, ""};
                    }

                    const std::string privateEnumKey = variable->location.file + "::" + resolvedEnum;
                    if (const auto privateEnumIt = privateEnums_.find(privateEnumKey); privateEnumIt != privateEnums_.end() && privateEnumIt->second.items.contains(enumItem))
                    {
                        variable->name = resolvedEnum + "::" + enumItem;
                        return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Int, ""};
                    }

                    for (const auto &[privateKey, symbol] : privateEnums_)
                    {
                        (void)privateKey;
                        if (symbol.name == resolvedEnum && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, variable->location) && symbol.items.contains(enumItem))
                        {
                            variable->name = symbol.name + "::" + enumItem;
                            return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Int, ""};
                        }
                    }
                }
            }
            if (const auto localClass = resolveLocalClassName(variable->name); localClass)
            {
                variable->name = *localClass;
                return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Class, variable->name};
            }
            if (classes_.contains(variable->name))
                return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Class, variable->name};
            for (const auto &[key, symbol] : privateClasses_)
            {
                (void)key;
                if (symbol.name == variable->name && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, variable->location))
                    return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Class, symbol.name};
            }
            if (const auto resolvedClass = resolveUsingClassName(variable->name, variable->location); resolvedClass)
            {
                variable->name = *resolvedClass;
                return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Class, variable->name};
            }
            const auto &symbol = requireVariable(variable->name, variable->location);
            variable->name = symbol.name;
            auto resolvedType = symbol.type;
            if (resolvedType.kind == core::BuiltinTypeKind::Class && !resolvedType.genericArguments.empty())
                resolvedType.name = concretizeClassTypeName(resolvedType);
            return expr.inferredType = resolvedType;
        }
        if (auto *builtin = dynamic_cast<ast::BuiltinDataExpr *>(&expr))
        {
            if (builtin->name == "sizeof")
                core::throwDiagnostic(builtin->location, "invalid sizeof syntax, expected @sizeOF(...)");

            if (builtin->name == "sizeOF")
            {
                if (builtin->typeArgument.has_value())
                {
                    auto resolvedType = resolveAliasType(*builtin->typeArgument, builtin->location);
                    if (resolvedType.kind == core::BuiltinTypeKind::TypeQuery)
                        resolvedType = resolveTypeQuery(resolvedType, builtin->location);
                    builtin->typeArgument = resolvedType;
                    return expr.inferredType = makeUIntType();
                }

                if (builtin->arguments.size() != 1)
                    core::throwDiagnostic(builtin->location, "@sizeOF(...) expects exactly 1 argument");

                const auto argType = analyzeExpr(*builtin->arguments[0]);

                if (argType.kind == core::BuiltinTypeKind::Unknown &&
                    dynamic_cast<ast::NullLiteralExpr *>(builtin->arguments[0].get()) != nullptr)
                {
                    core::throwDiagnostic(builtin->location, "@sizeOF(null) is not valid");
                }

                return expr.inferredType = makeUIntType();
            }

            if (builtin->name == "size")
            {
                if (builtin->arguments.size() != 1)
                    core::throwDiagnostic(builtin->location, "#size(...) expects exactly 1 argument");

                const auto argType = analyzeExpr(*builtin->arguments[0]);

                if (argType.isArray())
                    return expr.inferredType = makeUIntType();

                if (const auto *var = dynamic_cast<ast::VariableExpr *>(builtin->arguments[0].get()))
                {
                    if (hasVariadicStorage(scopes_, var->name))
                        return expr.inferredType = makeUIntType();
                }

                core::throwDiagnostic(builtin->location, "#size(...) requires an array or variadic value");
            }

            if (builtin->name == "type")
                core::throwDiagnostic(builtin->location, "#type(...) is only valid in type positions");

            core::throwDiagnostic(builtin->location, "unknown builtin data expression: #" + builtin->name);
        }
        if (auto *sizeExpr = dynamic_cast<ast::SizeExpr *>(&expr))
        {
            const auto objectType = analyzeExpr(*sizeExpr->object);
            if (objectType.isArray())
                return expr.inferredType = makeUIntType();
            if (const auto *var = dynamic_cast<ast::VariableExpr *>(sizeExpr->object.get()))
            {
                if (hasVariadicStorage(scopes_, var->name))
                    return expr.inferredType = makeUIntType();
            }
            core::throwDiagnostic(sizeExpr->location, "'::size' requires an array or variadic value");
        }
        if (auto *indexExpr = dynamic_cast<ast::IndexExpr *>(&expr))
        {
            const auto objectType = analyzeExpr(*indexExpr->object);
            const auto indexType = analyzeExpr(*indexExpr->index);
            if (objectType.isArray())
            {
                if (!indexType.isNumeric())
                    core::throwDiagnostic(indexExpr->index->location, "array/variadic index must be numeric");
                validateStaticArrayBounds(objectType, *indexExpr->index, indexExpr->location, "array");
                return expr.inferredType = objectType.arrayElementType();
            }
            if (objectType.isPointer())
            {
                if (!indexType.isNumeric())
                    core::throwDiagnostic(indexExpr->index->location, "pointer index must be numeric");
                return expr.inferredType = objectType.pointeeType();
            }
            if (objectType.isMap())
            {
                if (!core::isImplicitlyConvertible(indexType, objectType.mapKeyType()))
                    core::throwDiagnostic(indexExpr->index->location, "map key expects " + core::toString(objectType.mapKeyType()) + ", got " + core::toString(indexType));
                return expr.inferredType = objectType.mapValueType();
            }
            if (objectType.isClass())
            {
                const auto &klass = requireClass(objectType.name, indexExpr->location);
                emitClassWarningsHelper(klass, indexExpr->location, emittedAnnotationWarnings_);
                const auto storageField = detectIndexedStorageField(klass);
                if (!storageField.empty())
                {
                    auto fieldIt = klass.fields.find(storageField);
                    if (fieldIt == klass.fields.end())
                        core::throwDiagnostic(indexExpr->location, "indexed storage refers to an unknown field: " + storageField);
                    const auto storageType = specializeMemberTypeForObject(klass, objectType, fieldIt->second.type, indexExpr->location);
                    if (storageType.isArray())
                    {
                        if (!indexType.isNumeric())
                            core::throwDiagnostic(indexExpr->index->location, "struct index must be numeric for indexed array storage");
                        validateStaticArrayBounds(storageType, *indexExpr->index, indexExpr->location, "indexed array");
                        return expr.inferredType = storageType.arrayElementType();
                    }
                    if (storageType.isPointer())
                    {
                        if (!indexType.isNumeric())
                            core::throwDiagnostic(indexExpr->index->location, "struct index must be numeric for indexed pointer storage");
                        return expr.inferredType = storageType.pointeeType();
                    }
                    if (storageType.isMap())
                    {
                        if (!core::isImplicitlyConvertible(indexType, storageType.mapKeyType()))
                            core::throwDiagnostic(indexExpr->index->location, "struct indexed key expects " + core::toString(storageType.mapKeyType()) + ", got " + core::toString(indexType));
                        return expr.inferredType = storageType.mapValueType();
                    }
                    core::throwDiagnostic(indexExpr->location, "indexed storage field '" + storageField + "' must be an array, pointer, or map");
                }
            }
            if (const auto *var = dynamic_cast<ast::VariableExpr *>(indexExpr->object.get()))
            {
                if (!indexType.isNumeric())
                    core::throwDiagnostic(indexExpr->index->location, "array/variadic index must be numeric");
                if (hasVariadicStorage(scopes_, var->name))
                    return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
            }
            core::throwDiagnostic(indexExpr->location, "indexing requires an array, map, variadic value, or a type with indexed storage");
        }
        if (auto *push = dynamic_cast<ast::ArrayPushExpr *>(&expr))
        {
            const auto arrayType = analyzeExpr(*push->array);
            if (!arrayType.isArray())
                core::throwDiagnostic(push->location, "::push requires a let array");
            core::throwDiagnostic(push->location, fixedArrayUnsupportedBuiltinMessage("push"));

            if (const auto *var = dynamic_cast<ast::VariableExpr *>(push->array.get()))
            {
                if (!requireVariable(var->name, var->location).isMutable)
                    core::throwDiagnostic(push->location, "::push requires a mutable let array");
            }
            else if (const auto *member = dynamic_cast<ast::MemberExpr *>(push->array.get()))
            {
                const auto objectType = analyzeExpr(*member->object);
                if (objectType.kind != core::BuiltinTypeKind::Class)
                    core::throwDiagnostic(push->location, "::push requires an array variable or mutable array field");

                const auto &klass = requireClass(objectType.name, member->location);
            emitClassWarningsHelper(klass, member->location, emittedAnnotationWarnings_);
                auto it = klass.fields.find(member->member);
                if (it == klass.fields.end())
                    core::throwDiagnostic(member->location, "unknown field: " + member->member);
                if (it->second.isPrivate && !canAccessPrivateMember(currentClass_, klass))
                    core::throwDiagnostic(member->location, "field '" + member->member + "' is private in type '" + klass.name + "'");
                if (!it->second.isMutable)
                    core::throwDiagnostic(member->location, "::push requires a mutable array field");
            }
            else
            {
                core::throwDiagnostic(push->location, "::push currently requires an array variable or array field");
            }

            const auto valueType = analyzeExpr(*push->value);
            if (!core::isImplicitlyConvertible(valueType, arrayType.arrayElementType()))
                core::throwDiagnostic(push->value->location, "::push expects " + core::toString(arrayType.arrayElementType()) + ", got " + core::toString(valueType));

            if (push->index)
            {
                const auto indexType = analyzeExpr(*push->index);
                if (!indexType.isNumeric())
                    core::throwDiagnostic(push->index->location, "::push index must be numeric");
            }

            return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Void, ""};
        }
        if (auto *insert = dynamic_cast<ast::ArrayInsertExpr *>(&expr))
        {
            const auto arrayType = analyzeExpr(*insert->array);
            if (!arrayType.isArray())
                core::throwDiagnostic(insert->location, "::insert requires a let array");
            core::throwDiagnostic(insert->location, fixedArrayUnsupportedBuiltinMessage("insert"));

            if (const auto *var = dynamic_cast<ast::VariableExpr *>(insert->array.get()))
            {
                if (!requireVariable(var->name, var->location).isMutable)
                    core::throwDiagnostic(insert->location, "::insert requires a mutable let array");
            }
            else if (const auto *member = dynamic_cast<ast::MemberExpr *>(insert->array.get()))
            {
                const auto objectType = analyzeExpr(*member->object);
                if (objectType.kind != core::BuiltinTypeKind::Class)
                    core::throwDiagnostic(insert->location, "::insert requires an array variable or mutable array field");

                const auto &klass = requireClass(objectType.name, member->location);
            emitClassWarningsHelper(klass, member->location, emittedAnnotationWarnings_);
                auto it = klass.fields.find(member->member);
                if (it == klass.fields.end())
                    core::throwDiagnostic(member->location, "unknown field: " + member->member);
                if (it->second.isPrivate && !canAccessPrivateMember(currentClass_, klass))
                    core::throwDiagnostic(member->location, "field '" + member->member + "' is private in type '" + klass.name + "'");
                if (!it->second.isMutable)
                    core::throwDiagnostic(member->location, "::insert requires a mutable array field");
            }
            else
            {
                core::throwDiagnostic(insert->location, "::insert currently requires an array variable or array field");
            }

            const auto indexType = analyzeExpr(*insert->index);
            if (!indexType.isNumeric())
                core::throwDiagnostic(insert->index->location, "::insert index must be numeric");

            const auto valueType = analyzeExpr(*insert->value);
            if (!core::isImplicitlyConvertible(valueType, arrayType.arrayElementType()))
                core::throwDiagnostic(insert->value->location, "::insert expects " + core::toString(arrayType.arrayElementType()) + ", got " + core::toString(valueType));

            return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Void, ""};
        }
        if (auto *set = dynamic_cast<ast::ArraySetExpr *>(&expr))
        {
            const auto targetType = analyzeExpr(*set->array);
            if (targetType.isClass())
            {
                const auto &klass = requireClass(targetType.name, set->location);
                emitClassWarningsHelper(klass, set->location, emittedAnnotationWarnings_);
                const auto storageField = detectIndexedStorageField(klass);
                if (!storageField.empty())
                {
                    const auto indexType = analyzeExpr(*set->index);
                    auto valueType = analyzeExpr(*set->value);
                    auto fieldIt = klass.fields.find(storageField);
                    if (fieldIt == klass.fields.end())
                        core::throwDiagnostic(set->location, "indexed storage refers to an unknown field: " + storageField);
                    const auto storageType = specializeMemberTypeForObject(klass, targetType, fieldIt->second.type, set->location);
                    if (storageType.isArray())
                    {
                        if (!indexType.isNumeric())
                            core::throwDiagnostic(set->index->location, "struct index must be numeric for indexed array storage");
                        validateStaticArrayBounds(storageType, *set->index, set->location, "indexed array");
                        auto expectedValueType = specializePlaceholderType(storageType.arrayElementType(), valueType);
                        valueType = specializePlaceholderType(valueType, expectedValueType);
                        if (!core::isImplicitlyConvertible(valueType, expectedValueType))
                            core::throwDiagnostic(set->value->location, "struct indexed set expects " + core::toString(expectedValueType) + ", got " + core::toString(valueType));
                        return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Void, ""};
                    }
                    if (storageType.isPointer())
                    {
                        if (!indexType.isNumeric())
                            core::throwDiagnostic(set->index->location, "struct indexed set requires a numeric index");
                        auto expectedValueType = specializePlaceholderType(storageType.pointeeType(), valueType);
                        valueType = specializePlaceholderType(valueType, expectedValueType);
                        if (!core::isImplicitlyConvertible(valueType, expectedValueType))
                            core::throwDiagnostic(set->value->location, "struct indexed set expects " + core::toString(expectedValueType) + ", got " + core::toString(valueType));
                        return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Void, ""};
                    }
                    if (storageType.isMap())
                    {
                        if (!core::isImplicitlyConvertible(indexType, storageType.mapKeyType()))
                            core::throwDiagnostic(set->index->location, "struct indexed key expects " + core::toString(storageType.mapKeyType()) + ", got " + core::toString(indexType));
                        auto expectedValueType = specializePlaceholderType(storageType.mapValueType(), valueType);
                        valueType = specializePlaceholderType(valueType, expectedValueType);
                        if (!core::isImplicitlyConvertible(valueType, expectedValueType))
                            core::throwDiagnostic(set->value->location, "struct indexed value expects " + core::toString(expectedValueType) + ", got " + core::toString(valueType));
                        return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Void, ""};
                    }
                    core::throwDiagnostic(set->location, "indexed storage field '" + storageField + "' must be an array, pointer, or map");
                }
            }

            if (const auto *var = dynamic_cast<ast::VariableExpr *>(set->array.get()))
            {
                if (!requireVariable(var->name, var->location).isMutable)
                    core::throwDiagnostic(set->location, targetType.isMap() ? "map indexed set requires a mutable let map" : "indexed array assignment requires a mutable array");
            }
            else if (const auto *member = dynamic_cast<ast::MemberExpr *>(set->array.get()))
            {
                const auto objectType = analyzeExpr(*member->object);
                if (objectType.kind != core::BuiltinTypeKind::Class)
                    core::throwDiagnostic(set->location, targetType.isMap() ? "map indexed set requires a map variable or mutable map field" : "indexed array assignment requires an array variable or mutable array field");

                const auto &klass = requireClass(objectType.name, member->location);
            emitClassWarningsHelper(klass, member->location, emittedAnnotationWarnings_);
                auto it = klass.fields.find(member->member);
                if (it == klass.fields.end())
                    core::throwDiagnostic(member->location, "unknown field: " + member->member);
                if (it->second.isPrivate && !canAccessPrivateMember(currentClass_, klass))
                    core::throwDiagnostic(member->location, "field '" + member->member + "' is private in type '" + klass.name + "'");
                if (!it->second.isMutable)
                    core::throwDiagnostic(member->location, targetType.isMap() ? "map indexed set requires a mutable map field" : "indexed array assignment requires a mutable array field");
            }
            else
            {
                core::throwDiagnostic(set->location, targetType.isMap() ? "map indexed set currently requires a map variable or map field" : "indexed array assignment currently requires an array variable or array field");
            }

            const auto indexType = analyzeExpr(*set->index);
            auto valueType = analyzeExpr(*set->value);

            if (targetType.isArray())
            {
                if (!indexType.isNumeric())
                    core::throwDiagnostic(set->index->location, "array index must be numeric");
                validateStaticArrayBounds(targetType, *set->index, set->location, "array");
                auto expectedValueType = specializePlaceholderType(targetType.arrayElementType(), valueType);
                valueType = specializePlaceholderType(valueType, expectedValueType);
                if (!core::isImplicitlyConvertible(valueType, expectedValueType))
                    core::throwDiagnostic(set->value->location, "indexed array set expects " + core::toString(expectedValueType) + ", got " + core::toString(valueType));
                return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Void, ""};
            }

            if (targetType.isPointer())
            {
                if (!indexType.isNumeric())
                    core::throwDiagnostic(set->index->location, "pointer index must be numeric");
                auto expectedValueType = specializePlaceholderType(targetType.pointeeType(), valueType);
                valueType = specializePlaceholderType(valueType, expectedValueType);
                if (!core::isImplicitlyConvertible(valueType, expectedValueType))
                    core::throwDiagnostic(set->value->location, "indexed pointer set expects " + core::toString(expectedValueType) + ", got " + core::toString(valueType));
                return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Void, ""};
            }

            if (targetType.isMap())
            {
                if (!core::isImplicitlyConvertible(indexType, targetType.mapKeyType()))
                    core::throwDiagnostic(set->index->location, "map key expects " + core::toString(targetType.mapKeyType()) + ", got " + core::toString(indexType));
                auto expectedValueType = specializePlaceholderType(targetType.mapValueType(), valueType);
                valueType = specializePlaceholderType(valueType, expectedValueType);
                if (!core::isImplicitlyConvertible(valueType, expectedValueType))
                    core::throwDiagnostic(set->value->location, "map value expects " + core::toString(expectedValueType) + ", got " + core::toString(valueType));
                return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Void, ""};
            }

            core::throwDiagnostic(set->location, "indexed set requires an array or map target");
        }
        if (auto *rem = dynamic_cast<ast::ArrayRemoveExpr *>(&expr))
        {
            const auto arrayType = analyzeExpr(*rem->array);
            if (!arrayType.isArray())
                core::throwDiagnostic(rem->location, "::rem requires a let array");
            core::throwDiagnostic(rem->location, fixedArrayUnsupportedBuiltinMessage("rem"));

            if (const auto *var = dynamic_cast<ast::VariableExpr *>(rem->array.get()))
            {
                if (!requireVariable(var->name, var->location).isMutable)
                    core::throwDiagnostic(rem->location, "::rem requires a mutable let array");
            }
            else if (const auto *member = dynamic_cast<ast::MemberExpr *>(rem->array.get()))
            {
                const auto objectType = analyzeExpr(*member->object);
                if (objectType.kind != core::BuiltinTypeKind::Class)
                    core::throwDiagnostic(rem->location, "::rem requires an array variable or mutable array field");

                const auto &klass = requireClass(objectType.name, member->location);
            emitClassWarningsHelper(klass, member->location, emittedAnnotationWarnings_);
                auto it = klass.fields.find(member->member);
                if (it == klass.fields.end())
                    core::throwDiagnostic(member->location, "unknown field: " + member->member);
                if (it->second.isPrivate && !canAccessPrivateMember(currentClass_, klass))
                    core::throwDiagnostic(member->location, "field '" + member->member + "' is private in type '" + klass.name + "'");
                if (!it->second.isMutable)
                    core::throwDiagnostic(member->location, "::rem requires a mutable array field");
            }
            else
            {
                core::throwDiagnostic(rem->location, "::rem currently requires an array variable or array field");
            }

            const auto indexType = analyzeExpr(*rem->index);
            if (!indexType.isNumeric())
                core::throwDiagnostic(rem->index->location, "::rem index must be numeric");

            return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Void, ""};
        }
        if (auto *pop = dynamic_cast<ast::ArrayPopExpr *>(&expr))
        {
            const auto arrayType = analyzeExpr(*pop->array);
            if (!arrayType.isArray())
                core::throwDiagnostic(pop->location, "::pop requires a let array");
            core::throwDiagnostic(pop->location, fixedArrayUnsupportedBuiltinMessage("pop"));

            if (const auto *var = dynamic_cast<ast::VariableExpr *>(pop->array.get()))
            {
                if (!requireVariable(var->name, var->location).isMutable)
                    core::throwDiagnostic(pop->location, "::pop requires a mutable let array");
            }
            else if (const auto *member = dynamic_cast<ast::MemberExpr *>(pop->array.get()))
            {
                const auto objectType = analyzeExpr(*member->object);
                if (objectType.kind != core::BuiltinTypeKind::Class)
                    core::throwDiagnostic(pop->location, "::pop requires an array variable or mutable array field");

                const auto &klass = requireClass(objectType.name, member->location);
            emitClassWarningsHelper(klass, member->location, emittedAnnotationWarnings_);
                auto it = klass.fields.find(member->member);
                if (it == klass.fields.end())
                    core::throwDiagnostic(member->location, "unknown field: " + member->member);
                if (it->second.isPrivate && !canAccessPrivateMember(currentClass_, klass))
                    core::throwDiagnostic(member->location, "field '" + member->member + "' is private in type '" + klass.name + "'");
                if (!it->second.isMutable)
                    core::throwDiagnostic(member->location, "::pop requires a mutable array field");
            }
            else
            {
                core::throwDiagnostic(pop->location, "::pop currently requires an array variable or array field");
            }

            return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Void, ""};
        }
        if (auto *member = dynamic_cast<ast::MemberExpr *>(&expr))
        {
            if (const auto *var = dynamic_cast<ast::VariableExpr *>(member->object.get()))
            {
                auto enumOwner = var->name;
                if (const auto resolvedEnum = resolveUsingEnumName(enumOwner, var->location); resolvedEnum)
                    enumOwner = *resolvedEnum;
                if (const auto enumIt = enums_.find(enumOwner); enumIt != enums_.end())
                {
                    if (!enumIt->second.items.contains(member->member))
                        core::throwDiagnostic(member->location, "unknown enum item: " + member->member);
                    return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Int, ""};
                }
                const std::string privateEnumKey = var->location.file + "::" + enumOwner;
                if (const auto privateEnumIt = privateEnums_.find(privateEnumKey); privateEnumIt != privateEnums_.end())
                {
                    if (!privateEnumIt->second.items.contains(member->member))
                        core::throwDiagnostic(member->location, "unknown enum item: " + member->member);
                    return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Int, ""};
                }
                for (const auto &[key, symbol] : privateEnums_)
                {
                    (void)key;
                    if (symbol.name == enumOwner && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, var->location))
                    {
                        if (!symbol.items.contains(member->member))
                            core::throwDiagnostic(member->location, "unknown enum item: " + member->member);
                        return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Int, ""};
                    }
                }
            }
            const auto objectType = analyzeExpr(*member->object);
            if (objectType.isString())
            {
                if (member->member == "buffer" || member->member == "data")
                {
                    core::TypeRef out{core::BuiltinTypeKind::Char, ""};
                    out.pointerDepth = 1;
                    return expr.inferredType = out;
                }
                if (member->member == "length" || member->member == "len")
                    return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Int, ""};
                core::throwDiagnostic(member->location, "unknown field: " + member->member);
            }
            if (objectType.kind != core::BuiltinTypeKind::Class)
                core::throwDiagnostic(member->location, "member access requires a type object");
            const auto &klass = requireClass(objectType.name, member->location);
            emitClassWarningsHelper(klass, member->location, emittedAnnotationWarnings_);
            auto it = klass.fields.find(member->member);
            if (it == klass.fields.end())
                core::throwDiagnostic(member->location, "unknown field: " + member->member);
            if (it->second.isPrivate && !canAccessPrivateMember(currentClass_, klass))
                core::throwDiagnostic(member->location, "field '" + member->member + "' is private in type '" + klass.name + "'");
            return expr.inferredType = specializeMemberTypeForObject(klass, objectType, it->second.type, member->location);
        }
        if (auto *method = dynamic_cast<ast::MethodCallExpr *>(&expr))
        {
            const auto objectType = analyzeExpr(*method->object);
            const auto ownerTypeName = [&]() -> std::string
            {
                if (objectType.kind == core::BuiltinTypeKind::Class)
                    return objectType.name;
                return core::toString(objectType);
            }();

            const auto ownerTemplateFamily = [&]() -> std::string
            {
                if (objectType.kind != core::BuiltinTypeKind::Class)
                    return std::string{};
                return canonicalClassFamilyName(objectType.name);
            }();

            const ast::TypeTemplateDecl *ownerTemplateDecl = nullptr;
            if (!ownerTemplateFamily.empty())
            {
                if (const auto it = typeTemplates_.find(ownerTemplateFamily); it != typeTemplates_.end() &&
                    canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, method->location))
                {
                    ownerTemplateDecl = it->second.decl;
                }
                else
                {
                    const std::string privateKey = method->location.file + "::" + ownerTemplateFamily;
                    if (const auto it = privateTypeTemplates_.find(privateKey); it != privateTypeTemplates_.end() &&
                        canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, method->location))
                    {
                        ownerTemplateDecl = it->second.decl;
                    }
                    else
                    {
                        for (const auto &[key, symbol] : typeTemplates_)
                        {
                            (void)key;
                            if (canonicalClassFamilyName(symbol.name) != ownerTemplateFamily)
                                continue;
                            if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, method->location))
                                continue;
                            ownerTemplateDecl = symbol.decl;
                            break;
                        }
                        if (ownerTemplateDecl == nullptr)
                        {
                            for (const auto &[key, symbol] : privateTypeTemplates_)
                            {
                                (void)key;
                                if (canonicalClassFamilyName(symbol.name) != ownerTemplateFamily)
                                    continue;
                                if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, method->location))
                                    continue;
                                ownerTemplateDecl = symbol.decl;
                                break;
                            }
                        }
                    }
                }
            }

            const auto specializeTemplateMemberType = [&](const core::TypeRef &memberType) -> core::TypeRef
            {
                if (ownerTemplateDecl == nullptr || objectType.genericArguments.empty())
                    return memberType;
                if (ownerTemplateDecl->templateParameters.size() != objectType.genericArguments.size())
                    return memberType;

                std::unordered_map<std::string, core::TypeRef> replacements;
                for (std::size_t i = 0; i < ownerTemplateDecl->templateParameters.size(); ++i)
                    replacements.emplace(ownerTemplateDecl->templateParameters[i], objectType.genericArguments[i]);
                auto specialized = cloneTypeWithTypeSubst(memberType, replacements);
                if (specialized.kind == core::BuiltinTypeKind::Class && !specialized.genericArguments.empty())
                    specialized.name = concretizeClassTypeName(specialized);
                return specialized;
            };

            std::vector<std::optional<core::TypeRef>> cachedMethodArgumentTypes(method->arguments.size());
            const auto methodArgumentType = [&](std::size_t index) -> core::TypeRef
            {
                if (index >= cachedMethodArgumentTypes.size())
                    return core::TypeRef{};
                if (!cachedMethodArgumentTypes[index].has_value())
                    cachedMethodArgumentTypes[index] = analyzeExpr(*method->arguments[index]);
                return *cachedMethodArgumentTypes[index];
            };

            const auto lookupClassLike = [&](const std::string &candidate) -> const ClassSymbol *
            {
                if (candidate.empty())
                    return nullptr;
                if (const auto local = resolveLocalClassName(candidate); local)
                {
                    const std::string localPrivateKey = method->location.file + "::" + *local;
                    if (const auto privateIt = privateClasses_.find(localPrivateKey); privateIt != privateClasses_.end())
                        return &privateIt->second;
                    if (const auto it = classes_.find(*local); it != classes_.end())
                        return &it->second;
                }
                const std::string privateKey = method->location.file + "::" + candidate;
                if (const auto privateIt = privateClasses_.find(privateKey); privateIt != privateClasses_.end())
                    return &privateIt->second;
                for (const auto &[key, symbol] : privateClasses_)
                {
                    (void)key;
                    if (symbol.name == candidate && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, method->location))
                        return &symbol;
                }
                if (const auto it = classes_.find(candidate); it != classes_.end())
                    return &it->second;
                return nullptr;
            };

            const ClassSymbol *klass = nullptr;
            if (objectType.kind == core::BuiltinTypeKind::Class)
            {
                auto objectLookupName = objectType.name;
                if (!objectType.genericArguments.empty())
                    objectLookupName = concretizeClassTypeName(objectType);
                klass = lookupClassLike(objectLookupName);
                if (klass == nullptr)
                    klass = lookupClassLike(objectType.name);
                if (klass == nullptr)
                    klass = lookupClassLike(canonicalClassFamilyName(objectType.name));
            }
            if (klass != nullptr)
                emitClassWarningsHelper(*klass, method->location, emittedAnnotationWarnings_);

            const auto canonicalizeMethodMatchType = [&](core::TypeRef type, const std::string &file) -> core::TypeRef
            {
                if (!file.empty())
                {
                    resolveUsingQualifiedType(type, file);
                    type = resolveAliasType(type, core::SourceLocation{file, method->location.line, method->location.column});
                }
                if (type.kind == core::BuiltinTypeKind::Class && !type.genericArguments.empty())
                    type.name = concretizeClassTypeName(type);
                return type;
            };

            const auto scoreResolvedArgumentMatch = [&](const core::TypeRef &actualType,
                                                        const core::TypeRef &expectedType,
                                                        const core::SourceLocation &argLocation,
                                                        const std::string &declFile) -> std::optional<int>
            {
                const auto actualCanonical = canonicalizeMethodMatchType(actualType, method->location.file);
                const auto expectedCanonical = canonicalizeMethodMatchType(expectedType, declFile.empty() ? method->location.file : declFile);
                const auto expectedAtCallSite = canonicalizeMethodMatchType(expectedType, method->location.file);

                if (!(isImplicitlyConvertibleInContext(actualCanonical, expectedCanonical, argLocation) ||
                      isImplicitlyConvertibleInContext(actualCanonical, expectedAtCallSite, argLocation)))
                    return std::nullopt;

                if (actualCanonical == expectedCanonical || actualCanonical == expectedAtCallSite)
                    return 32;
                if (core::isImplicitlyConvertible(actualCanonical, expectedCanonical) ||
                    core::isImplicitlyConvertible(actualCanonical, expectedAtCallSite))
                    return 8;
                if (hasImplicitAliasConversion(actualCanonical, expectedCanonical, argLocation) ||
                    hasImplicitAliasConversion(actualCanonical, expectedAtCallSite, argLocation))
                    return 6;
                if (hasImplicitFactoryConversion(actualCanonical, expectedCanonical, argLocation) ||
                    hasImplicitFactoryConversion(actualCanonical, expectedAtCallSite, argLocation))
                    return 4;
                return 1;
            };

            const ast::MemberFunctionDecl *resolvedMemberDecl = nullptr;
            if (objectType.kind == core::BuiltinTypeKind::Class)
            {
                std::string resolvedMemberName = method->method;
                if (resolvedMemberName == "init")
                {
                    const std::string ctorName = shortClassName(klass->name);
                    const auto [ctorBegin, ctorEnd] = klass->methodOverloads.equal_range(ctorName);
                    if (ctorBegin != ctorEnd)
                        resolvedMemberName = ctorName;
                }

                std::vector<const ast::MemberFunctionDecl *> candidates;
                if (klass != nullptr)
                {
                    const auto [begin, end] = klass->methodOverloads.equal_range(resolvedMemberName);
                    for (auto candidateIt = begin; candidateIt != end; ++candidateIt)
                        candidates.push_back(candidateIt->second);
                    if (candidates.empty())
                    {
                        if (const auto it = klass->methods.find(resolvedMemberName); it != klass->methods.end())
                            candidates.push_back(it->second);
                    }
                }
                if (candidates.empty() && ownerTemplateDecl != nullptr)
                {
                    for (const auto &templMethod : ownerTemplateDecl->methods)
                    {
                        if (templMethod.name == resolvedMemberName)
                            candidates.push_back(&templMethod);
                    }
                }
                if (candidates.empty() && !ownerTemplateFamily.empty())
                {
                    const auto appendClassMethodsForFamily = [&](const ClassSymbol &symbol)
                    {
                        if (canonicalClassFamilyName(symbol.name) != ownerTemplateFamily)
                            return;
                        if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, method->location))
                            return;
                        const auto [begin, end] = symbol.methodOverloads.equal_range(resolvedMemberName);
                        for (auto candidateIt = begin; candidateIt != end; ++candidateIt)
                            candidates.push_back(candidateIt->second);
                        if (begin == end)
                        {
                            if (const auto it = symbol.methods.find(resolvedMemberName); it != symbol.methods.end())
                                candidates.push_back(it->second);
                        }
                    };

                    for (const auto &[key, symbol] : classes_)
                    {
                        (void)key;
                        appendClassMethodsForFamily(symbol);
                    }
                    for (const auto &[key, symbol] : privateClasses_)
                    {
                        (void)key;
                        appendClassMethodsForFamily(symbol);
                    }

                    const auto appendTemplateMethodsForFamily = [&](const TypeTemplateSymbol &symbol)
                    {
                        if (canonicalClassFamilyName(symbol.name) != ownerTemplateFamily)
                            return;
                        if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, method->location))
                            return;
                        for (const auto &templMethod : symbol.decl->methods)
                        {
                            if (templMethod.name == resolvedMemberName)
                                candidates.push_back(&templMethod);
                        }
                    };

                    for (const auto &[key, symbol] : typeTemplates_)
                    {
                        (void)key;
                        appendTemplateMethodsForFamily(symbol);
                    }
                    for (const auto &[key, symbol] : privateTypeTemplates_)
                    {
                        (void)key;
                        appendTemplateMethodsForFamily(symbol);
                    }
                }

                const auto memberDeclaredPlaceholderPenalty = [&](const ast::MemberFunctionDecl *candidate) -> std::size_t
                {
                    if (candidate == nullptr || ownerTemplateDecl == nullptr)
                        return 0;
                    return parameterTemplatePlaceholderPenalty(candidate->parameters, ownerTemplateDecl->templateParameters);
                };

                const auto memberSpecializedSignatureKey = [&](const ast::MemberFunctionDecl *candidate) -> std::string
                {
                    if (candidate == nullptr)
                        return std::string{};

                    std::string key;
                    key.reserve(64);
                    key += candidate->name;
                    key += candidate->isStatic ? "[static](" : "[instance](";
                    for (std::size_t i = 0; i < candidate->parameters.size(); ++i)
                    {
                        if (i != 0)
                            key += ",";
                        if (candidate->parameters[i].isVariadic)
                        {
                            key += "...";
                            continue;
                        }
                        auto specialized = specializeTemplateMemberType(candidate->parameters[i].type);
                        specialized = canonicalizeMethodMatchType(specialized,
                                                                  candidate->location.file.empty() ? method->location.file : candidate->location.file);
                        key += core::toString(specialized);
                    }
                    key += ")";
                    return key;
                };

                if (candidates.size() > 1)
                {
                    std::unordered_map<std::string, std::size_t> bestIndexBySpecializedSignature;
                    std::unordered_map<std::string, std::size_t> bestPenaltyBySpecializedSignature;
                    std::vector<const ast::MemberFunctionDecl *> filtered;
                    filtered.reserve(candidates.size());

                    for (const auto *candidate : candidates)
                    {
                        const auto signatureKey = memberSpecializedSignatureKey(candidate);
                        if (signatureKey.empty())
                        {
                            filtered.push_back(candidate);
                            continue;
                        }

                        const auto penalty = memberDeclaredPlaceholderPenalty(candidate);
                        if (const auto existingIt = bestIndexBySpecializedSignature.find(signatureKey);
                            existingIt != bestIndexBySpecializedSignature.end())
                        {
                            const auto previousPenalty = bestPenaltyBySpecializedSignature.at(signatureKey);
                            if (penalty < previousPenalty)
                            {
                                filtered[existingIt->second] = candidate;
                                bestPenaltyBySpecializedSignature[signatureKey] = penalty;
                                continue;
                            }
                            if (penalty == previousPenalty)
                            {
                                filtered.push_back(candidate);
                                continue;
                            }
                            continue;
                        }

                        bestIndexBySpecializedSignature[signatureKey] = filtered.size();
                        bestPenaltyBySpecializedSignature[signatureKey] = penalty;
                        filtered.push_back(candidate);
                    }

                    candidates = std::move(filtered);
                }

                const auto scoreMemberCandidate = [&](const ast::MemberFunctionDecl *candidate) -> std::optional<int>
                {
                    if (candidate == nullptr || candidate->isStatic)
                        return std::nullopt;
                    if (candidate->isPrivate)
                    {
                        if (klass != nullptr)
                        {
                            if (!canAccessPrivateMember(currentClass_, *klass))
                                return std::nullopt;
                        }
                        else if (currentClass_ == nullptr || canonicalClassFamilyName(currentClass_->name) != ownerTemplateFamily)
                        {
                            return std::nullopt;
                        }
                    }

                    const bool variadic = !candidate->parameters.empty() && candidate->parameters.back().isVariadic;
                    const std::size_t fixedCount = variadic ? candidate->parameters.size() - 1 : candidate->parameters.size();
                    if ((!variadic && method->arguments.size() != candidate->parameters.size()) ||
                        (variadic && method->arguments.size() < fixedCount))
                        return std::nullopt;

                    int score = 0;
                    for (std::size_t i = 0; i < fixedCount; ++i)
                    {
                        auto actual = methodArgumentType(i);
                        auto expected = specializeTemplateMemberType(candidate->parameters[i].type);
                        expected = specializePlaceholderType(expected, actual);
                        actual = specializePlaceholderType(actual, expected);
                        const auto matchScore = scoreResolvedArgumentMatch(actual,
                                                                          expected,
                                                                          method->arguments[i]->location,
                                                                          candidate->location.file);
                        if (!matchScore)
                            return std::nullopt;
                        score += *matchScore;
                    }
                    if (variadic)
                    {
                        const auto variadicType = specializeTemplateMemberType(candidate->parameters.back().type);
                        for (std::size_t i = fixedCount; i < method->arguments.size(); ++i)
                        {
                            if (auto *forward = dynamic_cast<ast::VariadicForwardExpr *>(method->arguments[i].get()))
                            {
                                if (!hasVariadicStorage(scopes_, forward->name))
                                    return std::nullopt;
                                score += 1;
                                continue;
                            }
                            auto actual = methodArgumentType(i);
                            if (!variadicArgumentMatchesConstraint(variadicType, actual))
                                return std::nullopt;
                            score += 1;
                        }
                    }
                    return score;
                };

                const auto memberTemplatePenalty = [&](const ast::MemberFunctionDecl *candidate) -> std::size_t
                {
                    return memberDeclaredPlaceholderPenalty(candidate);
                };

                const auto memberRawSpecializationPenalty = [&](const ast::MemberFunctionDecl *candidate) -> std::size_t
                {
                    if (candidate == nullptr)
                        return std::numeric_limits<std::size_t>::max();

                    const bool variadic = !candidate->parameters.empty() && candidate->parameters.back().isVariadic;
                    const std::size_t fixedCount = variadic ? candidate->parameters.size() - 1 : candidate->parameters.size();
                    std::size_t penalty = 0;
                    for (std::size_t i = 0; i < fixedCount; ++i)
                    {
                        const auto actualCanonical = canonicalizeMethodMatchType(methodArgumentType(i), method->location.file);
                        const auto expectedCanonical = canonicalizeMethodMatchType(candidate->parameters[i].type,
                                                                                  candidate->location.file.empty() ? method->location.file : candidate->location.file);
                        const auto expectedAtCallSite = canonicalizeMethodMatchType(candidate->parameters[i].type, method->location.file);
                        if (actualCanonical != expectedCanonical && actualCanonical != expectedAtCallSite)
                            ++penalty;
                    }
                    return penalty;
                };

                int bestScore = std::numeric_limits<int>::min();
                std::size_t bestRawPenalty = std::numeric_limits<std::size_t>::max();
                std::size_t bestPenalty = std::numeric_limits<std::size_t>::max();
                bool ambiguous = false;
                for (const auto *candidate : candidates)
                {
                    const auto score = scoreMemberCandidate(candidate);
                    if (!score)
                        continue;
                    const auto rawPenalty = memberRawSpecializationPenalty(candidate);
                    const auto penalty = memberTemplatePenalty(candidate);
                    if (*score > bestScore || (*score == bestScore && (rawPenalty < bestRawPenalty || (rawPenalty == bestRawPenalty && penalty < bestPenalty))))
                    {
                        bestScore = *score;
                        bestRawPenalty = rawPenalty;
                        bestPenalty = penalty;
                        resolvedMemberDecl = candidate;
                        ambiguous = false;
                    }
                    else if (*score == bestScore && rawPenalty == bestRawPenalty && penalty == bestPenalty && resolvedMemberDecl != nullptr && resolvedMemberDecl != candidate)
                    {
                        ambiguous = true;
                    }
                }

                if (ambiguous)
                    core::throwDiagnostic(method->location, "ambiguous overloaded method call '" + resolvedMemberName + "'");
                if (resolvedMemberDecl != nullptr)
                {
                    method->method = resolvedMemberName;
                    method->resolvedOverloadKey = functionOverloadKey(resolvedMemberDecl->name, resolvedMemberDecl->parameters);
                }
            }

            if (resolvedMemberDecl == nullptr)
            {
                const std::string rawMethodName = method->method;
                std::string freeMethodName;
                std::string templatedFreeMethodName;
                if (hasTopLevelNamespaceSeparator(rawMethodName))
                {
                    freeMethodName = rawMethodName;
                    templatedFreeMethodName = rawMethodName;
                }
                else
                {
                    freeMethodName = ownerTypeName + "::" + rawMethodName;
                    std::string ownerTemplateName = ownerTypeName;
                    if (const auto angle = ownerTemplateName.find('<'); angle != std::string::npos)
                        ownerTemplateName = ownerTemplateName.substr(0, angle);
                    templatedFreeMethodName = ownerTemplateName + "::" + rawMethodName;
                }

                const auto resolveFreeMethod = [&]() -> const FunctionSymbol *
                {
                    std::vector<core::TypeRef> templateActualTypes;
                    templateActualTypes.reserve(method->arguments.size() + 1);
                    templateActualTypes.push_back(objectType);
                    for (auto &arg : method->arguments)
                        templateActualTypes.push_back(analyzeExpr(*arg));

                    const auto templateConversionCost = [&](const core::TypeRef &actualType,
                                                            const core::TypeRef &expectedType,
                                                            const core::TypeRef &expectedAtCallSite) -> int
                    {
                        const auto exactTypeCost = [&](const core::TypeRef &expected) -> int
                        {
                            if (actualType == expected)
                                return 0;
                            if (actualType.isNumeric() && expected.isNumeric())
                            {
                                if ((actualType.isFloat() || actualType.isDouble()) && (expected.isFloat() || expected.isDouble()))
                                    return 1;
                                if ((actualType.isFloat() || actualType.isDouble()) != (expected.isFloat() || expected.isDouble()))
                                    return 3;
                                if ((actualType.isLong() && expected.kind == core::BuiltinTypeKind::Int) ||
                                    (actualType.kind == core::BuiltinTypeKind::Int && expected.isLong()))
                                    return 1;
                                if (actualType.isUInt() != expected.isUInt())
                                    return 2;
                                return 1;
                            }
                            if (actualType.isArray() && expected.isPointer())
                                return 1;
                            if (hasImplicitAliasConversion(actualType, expected, method->location) ||
                                hasImplicitAliasConversion(actualType, expectedAtCallSite, method->location))
                                return 2;
                            if (hasImplicitFactoryConversion(actualType, expected, method->location) ||
                                hasImplicitFactoryConversion(actualType, expectedAtCallSite, method->location))
                                return 3;
                            if ((actualType.isPointer() && (expected.isInt() || expected.isUInt())) ||
                                (expected.isPointer() && (actualType.isInt() || actualType.isUInt())))
                                return 4;
                            if (actualType.kind == core::BuiltinTypeKind::Unknown || expected.kind == core::BuiltinTypeKind::Unknown)
                                return 6;
                            return 8;
                        };

                        return std::min(exactTypeCost(expectedType), exactTypeCost(expectedAtCallSite));
                    };

                    const auto pickTemplateDecl = [&](const auto &table,
                                                      const std::string &candidate,
                                                      const std::vector<core::TypeRef> &actualTypes,
                                                      const core::SourceLocation &location,
                                                      const std::optional<std::size_t> requiredTemplateCount) -> const ast::FunctionDecl *
                    {
                        if (candidate.empty())
                            return nullptr;

                        std::vector<const ast::FunctionDecl *> exact;
                        std::vector<const ast::FunctionDecl *> compatible;
                        std::unordered_map<const ast::FunctionDecl *, int> scores;
                        std::unordered_map<const ast::FunctionDecl *, std::size_t> rawPenalties;
                        std::unordered_map<const ast::FunctionDecl *, std::size_t> penalties;
                        std::unordered_set<const ast::FunctionDecl *> seenDecls;

                        std::vector<const ast::FunctionDecl *> templateDecls;
                        const auto appendEntries = [&](const std::string &key)
                        {
                            const auto [begin, end] = table.equal_range(key);
                            for (auto it = begin; it != end; ++it)
                            {
                                if (it->second != nullptr)
                                    templateDecls.push_back(it->second);
                            }
                        };
                        appendEntries(candidate);
                        const std::string privateCandidateKey = location.file + "::" + candidate;
                        if (privateCandidateKey != candidate)
                            appendEntries(privateCandidateKey);
                        for (const auto *decl : templateDecls)
                        {
                            if (decl == nullptr)
                                continue;
                            if (!seenDecls.insert(decl).second)
                                continue;
                            if (!canAccessFileScopedDeclaration(decl->isPrivate, decl->location.file, location))
                                continue;
                            if (requiredTemplateCount && decl->templateParameters.size() != *requiredTemplateCount)
                                continue;

                            const bool variadic = !decl->parameters.empty() && decl->parameters.back().isVariadic;
                            const std::size_t fixedCount = variadic ? decl->parameters.size() - 1 : decl->parameters.size();
                            if ((!variadic && actualTypes.size() != decl->parameters.size()) ||
                                (variadic && actualTypes.size() < fixedCount))
                                continue;

                            bool allExact = actualTypes.size() == fixedCount;
                            bool allCompatible = true;
                            int totalScore = variadic ? 16 : 0;
                            for (std::size_t i = 0; i < fixedCount; ++i)
                            {
                                auto actualCanonical = actualTypes[i];
                                auto expectedCanonical = specializePlaceholderType(decl->parameters[i].type, actualCanonical);
                                auto expectedAtCallSite = expectedCanonical;
                                actualCanonical = specializePlaceholderType(actualCanonical, expectedAtCallSite);
                                const bool exactMatch = (actualCanonical == expectedCanonical) || (actualCanonical == expectedAtCallSite);
                                if (!exactMatch)
                                    allExact = false;
                                if (!(isImplicitlyConvertibleInContext(actualCanonical, expectedCanonical, location) ||
                                      isImplicitlyConvertibleInContext(actualCanonical, expectedAtCallSite, location)))
                                {
                                    allCompatible = false;
                                    break;
                                }
                                totalScore += templateConversionCost(actualCanonical, expectedCanonical, expectedAtCallSite);
                            }
                            if (!allCompatible)
                                continue;
                            if (variadic)
                            {
                                const auto &variadicParameter = decl->parameters.back();
                                for (std::size_t i = fixedCount; i < actualTypes.size(); ++i)
                                {
                                    if (!variadicArgumentMatchesConstraint(variadicParameter.type, actualTypes[i]))
                                    {
                                        allCompatible = false;
                                        break;
                                    }
                                    totalScore += 1;
                                }
                                if (!allCompatible)
                                    continue;
                            }

                            if (allExact)
                                exact.push_back(decl);
                            compatible.push_back(decl);
                            scores[decl] = totalScore;

                            std::size_t rawPenalty = 0;
                            for (std::size_t i = 0; i < fixedCount; ++i)
                            {
                                const auto actualCanonical = canonicalizeMethodMatchType(actualTypes[i], location.file);
                                const auto expectedCanonical = canonicalizeMethodMatchType(decl->parameters[i].type,
                                                                                          decl->location.file.empty() ? location.file : decl->location.file);
                                const auto expectedAtCallSite = canonicalizeMethodMatchType(decl->parameters[i].type, location.file);
                                if (actualCanonical != expectedCanonical && actualCanonical != expectedAtCallSite)
                                    ++rawPenalty;
                            }
                            rawPenalties[decl] = rawPenalty;
                            penalties[decl] = parameterTemplatePlaceholderPenalty(decl->parameters, decl->templateParameters);
                        }

                        const auto pickMostSpecificTemplateDecl = [&](const std::vector<const ast::FunctionDecl *> &pool) -> const ast::FunctionDecl *
                        {
                            const ast::FunctionDecl *best = nullptr;
                            std::size_t bestRawPenalty = std::numeric_limits<std::size_t>::max();
                            std::size_t bestPenalty = std::numeric_limits<std::size_t>::max();
                            bool tied = false;
                            for (const auto *decl : pool)
                            {
                                const auto rawPenalty = rawPenalties.contains(decl) ? rawPenalties.at(decl) : 0;
                                const auto penalty = penalties.contains(decl) ? penalties.at(decl) : 0;
                                if (best == nullptr || rawPenalty < bestRawPenalty || (rawPenalty == bestRawPenalty && penalty < bestPenalty))
                                {
                                    best = decl;
                                    bestRawPenalty = rawPenalty;
                                    bestPenalty = penalty;
                                    tied = false;
                                }
                                else if (rawPenalty == bestRawPenalty && penalty == bestPenalty)
                                {
                                    tied = true;
                                }
                            }
                            return tied ? nullptr : best;
                        };

                        if (exact.size() == 1)
                            return exact.front();
                        if (exact.size() > 1)
                        {
                            if (const auto *best = pickMostSpecificTemplateDecl(exact))
                                return best;
                            core::throwDiagnostic(location, "ambiguous overloaded function template: " + candidate);
                        }
                        if (compatible.size() == 1)
                            return compatible.front();
                        if (compatible.size() > 1)
                        {
                            const ast::FunctionDecl *best = nullptr;
                            int bestScore = 0;
                            std::size_t bestRawPenalty = std::numeric_limits<std::size_t>::max();
                            std::size_t bestPenalty = std::numeric_limits<std::size_t>::max();
                            bool tied = false;
                            for (const auto *decl : compatible)
                            {
                                const int score = scores.contains(decl) ? scores.at(decl) : 1000000;
                                const auto rawPenalty = rawPenalties.contains(decl) ? rawPenalties.at(decl) : 0;
                                const auto penalty = penalties.contains(decl) ? penalties.at(decl) : 0;
                                if (best == nullptr || score < bestScore || (score == bestScore && (rawPenalty < bestRawPenalty || (rawPenalty == bestRawPenalty && penalty < bestPenalty))))
                                {
                                    best = decl;
                                    bestScore = score;
                                    bestRawPenalty = rawPenalty;
                                    bestPenalty = penalty;
                                    tied = false;
                                }
                                else if (score == bestScore && rawPenalty == bestRawPenalty && penalty == bestPenalty)
                                {
                                    tied = true;
                                }
                            }
                            if (!tied && best != nullptr)
                                return best;
                            core::throwDiagnostic(location, "ambiguous overloaded function template: " + candidate);
                        }
                        return nullptr;
                    };

                    auto instantiateImplicitStructMethod = [&](const ast::FunctionDecl &templ) -> const FunctionSymbol *
                    {
                        TemplateInstantiationState state;
                        const auto specializedName = instantiateImplicitStructRefFunction(*const_cast<ast::Program *>(currentProgram_), templ, templateActualTypes, state, method->location);
                        for (auto &decl : state.generatedDeclarations)
                        {
                            auto *generated = dynamic_cast<ast::FunctionDecl *>(decl.get());
                            if (generated == nullptr)
                                continue;
                            if (functions_.contains(functionOverloadKey(generated->name, generated->parameters)))
                                continue;
                            functions_[functionOverloadKey(generated->name, generated->parameters)] = FunctionSymbol{generated->name, generated->parameters, generated->returnType, false, generated->isPrivate, generated->location.file, hasAnnotation(generated->annotations, "Deprecated"), hasAnnotation(generated->annotations, "Unsafe"), annotationWarningMessage(generated->annotations, enabledWarnings_), annotationUseWarnings(generated->name, generated->annotations, enabledWarnings_), generated, functionOverloadKey(generated->name, generated->parameters)};
                            analyzeFunction(*generated);
                            generatedLocalFunctionDecls_.push_back(std::move(decl));
                        }
                        method->method = specializedName;
                        return &requireFunction(specializedName, method->location);
                    };

                    auto instantiateDeferredAnyMethod = [&](const ast::FunctionDecl &templ) -> const FunctionSymbol *
                    {
                        TemplateInstantiationState state;
                        const auto specializedName = instantiateDeferredAnyFunction(*const_cast<ast::Program *>(currentProgram_), templ, templateActualTypes, state, method->location);
                        for (auto &decl : state.generatedDeclarations)
                        {
                            auto *generated = dynamic_cast<ast::FunctionDecl *>(decl.get());
                            if (generated == nullptr)
                                continue;
                            if (functions_.contains(functionOverloadKey(generated->name, generated->parameters)))
                                continue;
                            functions_[functionOverloadKey(generated->name, generated->parameters)] = FunctionSymbol{generated->name, generated->parameters, generated->returnType, false, generated->isPrivate, generated->location.file, hasAnnotation(generated->annotations, "Deprecated"), hasAnnotation(generated->annotations, "Unsafe"), annotationWarningMessage(generated->annotations, enabledWarnings_), annotationUseWarnings(generated->name, generated->annotations, enabledWarnings_), generated, functionOverloadKey(generated->name, generated->parameters)};
                            analyzeFunction(*generated);
                            generatedLocalFunctionDecls_.push_back(std::move(decl));
                        }
                        method->method = specializedName;
                        return &requireFunction(specializedName, method->location);
                    };

                    auto instantiateGenericMethod = [&](const ast::FunctionDecl &templ) -> const FunctionSymbol *
                    {
                        if (templ.templateParameters.size() != objectType.genericArguments.size())
                            return nullptr;
                        TemplateInstantiationState state;
                        const auto specializedName = instantiateTemplateFunction(*const_cast<ast::Program *>(currentProgram_), templ, objectType.genericArguments, state, method->location);
                        for (auto &decl : state.generatedDeclarations)
                        {
                            auto *generated = dynamic_cast<ast::FunctionDecl *>(decl.get());
                            if (generated == nullptr)
                                continue;
                            if (functions_.contains(functionOverloadKey(generated->name, generated->parameters)))
                                continue;
                            functions_[functionOverloadKey(generated->name, generated->parameters)] = FunctionSymbol{generated->name, generated->parameters, generated->returnType, false, generated->isPrivate, generated->location.file, hasAnnotation(generated->annotations, "Deprecated"), hasAnnotation(generated->annotations, "Unsafe"), annotationWarningMessage(generated->annotations, enabledWarnings_), annotationUseWarnings(generated->name, generated->annotations, enabledWarnings_), generated, functionOverloadKey(generated->name, generated->parameters)};
                            analyzeFunction(*generated);
                            generatedLocalFunctionDecls_.push_back(std::move(decl));
                        }
                        method->method = specializedName;
                        return &requireFunction(specializedName, method->location);
                    };

                    const auto tryTemplateCandidate = [&](const std::string &candidate) -> const FunctionSymbol *
                    {
                        if (const auto *templ = pickTemplateDecl(implicitStructFunctionTemplates_, candidate, templateActualTypes, method->location, std::nullopt))
                            return instantiateImplicitStructMethod(*templ);
                        if (const auto *templ = pickTemplateDecl(deferredAnyFunctionTemplates_, candidate, templateActualTypes, method->location, std::nullopt))
                            return instantiateDeferredAnyMethod(*templ);
                        if (const auto *templ = pickTemplateDecl(functionTemplates_, candidate, templateActualTypes, method->location, objectType.genericArguments.size()))
                            return instantiateGenericMethod(*templ);
                        if (const auto *templ = pickTemplateDecl(privateFunctionTemplates_, candidate, templateActualTypes, method->location, objectType.genericArguments.size()))
                            return instantiateGenericMethod(*templ);
                        return nullptr;
                    };

                    if (const auto *templated = tryTemplateCandidate(templatedFreeMethodName))
                        return templated;
                    if (templatedFreeMethodName != freeMethodName)
                        if (const auto *templated = tryTemplateCandidate(freeMethodName))
                            return templated;

                    const auto isAddressableMethodObject = [&]() -> bool
                    {
                        const ast::Expr *objectExpr = method->object.get();
                        while (const auto *paren = dynamic_cast<const ast::ParenExpr *>(objectExpr))
                            objectExpr = paren->operand.get();
                        return dynamic_cast<const ast::VariableExpr *>(objectExpr) != nullptr ||
                               dynamic_cast<const ast::MemberExpr *>(objectExpr) != nullptr ||
                               dynamic_cast<const ast::IndexExpr *>(objectExpr) != nullptr;
                    };

                    const auto normalizeExpectedSelfType = [&](core::TypeRef expectedSelfType) -> core::TypeRef
                    {
                        expectedSelfType = specializePlaceholderType(expectedSelfType, objectType);
                        if (objectType.kind == core::BuiltinTypeKind::Class &&
                            expectedSelfType.kind == core::BuiltinTypeKind::Class &&
                            canonicalClassFamilyName(expectedSelfType.name) == canonicalClassFamilyName(objectType.name))
                        {
                            expectedSelfType = objectType;
                            expectedSelfType.structRef = true;
                        }
                        else if (expectedSelfType.isPointer())
                        {
                            const auto pointee = expectedSelfType.pointeeType();
                            if (objectType.kind == core::BuiltinTypeKind::Class &&
                                pointee.kind == core::BuiltinTypeKind::Class &&
                                canonicalClassFamilyName(pointee.name) == canonicalClassFamilyName(objectType.name))
                            {
                                auto specializedPointee = objectType;
                                specializedPointee.structRef = pointee.structRef || objectType.structRef;
                                expectedSelfType = specializedPointee;
                                ++expectedSelfType.pointerDepth;
                            }
                        }
                        return expectedSelfType;
                    };

                    const auto selfMatchesExpected = [&](const core::TypeRef &expectedSelfType,
                                                         const std::string &declFile) -> std::optional<int>
                    {
                        const auto objectCanonical = canonicalizeMethodMatchType(objectType, method->location.file);
                        const auto expectedCanonical = canonicalizeMethodMatchType(expectedSelfType, declFile.empty() ? method->location.file : declFile);
                        const auto expectedAtCallSite = canonicalizeMethodMatchType(expectedSelfType, method->location.file);

                        if (isImplicitlyConvertibleInContext(objectCanonical, expectedCanonical, method->location) ||
                            isImplicitlyConvertibleInContext(objectCanonical, expectedAtCallSite, method->location))
                        {
                            if (objectCanonical == expectedCanonical || objectCanonical == expectedAtCallSite)
                                return 96;
                            return 48;
                        }

                        if (expectedCanonical.isPointer() || expectedAtCallSite.isPointer())
                        {
                            const auto effectiveExpected = expectedCanonical.isPointer() ? expectedCanonical : expectedAtCallSite;
                            const auto pointee = effectiveExpected.pointeeType();
                            const bool objectAlreadyPointerLike = objectCanonical.isPointer() || objectCanonical.isString();
                            const bool pointeeMatch =
                                objectCanonical == pointee ||
                                core::isImplicitlyConvertible(objectCanonical, pointee) ||
                                (objectCanonical.kind == core::BuiltinTypeKind::Class && pointee.kind == core::BuiltinTypeKind::Class &&
                                 canonicalClassFamilyName(objectCanonical.name) == canonicalClassFamilyName(pointee.name));
                            if (!objectAlreadyPointerLike && isAddressableMethodObject() && pointeeMatch)
                                return objectCanonical == pointee ? 128 : 80;
                            if (objectAlreadyPointerLike &&
                                (isImplicitlyConvertibleInContext(objectCanonical, effectiveExpected, method->location) ||
                                 core::isImplicitlyConvertible(objectCanonical, effectiveExpected)))
                                return objectCanonical == effectiveExpected ? 96 : 48;
                            return std::nullopt;
                        }

                        if (objectCanonical.kind == core::BuiltinTypeKind::Class)
                        {
                            const auto effectiveExpected = expectedCanonical.kind == core::BuiltinTypeKind::Class ? expectedCanonical : expectedAtCallSite;
                            if (effectiveExpected.structRef && effectiveExpected.kind == core::BuiltinTypeKind::Class &&
                                canonicalClassFamilyName(effectiveExpected.name) == canonicalClassFamilyName(objectCanonical.name))
                                return 112;
                        }

                        return std::nullopt;
                    };

                    const auto scoreFreeMethodCandidate = [&](const FunctionSymbol &function) -> std::optional<int>
                    {
                        if (function.parameters.empty())
                            return std::nullopt;

                        auto expectedSelfType = normalizeExpectedSelfType(function.parameters.front().type);
                        auto selfScore = selfMatchesExpected(expectedSelfType, function.sourceFile);
                        if (!selfScore)
                            return std::nullopt;

                        const bool variadic = !function.parameters.empty() && function.parameters.back().isVariadic;
                        const std::size_t totalFixedCount = variadic ? function.parameters.size() - 1 : function.parameters.size();
                        const std::size_t fixedCount = totalFixedCount == 0 ? 0 : totalFixedCount - 1;
                        if ((!variadic && method->arguments.size() != fixedCount) || (variadic && method->arguments.size() < fixedCount))
                            return std::nullopt;

                        int score = *selfScore;
                        for (std::size_t i = 0; i < fixedCount; ++i)
                        {
                            auto actual = methodArgumentType(i);
                            auto expected = function.parameters[i + 1].type;
                            expected = specializePlaceholderType(expected, actual);
                            actual = specializePlaceholderType(actual, expected);
                            const auto matchScore = scoreResolvedArgumentMatch(actual,
                                                                              expected,
                                                                              method->arguments[i]->location,
                                                                              function.sourceFile);
                            if (!matchScore)
                                return std::nullopt;
                            score += *matchScore;
                        }

                        if (variadic)
                        {
                            const auto &variadicType = function.parameters.back().type;
                            for (std::size_t i = fixedCount; i < method->arguments.size(); ++i)
                            {
                                if (auto *forward = dynamic_cast<ast::VariadicForwardExpr *>(method->arguments[i].get()))
                                {
                                    if (!hasVariadicStorage(scopes_, forward->name))
                                        return std::nullopt;
                                    score += 1;
                                    continue;
                                }
                                auto actual = methodArgumentType(i);
                                if (!variadicArgumentMatchesConstraint(variadicType, actual))
                                    return std::nullopt;
                                score += 1;
                            }
                        }

                        return score;
                    };

                    const auto collectNamedFunctions = [&](const std::string &candidate) -> std::vector<const FunctionSymbol *>
                    {
                        std::vector<const FunctionSymbol *> out;
                        std::unordered_set<std::string> seen;
                        if (candidate.empty())
                            return out;
                        const auto probes = functionNameCandidates(candidate);
                        const auto consider = [&](const FunctionSymbol &symbol)
                        {
                            if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, method->location))
                                return;
                            bool matched = false;
                            for (const auto &probe : probes)
                            {
                                if (functionSymbolMatchesProbe(symbol, probe))
                                {
                                    matched = true;
                                    break;
                                }
                            }
                            if (!matched)
                                return;
                            const std::string identity = !symbol.overloadKey.empty() ? symbol.overloadKey : symbol.name;
                            if (!seen.insert(identity).second)
                                return;
                            out.push_back(&symbol);
                        };
                        for (const auto &[key, symbol] : privateFunctions_)
                        {
                            (void)key;
                            consider(symbol);
                        }
                        for (const auto &[key, symbol] : functions_)
                        {
                            (void)key;
                            consider(symbol);
                        }
                        return out;
                    };

                    const auto collectLeafMethodFallbacks = [&](const std::string &leafMethodName) -> std::vector<const FunctionSymbol *>
                    {
                        std::vector<const FunctionSymbol *> out;
                        std::unordered_set<std::string> seen;
                        if (leafMethodName.empty())
                            return out;

                        const auto consider = [&](const FunctionSymbol &symbol)
                        {
                            if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, method->location))
                                return;
                            const auto split = findLastTopLevelNamespaceSeparator(symbol.name);
                            const std::string symbolLeaf = split == std::string::npos ? symbol.name : symbol.name.substr(split + 2);
                            if (symbolLeaf != leafMethodName)
                                return;
                            if (symbol.parameters.empty())
                                return;
                            const std::string identity = !symbol.overloadKey.empty() ? symbol.overloadKey : symbol.name;
                            if (!seen.insert(identity).second)
                                return;
                            out.push_back(&symbol);
                        };

                        for (const auto &[key, symbol] : privateFunctions_)
                        {
                            (void)key;
                            consider(symbol);
                        }
                        for (const auto &[key, symbol] : functions_)
                        {
                            (void)key;
                            consider(symbol);
                        }
                        return out;
                    };

                    const auto pickBestNamedFunction = [&](const std::vector<const FunctionSymbol *> &candidates) -> const FunctionSymbol *
                    {
                        const auto functionTemplatePenalty = [&](const FunctionSymbol *candidate) -> std::size_t
                        {
                            if (candidate == nullptr || candidate->decl == nullptr)
                                return 0;
                            return parameterTemplatePlaceholderPenalty(candidate->parameters, candidate->decl->templateParameters);
                        };

                        const auto functionRawSpecializationPenalty = [&](const FunctionSymbol *candidate) -> std::size_t
                        {
                            if (candidate == nullptr || candidate->parameters.empty())
                                return std::numeric_limits<std::size_t>::max();

                            const bool variadic = !candidate->parameters.empty() && candidate->parameters.back().isVariadic;
                            const std::size_t totalFixedCount = variadic ? candidate->parameters.size() - 1 : candidate->parameters.size();
                            const std::size_t fixedCount = totalFixedCount == 0 ? 0 : totalFixedCount - 1;
                            std::size_t penalty = 0;
                            for (std::size_t i = 0; i < fixedCount; ++i)
                            {
                                const auto actualCanonical = canonicalizeMethodMatchType(methodArgumentType(i), method->location.file);
                                const auto expectedCanonical = canonicalizeMethodMatchType(candidate->parameters[i + 1].type,
                                                                                          candidate->sourceFile.empty() ? method->location.file : candidate->sourceFile);
                                const auto expectedAtCallSite = canonicalizeMethodMatchType(candidate->parameters[i + 1].type, method->location.file);
                                if (actualCanonical != expectedCanonical && actualCanonical != expectedAtCallSite)
                                    ++penalty;
                            }
                            return penalty;
                        };

                        const FunctionSymbol *best = nullptr;
                        int bestScore = std::numeric_limits<int>::min();
                        std::size_t bestRawPenalty = std::numeric_limits<std::size_t>::max();
                        std::size_t bestPenalty = std::numeric_limits<std::size_t>::max();
                        bool ambiguous = false;
                        for (const auto *candidate : candidates)
                        {
                            if (candidate == nullptr)
                                continue;
                            const auto score = scoreFreeMethodCandidate(*candidate);
                            if (!score)
                                continue;
                            const auto rawPenalty = functionRawSpecializationPenalty(candidate);
                            const auto penalty = functionTemplatePenalty(candidate);
                            if (*score > bestScore || (*score == bestScore && (rawPenalty < bestRawPenalty || (rawPenalty == bestRawPenalty && penalty < bestPenalty))))
                            {
                                bestScore = *score;
                                bestRawPenalty = rawPenalty;
                                bestPenalty = penalty;
                                best = candidate;
                                ambiguous = false;
                            }
                            else if (*score == bestScore && rawPenalty == bestRawPenalty && penalty == bestPenalty && best != nullptr && best != candidate)
                            {
                                ambiguous = true;
                            }
                        }
                        if (ambiguous)
                            core::throwDiagnostic(method->location, "ambiguous overloaded method call '" + rawMethodName + "'");
                        return best;
                    };

                    std::vector<core::TypeRef> explicitCallTypes;
                    explicitCallTypes.reserve(method->arguments.size() + 1);
                    explicitCallTypes.push_back(objectType);
                    for (std::size_t i = 0; i < method->arguments.size(); ++i)
                        explicitCallTypes.push_back(methodArgumentType(i));

                    const auto collectFreeMethodCandidates = [&]() -> std::vector<const FunctionSymbol *>
                    {
                        std::vector<const FunctionSymbol *> out;
                        std::unordered_set<std::string> seen;

                        const auto appendCandidates = [&](const std::string &candidate)
                        {
                            if (candidate.empty())
                                return;
                            for (const auto *symbol : collectNamedFunctions(candidate))
                            {
                                if (symbol == nullptr)
                                    continue;
                                const std::string identity = !symbol->overloadKey.empty() ? symbol->overloadKey : symbol->name;
                                if (!seen.insert(identity).second)
                                    continue;
                                out.push_back(symbol);
                            }
                        };

                        const auto appendLeafFallbacks = [&](const std::string &leafMethodName)
                        {
                            if (leafMethodName.empty())
                                return;
                            for (const auto *symbol : collectLeafMethodFallbacks(leafMethodName))
                            {
                                if (symbol == nullptr)
                                    continue;
                                const std::string identity = !symbol->overloadKey.empty() ? symbol->overloadKey : symbol->name;
                                if (!seen.insert(identity).second)
                                    continue;
                                out.push_back(symbol);
                            }
                        };

                        appendCandidates(freeMethodName);
                        if (templatedFreeMethodName != freeMethodName)
                            appendCandidates(templatedFreeMethodName);
                        if (const auto resolved = resolveUsingFunctionName(freeMethodName, method->location); resolved)
                            appendCandidates(*resolved);
                        if (templatedFreeMethodName != freeMethodName)
                        {
                            if (const auto resolved = resolveUsingFunctionName(templatedFreeMethodName, method->location); resolved)
                                appendCandidates(*resolved);
                        }

                        if (out.empty() && !rawMethodName.empty())
                            appendLeafFallbacks(rawMethodName);

                        return out;
                    };

                    const auto candidates = collectFreeMethodCandidates();
                    if (const auto *fn = pickBestNamedFunction(candidates))
                        return fn;

                    if (!candidates.empty())
                    {
                        const auto tryCentralResolver = [&](const std::string &candidateName) -> const FunctionSymbol *
                        {
                            if (candidateName.empty())
                                return nullptr;
                            try
                            {
                                return &requireFunction(candidateName, explicitCallTypes, method->location);
                            }
                            catch (const core::DiagnosticError &)
                            {
                                return nullptr;
                            }
                        };

                        if (const auto *resolved = tryCentralResolver(freeMethodName))
                            return resolved;
                        if (templatedFreeMethodName != freeMethodName)
                        {
                            if (const auto *resolved = tryCentralResolver(templatedFreeMethodName))
                                return resolved;
                        }

                        core::throwDiagnostic(method->location, "no overload matches function: " + freeMethodName);
                    }

                    core::throwDiagnostic(method->location, "unknown property function: " + freeMethodName);
                };

                const auto &function = *resolveFreeMethod();
                method->method = function.name;
                method->resolvedOverloadKey = function.overloadKey;
                emitFunctionWarnings(method->location, function.name, function.deprecated, function.unsafe, function.customWarning, function.extraUseWarnings);

                if (function.parameters.empty())
                    core::throwDiagnostic(method->location, "method sugar requires '" + freeMethodName + "' to take self as its first parameter");

                auto expectedSelfType = function.parameters.front().type;
                expectedSelfType = specializePlaceholderType(expectedSelfType, objectType);
                if (objectType.kind == core::BuiltinTypeKind::Class &&
                    expectedSelfType.kind == core::BuiltinTypeKind::Class &&
                    canonicalClassFamilyName(expectedSelfType.name) == canonicalClassFamilyName(objectType.name))
                {
                    expectedSelfType = objectType;
                    expectedSelfType.structRef = true;
                }
                else if (expectedSelfType.isPointer())
                {
                    const auto pointee = expectedSelfType.pointeeType();
                    if (objectType.kind == core::BuiltinTypeKind::Class &&
                        pointee.kind == core::BuiltinTypeKind::Class &&
                        canonicalClassFamilyName(pointee.name) == canonicalClassFamilyName(objectType.name))
                    {
                        auto specializedPointee = objectType;
                        specializedPointee.structRef = pointee.structRef || objectType.structRef;
                        expectedSelfType = specializedPointee;
                        ++expectedSelfType.pointerDepth;
                    }
                }
                const auto acceptsSelf = [&](const core::TypeRef &expected) -> bool
                {
                    if (core::isImplicitlyConvertible(objectType, expected))
                    {
                        if (!expected.isPointer() || objectType.isPointer() || objectType.isString())
                            return true;
                    }
                    if (expected.isPointer())
                    {
                        const auto pointee = expected.pointeeType();
                        const ast::Expr *addressableExpr = method->object.get();
                        while (const auto *paren = dynamic_cast<const ast::ParenExpr *>(addressableExpr))
                            addressableExpr = paren->operand.get();
                        const bool addressableObject =
                            dynamic_cast<const ast::VariableExpr *>(addressableExpr) != nullptr ||
                            dynamic_cast<const ast::MemberExpr *>(addressableExpr) != nullptr ||
                            dynamic_cast<const ast::IndexExpr *>(addressableExpr) != nullptr;
                        if (addressableObject &&
                            (objectType == pointee ||
                             core::isImplicitlyConvertible(objectType, pointee) ||
                             (objectType.kind == core::BuiltinTypeKind::Class && pointee.kind == core::BuiltinTypeKind::Class &&
                              canonicalClassFamilyName(pointee.name) == canonicalClassFamilyName(objectType.name))))
                            return true;
                    }
                    if (objectType.kind == core::BuiltinTypeKind::Class)
                    {
                        if (expected.structRef && expected.kind == core::BuiltinTypeKind::Class && canonicalClassFamilyName(expected.name) == canonicalClassFamilyName(objectType.name))
                            return true;
                        if (expected.isPointer())
                        {
                            const auto pointee = expected.pointeeType();
                            if (pointee.kind == core::BuiltinTypeKind::Class && canonicalClassFamilyName(pointee.name) == canonicalClassFamilyName(objectType.name))
                                return true;
                        }
                    }
                    return false;
                };

                if (!acceptsSelf(expectedSelfType))
                    core::throwDiagnostic(method->location, "method sugar for '" + function.name + "' expects self of type " + core::toString(expectedSelfType) + ", got " + core::toString(objectType));

                const bool variadic = !function.parameters.empty() && function.parameters.back().isVariadic;
                const std::size_t totalFixedCount = variadic ? function.parameters.size() - 1 : function.parameters.size();
                const std::size_t fixedCount = totalFixedCount == 0 ? 0 : totalFixedCount - 1;
                std::size_t variadicForwardIndex = static_cast<std::size_t>(-1);
                if ((!variadic && method->arguments.size() != fixedCount) || (variadic && method->arguments.size() < fixedCount))
                    core::throwDiagnostic(method->location, "wrong number of arguments in call to method '" + method->method + "'");
                for (std::size_t i = fixedCount; i < method->arguments.size(); ++i)
                {
                    if (auto *forward = dynamic_cast<ast::VariadicForwardExpr *>(method->arguments[i].get()))
                    {
                        if (!variadic)
                            core::throwDiagnostic(forward->location, "'(" + forward->name + ")' can only be passed to a variadic method");
                        if (variadicForwardIndex != static_cast<std::size_t>(-1))
                            core::throwDiagnostic(forward->location, "only one variadic forward argument is allowed per call");
                        if (i != fixedCount || method->arguments.size() != fixedCount + 1)
                            core::throwDiagnostic(forward->location, "variadic forward '(...)' must be the only variadic tail argument in the call");
                        if (!hasVariadicStorage(scopes_, forward->name))
                            core::throwDiagnostic(forward->location, "'(" + forward->name + ")' requires a variadic parameter in scope");
                        variadicForwardIndex = i;
                    }
                }
                for (std::size_t i = 0; i < fixedCount; ++i)
                {
                    auto actual = methodArgumentType(i);
                    auto expected = function.parameters[i + 1].type;
                    expected = specializePlaceholderType(expected, actual);
                    actual = specializePlaceholderType(actual, expected);
                    if (!isImplicitlyConvertibleInContext(actual, expected, method->arguments[i]->location))
                        core::throwDiagnostic(method->arguments[i]->location, "argument " + std::to_string(i + 1) + " of method '" + function.name + "' expects " + core::toString(expected) + ", got " + core::toString(actual));
                }
                const ast::Parameter *variadicParameter = variadic ? &function.parameters.back() : nullptr;
                for (std::size_t i = fixedCount; i < method->arguments.size(); ++i)
                {
                    if (i == variadicForwardIndex)
                        continue;
                    auto actual = methodArgumentType(i);
                    if (variadicParameter != nullptr && !variadicArgumentMatchesConstraint(variadicParameter->type, actual))
                        core::throwDiagnostic(method->arguments[i]->location, "variadic argument " + std::to_string(i - fixedCount + 1) + " of method '" + function.name + "' expects " + core::toString(variadicParameter->type) + ", got " + core::toString(actual));
                }
                method->returnsSelf = function.decl != nullptr && function.decl->returnsSelf;
                return expr.inferredType = function.returnType;
            }

            const auto *decl = resolvedMemberDecl;
            if (decl->isStatic)
                core::throwDiagnostic(method->location, "static method '" + method->method + "' must be called with '::'");
            if (decl->isPrivate)
            {
                if (klass != nullptr)
                {
                    if (!canAccessPrivateMember(currentClass_, *klass))
                        core::throwDiagnostic(method->location, "method '" + method->method + "' is private in type '" + klass->name + "'");
                }
                else if (currentClass_ == nullptr || canonicalClassFamilyName(currentClass_->name) != ownerTemplateFamily)
                {
                    core::throwDiagnostic(method->location, "method '" + method->method + "' is private in type '" + ownerTemplateFamily + "'");
                }
            }
            emitFunctionWarnings(method->location, method->method, hasAnnotation(decl->annotations, "Deprecated"), hasAnnotation(decl->annotations, "Unsafe"), annotationWarningMessage(decl->annotations, enabledWarnings_), {}, &decl->annotations, &enabledWarnings_);
            const bool variadic = !decl->parameters.empty() && decl->parameters.back().isVariadic;
            const std::size_t fixedCount = variadic ? decl->parameters.size() - 1 : decl->parameters.size();
            std::size_t variadicForwardIndex = static_cast<std::size_t>(-1);
            if ((!variadic && method->arguments.size() != decl->parameters.size()) || (variadic && method->arguments.size() < fixedCount))
                core::throwDiagnostic(method->location, "wrong number of arguments in call to method '" + method->method + "'");
            for (std::size_t i = fixedCount; i < method->arguments.size(); ++i)
            {
                if (auto *forward = dynamic_cast<ast::VariadicForwardExpr *>(method->arguments[i].get()))
                {
                    if (!variadic)
                        core::throwDiagnostic(forward->location, "'(" + forward->name + ")' can only be passed to a variadic method");
                    if (variadicForwardIndex != static_cast<std::size_t>(-1))
                        core::throwDiagnostic(forward->location, "only one variadic forward argument is allowed per call");
                    if (i != fixedCount || method->arguments.size() != fixedCount + 1)
                        core::throwDiagnostic(forward->location, "variadic forward '(...)' must be the only variadic tail argument in the call");
                    if (!hasVariadicStorage(scopes_, forward->name))
                        core::throwDiagnostic(forward->location, "'(" + forward->name + ")' requires a variadic parameter in scope");
                    variadicForwardIndex = i;
                }
            }
            for (std::size_t i = 0; i < fixedCount; ++i)
            {
                auto actual = methodArgumentType(i);
                auto expected = specializeTemplateMemberType(decl->parameters[i].type);
                expected = specializePlaceholderType(expected, actual);
                actual = specializePlaceholderType(actual, expected);
                if (!isImplicitlyConvertibleInContext(actual, expected, method->arguments[i]->location))
                    core::throwDiagnostic(method->arguments[i]->location, "argument " + std::to_string(i + 1) + " of method '" + method->method + "' expects " + core::toString(expected) + ", got " + core::toString(actual));
            }
            core::TypeRef specializedVariadicType{};
            if (variadic)
                specializedVariadicType = specializeTemplateMemberType(decl->parameters.back().type);
            const ast::Parameter *variadicParameter = variadic ? &decl->parameters.back() : nullptr;
            for (std::size_t i = fixedCount; i < method->arguments.size(); ++i)
            {
                if (i == variadicForwardIndex)
                    continue;
                auto actual = methodArgumentType(i);
                if (variadicParameter != nullptr && !variadicArgumentMatchesConstraint(specializedVariadicType, actual))
                    core::throwDiagnostic(method->arguments[i]->location, "variadic argument " + std::to_string(i - fixedCount + 1) + " of method '" + method->method + "' expects " + core::toString(specializedVariadicType) + ", got " + core::toString(actual));
            }
            method->returnsSelf = decl->returnsSelf;
            return expr.inferredType = specializeTemplateMemberType(decl->returnType);
        }
        if (auto *unary = dynamic_cast<ast::UnaryExpr *>(&expr))
        {
            const auto operandType = analyzeExpr(*unary->operand);
            if (unary->op == '-')
            {
                if (!operandType.isNumeric())
                    core::throwDiagnostic(unary->location, "unary '-' requires a numeric operand");
                return expr.inferredType = operandType;
            }
            if (unary->op == '&')
            {
                if (dynamic_cast<ast::VariableExpr *>(unary->operand.get()) == nullptr && dynamic_cast<ast::MemberExpr *>(unary->operand.get()) == nullptr && dynamic_cast<ast::IndexExpr *>(unary->operand.get()) == nullptr)
                    core::throwDiagnostic(unary->location, "address-of '&' currently only supports variables, fields, and indexed elements");
                auto out = operandType;
                ++out.pointerDepth;
                return expr.inferredType = out;
            }
            if (unary->op == '!')
            {
                if (!operandType.isBool() && !operandType.isNumeric())
                    core::throwDiagnostic(unary->location, "unary '!' requires an int, uint, double, char, or bool operand");
                return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Bool, ""};
            }
            if (unary->op == '*')
            {
                if (operandType.isPointer())
                    return expr.inferredType = operandType.pointeeType();
                if (operandType.isString())
                    return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Char, ""};
                if (operandType.kind == core::BuiltinTypeKind::Unknown)
                    return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
                core::throwDiagnostic(unary->location, "unary '*' requires a pointer operand");
            }
            core::throwDiagnostic(unary->location, "unknown unary operator");
        }
        if (auto *parenExpr = dynamic_cast<ast::ParenExpr *>(&expr))
        {
            const auto operandType = analyzeExpr(*parenExpr->operand);
            if (parenExpr->preferVariadicCount)
            {
                if (const auto *var = dynamic_cast<ast::VariableExpr *>(parenExpr->operand.get()))
                {
                    if (hasVariadicStorage(scopes_, var->name))
                        return expr.inferredType = makeUIntType();
                }
            }
            return expr.inferredType = operandType;
        }
        if (auto *forward = dynamic_cast<ast::VariadicForwardExpr *>(&expr))
        {
            if (!hasVariadicStorage(scopes_, forward->name))
                core::throwDiagnostic(forward->location, "'(" + forward->name + ")' requires a variadic parameter in scope");
            return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
        }
        if (auto *cast = dynamic_cast<ast::CastExpr *>(&expr))
        {
            const auto from = analyzeExpr(*cast->operand);
            const auto to = cast->targetType;
            const bool fromPointerLike = from.isPointer() || from.isString() || from.isArray();
            const bool toPointerLike = to.isPointer() || to.isString() || to.isArray();
            const bool fromPointerIntLike = from.isInt() || from.isUInt() || from.isChar();
            const bool toPointerIntLike = to.isInt() || to.isUInt() || to.isChar();

            if (isImplicitlyConvertibleInContext(from, to, cast->location) || isImplicitlyConvertibleInContext(to, from, cast->location))
                return expr.inferredType = to;

            if ((fromPointerLike && toPointerLike) ||
                (fromPointerLike && toPointerIntLike) ||
                (toPointerLike && fromPointerIntLike))
                return expr.inferredType = to;

            if (from.kind == core::BuiltinTypeKind::Unknown && (to.isNumeric() || to.isBool() || to.isPointer() || to.isString()))
                return expr.inferredType = to;

            if (from.isClass())
            {
                const auto &sourceClass = requireClass(from.name, cast->location);
                if (sourceClass.fieldOrder.size() == 1)
                {
                    const auto &fieldType = sourceClass.fieldOrder[0].type;
                    if (core::isImplicitlyConvertible(fieldType, to) || core::isImplicitlyConvertible(to, fieldType) || fieldType == to)
                        return expr.inferredType = to;
                }
            }

            if (to.isClass())
            {
                const auto &targetClass = requireClass(to.name, cast->location);
                if (targetClass.fieldOrder.size() == 1)
                {
                    const auto &fieldType = targetClass.fieldOrder[0].type;
                    if (core::isImplicitlyConvertible(from, fieldType) || core::isImplicitlyConvertible(fieldType, from) || fieldType == from)
                        return expr.inferredType = to;
                }
            }

            core::throwDiagnostic(cast->location, "invalid cast from " + core::toString(from) + " to " + core::toString(to));
        }
        if (auto *ternary = dynamic_cast<ast::TernaryExpr *>(&expr))
        {
            const auto condType = analyzeExpr(*ternary->condition);
            if (!condType.isBool() && !condType.isNumeric())
                core::throwDiagnostic(ternary->condition->location, "ternary condition must be bool or numeric");
            const auto thenType = analyzeExpr(*ternary->thenExpr);
            const auto elseType = analyzeExpr(*ternary->elseExpr);
            if (thenType == elseType)
                return expr.inferredType = thenType;
            const auto arithmetic = core::usualArithmeticType(thenType, elseType);
            if (arithmetic.kind != core::BuiltinTypeKind::Unknown)
                return expr.inferredType = arithmetic;
            if (core::isImplicitlyConvertible(thenType, elseType))
                return expr.inferredType = elseType;
            if (core::isImplicitlyConvertible(elseType, thenType))
                return expr.inferredType = thenType;
            core::throwDiagnostic(ternary->location, "ternary branches must have compatible types");
        }
        if (auto *ifExpr = dynamic_cast<ast::IfExpr *>(&expr))
        {
            const auto condType = analyzeExpr(*ifExpr->condition);
            if (!condType.isBool() && !condType.isNumeric())
                core::throwDiagnostic(ifExpr->condition->location, "if-expression condition must be bool or numeric");
            const auto thenType = analyzeExpr(*ifExpr->thenExpr);
            if (ifExpr->elseExpr == nullptr)
                return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Void, ""};
            const auto elseType = analyzeExpr(*ifExpr->elseExpr);
            if (thenType == elseType)
                return expr.inferredType = thenType;
            const auto arithmetic = core::usualArithmeticType(thenType, elseType);
            if (arithmetic.kind != core::BuiltinTypeKind::Unknown)
                return expr.inferredType = arithmetic;
            if (core::isImplicitlyConvertible(thenType, elseType))
                return expr.inferredType = elseType;
            if (core::isImplicitlyConvertible(elseType, thenType))
                return expr.inferredType = thenType;
            core::throwDiagnostic(ifExpr->location, "if-expression branches must have compatible types");
        }
        if (auto *binary = dynamic_cast<ast::BinaryExpr *>(&expr))
        {
            const auto lhs = analyzeExpr(*binary->left);
            const auto rhs = analyzeExpr(*binary->right);
            const bool lhsPointerLike = lhs.isPointer() || lhs.isString();
            const bool rhsPointerLike = rhs.isPointer() || rhs.isString();
            const bool rhsIndexLike = rhs.isInt() || rhs.isUInt();
            const bool lhsIndexLike = lhs.isInt() || lhs.isUInt();
            auto isBitwiseType = [](const core::TypeRef &type) -> bool
            {
                return type.isBool() || type.isInt() || type.isUInt() || type.isChar();
            };

            if (binary->op == "|" || binary->op == "&" || binary->op == "^")
            {
                if (lhs.isBool() && rhs.isBool())
                    return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Bool, ""};

                if (!isBitwiseType(lhs) || !isBitwiseType(rhs) || lhs.isFloating() || rhs.isFloating())
                    core::throwDiagnostic(binary->location, std::string("bitwise '") + binary->op + "' requires integer, char, or bool operands");

                const auto result = core::usualArithmeticType(lhs, rhs);
                if (result.kind == core::BuiltinTypeKind::Unknown)
                    core::throwDiagnostic(binary->location, std::string("bitwise '") + binary->op + "' requires compatible integer operands");

                return expr.inferredType = result;
            }
            if (binary->op == "<<" || binary->op == ">>")
            {
                if (!isBitwiseType(lhs) || lhs.isFloating())
                    core::throwDiagnostic(binary->location, std::string("shift operator '") + binary->op + "' requires an integer, char, or bool left operand");
                if (!rhs.isNumeric() || rhs.isFloating())
                    core::throwDiagnostic(binary->location, std::string("shift operator '") + binary->op + "' requires an integer right operand");
                return expr.inferredType = lhs;
            }
            if (binary->op == "+" || binary->op == "-" || binary->op == "*" || binary->op == "/")
            {
                if (lhs.isMap() && (binary->op == "+" || binary->op == "-"))
                {
                    auto *entry = dynamic_cast<ast::MapEntryLiteralExpr *>(binary->right.get());
                    if (entry == nullptr)
                        core::throwDiagnostic(binary->right->location, "map arithmetic expects a map entry like [key: value] or [key]");
                    const auto entryType = analyzeExpr(*entry);
                    if (!core::isImplicitlyConvertible(entryType.mapKeyType(), lhs.mapKeyType()))
                        core::throwDiagnostic(entry->key->location, "map key expects " + core::toString(lhs.mapKeyType()) + ", got " + core::toString(entryType.mapKeyType()));
                    if (binary->op == "+" && entry->value && !core::isImplicitlyConvertible(entryType.mapValueType(), lhs.mapValueType()))
                        core::throwDiagnostic(entry->value->location, "map value expects " + core::toString(lhs.mapValueType()) + ", got " + core::toString(entryType.mapValueType()));
                    return expr.inferredType = lhs;
                }

                const auto result = core::usualArithmeticType(lhs, rhs);
                if (result.kind != core::BuiltinTypeKind::Unknown)
                    return expr.inferredType = result;

                if (binary->op == "+")
                {
                    if (lhsPointerLike && rhsIndexLike)
                        return expr.inferredType = lhs;
                    if (lhsIndexLike && rhsPointerLike)
                        return expr.inferredType = rhs;
                }

                if (binary->op == "-")
                {
                    if (lhsPointerLike && rhsIndexLike)
                        return expr.inferredType = lhs;
                    if (lhsPointerLike && rhsPointerLike && lhs == rhs)
                        return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Int, ""};
                }

                core::throwDiagnostic(binary->location, "arithmetic operators require numeric operands");
            }
            if (binary->op == "%")
            {
                if (!lhs.isNumeric() || !rhs.isNumeric())
                    core::throwDiagnostic(binary->location, "modulo operator requires numeric operands");

                const auto result = core::usualArithmeticType(lhs, rhs);
                if (result.kind == core::BuiltinTypeKind::Unknown)
                    core::throwDiagnostic(binary->location, "modulo operator requires compatible numeric operands");

                return expr.inferredType = result;
            }
            if (binary->op == "<" || binary->op == "<=" || binary->op == ">" || binary->op == ">=")
            {
                if (!lhs.isNumeric() || !rhs.isNumeric())
                    core::throwDiagnostic(binary->location, "comparison operators require numeric operands");
                return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Bool, ""};
            }
            if (binary->op == "==" || binary->op == "!=" || binary->op == "*=")
            {
                const bool lhsNullLiteral = dynamic_cast<ast::NullLiteralExpr *>(binary->left.get()) != nullptr;
                const bool rhsNullLiteral = dynamic_cast<ast::NullLiteralExpr *>(binary->right.get()) != nullptr;
                const bool numericComparable = lhs.isNumeric() && rhs.isNumeric();
                const bool sameNonNumeric = lhs == rhs && (lhs.isBool() || lhs.isString() || lhs.kind == core::BuiltinTypeKind::Class || lhs.kind == core::BuiltinTypeKind::Unknown || lhs.isArray() || lhs.isMap() || lhs.isPointer() || lhs.isChar());
                const bool pointerNullComparable =
                    (lhsPointerLike && rhsIndexLike) ||
                    (lhsIndexLike && rhsPointerLike) ||
                    (lhsPointerLike && rhs.kind == core::BuiltinTypeKind::Unknown) ||
                    (rhsPointerLike && lhs.kind == core::BuiltinTypeKind::Unknown);
                const bool pointerContentComparable =
                    (lhs.isPointer() && rhs == lhs.pointeeType()) ||
                    (rhs.isPointer() && lhs == rhs.pointeeType()) ||
                    (lhs.isPointer() && rhs.isPointer() && lhs.pointeeType() == rhs.pointeeType());
                const auto nullComparableType = [](const core::TypeRef &type)
                {
                    return type.kind != core::BuiltinTypeKind::Void;
                };
                const bool nullComparable =
                    (lhsNullLiteral && nullComparableType(rhs)) ||
                    (rhsNullLiteral && nullComparableType(lhs));
                if (binary->op == "*=")
                {
                    if (!(lhsPointerLike && rhsPointerLike) && !pointerNullComparable)
                        core::throwDiagnostic(binary->location, "pointer address compare '*=' requires pointer-like operands");
                    return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Bool, ""};
                }
                if (!numericComparable && !sameNonNumeric && !pointerNullComparable && !pointerContentComparable && !nullComparable)
                    core::throwDiagnostic(binary->location, "equality operators require matching comparable operands");
                return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Bool, ""};
            }
            if (binary->op == "||" || binary->op == "&&")
            {
                const bool lhsTruthy = lhs.isBool() || lhs.isNumeric() || lhs.isPointer() || lhs.isString() || lhs.kind == core::BuiltinTypeKind::Unknown;
                const bool rhsTruthy = rhs.isBool() || rhs.isNumeric() || rhs.isPointer() || rhs.isString() || rhs.kind == core::BuiltinTypeKind::Unknown;
                if (!lhsTruthy || !rhsTruthy)
                    core::throwDiagnostic(binary->location, std::string("'") + binary->op + "' requires bool, numeric, pointer, string, or raw operands");
                return expr.inferredType = core::TypeRef{core::BuiltinTypeKind::Bool, ""};
            }
            core::throwDiagnostic(binary->location, "unsupported binary operator in semantic analysis");
        }
        if (auto *call = dynamic_cast<ast::CallExpr *>(&expr))
        {
            call->callee = expandQualifiedAlias(call->callee, call->location);

            if (const auto local = resolveLocalFunction(call->callee); local)
            {
                std::vector<std::unique_ptr<ast::Expr>> rewrittenArgs;
                rewrittenArgs.reserve(local->captures.size() + call->arguments.size());
                for (const auto &capture : local->captures)
                {
                    auto hiddenIt = std::find_if(scopes_.rbegin(), scopes_.rend(), [&](const auto &scope)
                                                 { return scope.contains(capture.hiddenParamName); });
                    if (hiddenIt != scopes_.rend())
                    {
                        auto arg = std::make_unique<ast::VariableExpr>();
                        arg->location = call->location;
                        arg->name = capture.hiddenParamName;
                        rewrittenArgs.push_back(std::move(arg));
                    }
                    else
                    {
                        auto arg = std::make_unique<ast::UnaryExpr>();
                        arg->location = call->location;
                        arg->op = '&';
                        auto var = std::make_unique<ast::VariableExpr>();
                        var->location = call->location;
                        var->name = capture.outerName;
                        arg->operand = std::move(var);
                        rewrittenArgs.push_back(std::move(arg));
                    }
                }
                for (auto &arg : call->arguments)
                    rewrittenArgs.push_back(std::move(arg));
                call->arguments = std::move(rewrittenArgs);
                call->callee = local->loweredName;

                if (local->decl != nullptr && functionHasDeferredAny(*local->decl))
                {
                    TemplateInstantiationState state;
                    std::vector<core::TypeRef> actualTypes;
                    actualTypes.reserve(call->arguments.size());
                    for (auto &arg : call->arguments)
                        actualTypes.push_back(analyzeExpr(*arg));
                    const auto specializedName = instantiateDeferredAnyFunction(*const_cast<ast::Program *>(currentProgram_), *local->decl, actualTypes, state, call->location);
                    for (auto &decl : state.generatedDeclarations)
                    {
                        auto *generated = dynamic_cast<ast::FunctionDecl *>(decl.get());
                        if (generated == nullptr)
                            continue;
                        if (functions_.contains(functionOverloadKey(generated->name, generated->parameters)))
                            continue;
                        functions_[functionOverloadKey(generated->name, generated->parameters)] = FunctionSymbol{generated->name, generated->parameters, generated->returnType, false, generated->isPrivate, generated->location.file, hasAnnotation(generated->annotations, "Deprecated"), hasAnnotation(generated->annotations, "Unsafe"), annotationWarningMessage(generated->annotations, enabledWarnings_), annotationUseWarnings(generated->name, generated->annotations, enabledWarnings_), generated, functionOverloadKey(generated->name, generated->parameters)};
                        analyzeFunction(*generated);
                        generatedLocalFunctionDecls_.push_back(std::move(decl));
                    }
                    call->callee = specializedName;
                }

                if (local->decl != nullptr && parameterListHasStructRefPlaceholder(local->parameters))
                {
                    TemplateInstantiationState state;
                    std::vector<core::TypeRef> actualTypes;
                    actualTypes.reserve(call->arguments.size());
                    for (auto &arg : call->arguments)
                        actualTypes.push_back(analyzeExpr(*arg));
                    const auto specializedName = instantiateImplicitStructRefFunction(*const_cast<ast::Program *>(currentProgram_), *local->decl, actualTypes, state, call->location);
                    for (auto &decl : state.generatedDeclarations)
                    {
                        auto *generated = dynamic_cast<ast::FunctionDecl *>(decl.get());
                        if (generated == nullptr)
                            continue;
                        if (functions_.contains(functionOverloadKey(generated->name, generated->parameters)))
                            continue;
                        functions_[functionOverloadKey(generated->name, generated->parameters)] = FunctionSymbol{generated->name, generated->parameters, generated->returnType, false, generated->isPrivate, generated->location.file, hasAnnotation(generated->annotations, "Deprecated"), hasAnnotation(generated->annotations, "Unsafe"), annotationWarningMessage(generated->annotations, enabledWarnings_), annotationUseWarnings(generated->name, generated->annotations, enabledWarnings_), generated, functionOverloadKey(generated->name, generated->parameters)};
                        analyzeFunction(*generated);
                        generatedLocalFunctionDecls_.push_back(std::move(decl));
                    }
                    call->callee = specializedName;
                }
            }

            std::vector<core::TypeRef> analyzedArgumentTypes;
            analyzedArgumentTypes.reserve(call->arguments.size());
            for (auto &argument : call->arguments)
                analyzedArgumentTypes.push_back(analyzeExpr(*argument));

            const auto templateConversionCost = [&](const core::TypeRef &actualType,
                                                    const core::TypeRef &expectedType,
                                                    const core::TypeRef &expectedAtCallSite) -> int
            {
                const auto exactTypeCost = [&](const core::TypeRef &expected) -> int
                {
                    if (actualType == expected)
                        return 0;
                    if (actualType.isNumeric() && expected.isNumeric())
                    {
                        if ((actualType.isFloat() || actualType.isDouble()) && (expected.isFloat() || expected.isDouble()))
                            return 1;
                        if ((actualType.isFloat() || actualType.isDouble()) != (expected.isFloat() || expected.isDouble()))
                            return 3;
                        if ((actualType.isLong() && expected.kind == core::BuiltinTypeKind::Int) ||
                            (actualType.kind == core::BuiltinTypeKind::Int && expected.isLong()))
                            return 1;
                        if (actualType.isUInt() != expected.isUInt())
                            return 2;
                        return 1;
                    }
                    if (actualType.isArray() && expected.isPointer())
                        return 1;
                    if (hasImplicitAliasConversion(actualType, expected, call->location) ||
                        hasImplicitAliasConversion(actualType, expectedAtCallSite, call->location))
                        return 2;
                    if (hasImplicitFactoryConversion(actualType, expected, call->location) ||
                        hasImplicitFactoryConversion(actualType, expectedAtCallSite, call->location))
                        return 3;
                    if ((actualType.isPointer() && (expected.isInt() || expected.isUInt())) ||
                        (expected.isPointer() && (actualType.isInt() || actualType.isUInt())))
                        return 4;
                    if (actualType.kind == core::BuiltinTypeKind::Unknown || expected.kind == core::BuiltinTypeKind::Unknown)
                        return 6;
                    return 8;
                };

                return std::min(exactTypeCost(expectedType), exactTypeCost(expectedAtCallSite));
            };

            const auto canonicalizeTemplateCallType = [&](core::TypeRef type, const std::string &file, const core::SourceLocation &location) -> core::TypeRef
            {
                if (file.empty())
                    return type;
                const core::SourceLocation typeLocation{file, location.line, location.column};
                resolveUsingQualifiedType(type, file);
                type = resolveAliasType(type, typeLocation);
                type = lowerEnumType(type, typeLocation);
                if (type.kind == core::BuiltinTypeKind::Class && !type.genericArguments.empty())
                    type.name = concretizeClassTypeName(type);
                return type;
            };

            const auto pickTemplateDecl = [&](const auto &table,
                                              const std::string &candidate,
                                              const std::vector<core::TypeRef> &actualTypes,
                                              const core::SourceLocation &location,
                                              const std::optional<std::size_t> requiredTemplateCount) -> const ast::FunctionDecl *
            {
                if (candidate.empty())
                    return nullptr;

                std::vector<const ast::FunctionDecl *> exact;
                std::vector<const ast::FunctionDecl *> compatible;
                std::unordered_map<const ast::FunctionDecl *, int> scores;
                std::unordered_map<const ast::FunctionDecl *, std::size_t> rawPenalties;
                std::unordered_map<const ast::FunctionDecl *, std::size_t> penalties;
                std::unordered_set<const ast::FunctionDecl *> seenDecls;

                std::vector<const ast::FunctionDecl *> templateDecls;
                const auto appendEntries = [&](const std::string &key)
                {
                    const auto [begin, end] = table.equal_range(key);
                    for (auto it = begin; it != end; ++it)
                    {
                        if (it->second != nullptr)
                            templateDecls.push_back(it->second);
                    }
                };
                appendEntries(candidate);
                const std::string privateCandidateKey = location.file + "::" + candidate;
                if (privateCandidateKey != candidate)
                    appendEntries(privateCandidateKey);
                for (const auto *decl : templateDecls)
                {
                    if (decl == nullptr)
                        continue;
                    if (!seenDecls.insert(decl).second)
                        continue;
                    if (!canAccessFileScopedDeclaration(decl->isPrivate, decl->location.file, location))
                        continue;
                    if (requiredTemplateCount && decl->templateParameters.size() != *requiredTemplateCount)
                        continue;

                    const bool variadic = !decl->parameters.empty() && decl->parameters.back().isVariadic;
                    const std::size_t fixedCount = variadic ? decl->parameters.size() - 1 : decl->parameters.size();
                    if ((!variadic && actualTypes.size() != decl->parameters.size()) ||
                        (variadic && actualTypes.size() < fixedCount))
                        continue;

                    bool allExact = actualTypes.size() == fixedCount;
                    bool allCompatible = true;
                    int totalScore = variadic ? 16 : 0;
                    for (std::size_t i = 0; i < fixedCount; ++i)
                    {
                        auto actualCanonical = actualTypes[i];
                        auto expectedCanonical = specializePlaceholderType(decl->parameters[i].type, actualCanonical);
                        auto expectedAtCallSite = expectedCanonical;
                        actualCanonical = specializePlaceholderType(actualCanonical, expectedAtCallSite);
                        const bool exactMatch = (actualCanonical == expectedCanonical) || (actualCanonical == expectedAtCallSite);
                        if (!exactMatch)
                            allExact = false;
                        if (!(isImplicitlyConvertibleInContext(actualCanonical, expectedCanonical, location) ||
                              isImplicitlyConvertibleInContext(actualCanonical, expectedAtCallSite, location)))
                        {
                            allCompatible = false;
                            break;
                        }
                        totalScore += templateConversionCost(actualCanonical, expectedCanonical, expectedAtCallSite);
                    }
                    if (!allCompatible)
                        continue;
                    if (variadic)
                    {
                        const auto &variadicParameter = decl->parameters.back();
                        for (std::size_t i = fixedCount; i < actualTypes.size(); ++i)
                        {
                            if (!variadicArgumentMatchesConstraint(variadicParameter.type, actualTypes[i]))
                            {
                                allCompatible = false;
                                break;
                            }
                            totalScore += 1;
                        }
                        if (!allCompatible)
                            continue;
                    }

                    if (allExact)
                        exact.push_back(decl);
                    compatible.push_back(decl);
                    scores[decl] = totalScore;

                    std::size_t rawPenalty = 0;
                    for (std::size_t i = 0; i < fixedCount; ++i)
                    {
                        const auto actualCanonical = canonicalizeTemplateCallType(actualTypes[i], location.file, location);
                        const auto expectedCanonical = canonicalizeTemplateCallType(decl->parameters[i].type,
                                                                              decl->location.file.empty() ? location.file : decl->location.file, location);
                        const auto expectedAtCallSite = canonicalizeTemplateCallType(decl->parameters[i].type, location.file, location);
                        if (actualCanonical != expectedCanonical && actualCanonical != expectedAtCallSite)
                            ++rawPenalty;
                    }
                    rawPenalties[decl] = rawPenalty;
                    penalties[decl] = parameterTemplatePlaceholderPenalty(decl->parameters, decl->templateParameters);
                }

                const auto pickMostSpecificTemplateDecl = [&](const std::vector<const ast::FunctionDecl *> &pool) -> const ast::FunctionDecl *
                {
                    const ast::FunctionDecl *best = nullptr;
                    std::size_t bestRawPenalty = std::numeric_limits<std::size_t>::max();
                    std::size_t bestPenalty = std::numeric_limits<std::size_t>::max();
                    bool tied = false;
                    for (const auto *decl : pool)
                    {
                        const auto rawPenalty = rawPenalties.contains(decl) ? rawPenalties.at(decl) : 0;
                        const auto penalty = penalties.contains(decl) ? penalties.at(decl) : 0;
                        if (best == nullptr || rawPenalty < bestRawPenalty || (rawPenalty == bestRawPenalty && penalty < bestPenalty))
                        {
                            best = decl;
                            bestRawPenalty = rawPenalty;
                            bestPenalty = penalty;
                            tied = false;
                        }
                        else if (rawPenalty == bestRawPenalty && penalty == bestPenalty)
                        {
                            tied = true;
                        }
                    }
                    return tied ? nullptr : best;
                };

                if (exact.size() == 1)
                    return exact.front();
                if (exact.size() > 1)
                {
                    if (const auto *best = pickMostSpecificTemplateDecl(exact))
                        return best;
                    core::throwDiagnostic(location, "ambiguous overloaded function template: " + candidate);
                }
                if (compatible.size() == 1)
                    return compatible.front();
                if (compatible.size() > 1)
                {
                    const ast::FunctionDecl *best = nullptr;
                    int bestScore = 0;
                    std::size_t bestRawPenalty = std::numeric_limits<std::size_t>::max();
                    std::size_t bestPenalty = std::numeric_limits<std::size_t>::max();
                    bool tied = false;
                    for (const auto *decl : compatible)
                    {
                        const int score = scores.contains(decl) ? scores.at(decl) : 1000000;
                        const auto rawPenalty = rawPenalties.contains(decl) ? rawPenalties.at(decl) : 0;
                        const auto penalty = penalties.contains(decl) ? penalties.at(decl) : 0;
                        if (best == nullptr || score < bestScore || (score == bestScore && (rawPenalty < bestRawPenalty || (rawPenalty == bestRawPenalty && penalty < bestPenalty))))
                        {
                            best = decl;
                            bestScore = score;
                            bestRawPenalty = rawPenalty;
                            bestPenalty = penalty;
                            tied = false;
                        }
                        else if (score == bestScore && rawPenalty == bestRawPenalty && penalty == bestPenalty)
                        {
                            tied = true;
                        }
                    }
                    if (!tied && best != nullptr)
                        return best;
                    core::throwDiagnostic(location, "ambiguous overloaded function template: " + candidate);
                }
                return nullptr;
            };

            const auto appendGeneratedFunctions = [&](TemplateInstantiationState &state)
            {
                for (auto &decl : state.generatedDeclarations)
                {
                    auto *generated = dynamic_cast<ast::FunctionDecl *>(decl.get());
                    if (generated == nullptr)
                        continue;
                    if (functions_.contains(functionOverloadKey(generated->name, generated->parameters)))
                        continue;
                    functions_[functionOverloadKey(generated->name, generated->parameters)] = FunctionSymbol{generated->name, generated->parameters, generated->returnType, false, generated->isPrivate, generated->location.file, hasAnnotation(generated->annotations, "Deprecated"), hasAnnotation(generated->annotations, "Unsafe"), annotationWarningMessage(generated->annotations, enabledWarnings_), annotationUseWarnings(generated->name, generated->annotations, enabledWarnings_), generated, functionOverloadKey(generated->name, generated->parameters)};
                    analyzeFunction(*generated);
                    generatedLocalFunctionDecls_.push_back(std::move(decl));
                }
            };

            if (!call->templateArguments.empty())
            {
                const auto instantiateGenericCall = [&](const ast::FunctionDecl &templ)
                {
                    TemplateInstantiationState state;
                    const auto specializedName = instantiateTemplateFunction(*const_cast<ast::Program *>(currentProgram_), templ, call->templateArguments, state, call->location);
                    appendGeneratedFunctions(state);
                    call->callee = specializedName;
                    call->templateArguments.clear();
                };

                if (const auto *templ = pickTemplateDecl(functionTemplates_, call->callee, analyzedArgumentTypes, call->location, call->templateArguments.size()))
                {
                    instantiateGenericCall(*templ);
                }
                else if (const auto *templ = pickTemplateDecl(privateFunctionTemplates_, call->callee, analyzedArgumentTypes, call->location, call->templateArguments.size()))
                {
                    instantiateGenericCall(*templ);
                }
                else if (const auto resolved = resolveUsingFunctionName(call->callee, call->location); resolved)
                {
                    if (const auto *templ = pickTemplateDecl(functionTemplates_, *resolved, analyzedArgumentTypes, call->location, call->templateArguments.size()))
                    {
                        instantiateGenericCall(*templ);
                    }
                    else if (const auto *templ = pickTemplateDecl(privateFunctionTemplates_, *resolved, analyzedArgumentTypes, call->location, call->templateArguments.size()))
                    {
                        instantiateGenericCall(*templ);
                    }
                }
            }

            if (const auto *templ = pickTemplateDecl(implicitStructFunctionTemplates_, call->callee, analyzedArgumentTypes, call->location, std::nullopt))
            {
                TemplateInstantiationState state;
                const auto specializedName = instantiateImplicitStructRefFunction(*const_cast<ast::Program *>(currentProgram_), *templ, analyzedArgumentTypes, state, call->location);
                appendGeneratedFunctions(state);
                call->callee = specializedName;
            }
            if (const auto *templ = pickTemplateDecl(deferredAnyFunctionTemplates_, call->callee, analyzedArgumentTypes, call->location, std::nullopt))
            {
                TemplateInstantiationState state;
                const auto specializedName = instantiateDeferredAnyFunction(*const_cast<ast::Program *>(currentProgram_), *templ, analyzedArgumentTypes, state, call->location);
                appendGeneratedFunctions(state);
                call->callee = specializedName;
            }

            const auto placeholderCountMatches = [&]() -> bool
            {
                if (call->arguments.size() < 2)
                    return false;
                const auto *fmt = dynamic_cast<ast::StringLiteralExpr *>(call->arguments[0].get());
                if (fmt == nullptr)
                    return false;
                std::size_t placeholders = 0;
                for (std::size_t pos = 0; pos < fmt->value.size(); ++pos)
                {
                    if (fmt->value[pos] != '{')
                        continue;
                    const auto close = fmt->value.find('}', pos + 1);
                    if (close == std::string::npos)
                        continue;
                    ++placeholders;
                    pos = close;
                }
                return placeholders == (call->arguments.size() - 1);
            };

            bool treatAsFormatCall = placeholderCountMatches();
            const FunctionSymbol *resolvedFunction = nullptr;
            if (treatAsFormatCall)
            {
                std::vector<core::TypeRef> fmtOnly;
                fmtOnly.push_back(analyzedArgumentTypes.front());
                resolvedFunction = &requireFunction(call->callee, fmtOnly, call->location);
            }
            else
            {
                resolvedFunction = &requireFunction(call->callee, analyzedArgumentTypes, call->location);
            }

            const auto &function = *resolvedFunction;
            call->callee = function.overloadKey.empty() ? function.name : function.overloadKey;
            if (const auto pos = findLastTopLevelNamespaceSeparator(call->callee); pos != std::string::npos)
            {
                const std::string owner = call->callee.substr(0, pos);
                const std::string privateKey = call->location.file + "::" + owner;
                if (const auto privateIt = privateClasses_.find(privateKey); privateIt != privateClasses_.end())
                    emitClassWarningsHelper(privateIt->second, call->location, emittedAnnotationWarnings_);
                else if (const auto classIt = classes_.find(owner); classIt != classes_.end())
                    emitClassWarningsHelper(classIt->second, call->location, emittedAnnotationWarnings_);
            }
            emitFunctionWarnings(call->location, call->callee, function.deprecated, function.unsafe, function.customWarning, function.extraUseWarnings);
            const bool variadic = !function.parameters.empty() && function.parameters.back().isVariadic;
            const std::size_t fixedCount = variadic ? function.parameters.size() - 1 : function.parameters.size();
            std::size_t variadicForwardIndex = static_cast<std::size_t>(-1);

            const auto looksLikeFormatCall = [&]() -> bool
            {
                if (variadic || function.parameters.size() != 1 || call->arguments.size() < 2)
                    return false;
                const auto *fmt = dynamic_cast<ast::StringLiteralExpr *>(call->arguments[0].get());
                if (fmt == nullptr)
                    return false;
                std::size_t placeholders = 0;
                for (std::size_t pos = 0; pos < fmt->value.size(); ++pos)
                {
                    if (fmt->value[pos] != '{')
                        continue;
                    const auto close = fmt->value.find('}', pos + 1);
                    if (close == std::string::npos)
                        continue;
                    ++placeholders;
                    pos = close;
                }
                return placeholders == (call->arguments.size() - 1);
            };

            if (looksLikeFormatCall())
            {
                auto actualFmt = analyzeExpr(*call->arguments[0]);
                auto expectedFmt = function.parameters[0].type;
                if (!core::isImplicitlyConvertible(actualFmt, expectedFmt))
                    core::throwDiagnostic(call->arguments[0]->location, "argument 1 of '" + call->callee + "' expects " + core::toString(expectedFmt) + ", got " + core::toString(actualFmt));

                const auto printableType = [&](const core::TypeRef &type) -> bool
                {
                    if (type.isNumeric() || type.isBool() || type.isChar() || type.isPointer() || type.isString())
                        return true;
                    if (type.kind == core::BuiltinTypeKind::Class)
                    {
                        const auto &klass = requireClass(type.name, call->location);
                        return isStringLikeClass(klass);
                    }
                    return false;
                };

                for (std::size_t i = 1; i < call->arguments.size(); ++i)
                {
                    const auto actual = analyzeExpr(*call->arguments[i]);
                    if (!printableType(actual))
                        core::throwDiagnostic(call->arguments[i]->location, "format argument " + std::to_string(i) + " of '" + call->callee + "' is not printable: " + core::toString(actual));
                }
                return expr.inferredType = function.returnType;
            }

            if (call->arguments.empty() && fixedCount > 0)
                return expr.inferredType = makeUIntType();

            if ((!variadic && call->arguments.size() != function.parameters.size()) || (variadic && call->arguments.size() < fixedCount))
                core::throwDiagnostic(call->location, "wrong number of arguments in call to '" + call->callee + "'");
            for (std::size_t i = fixedCount; i < call->arguments.size(); ++i)
            {
                if (auto *forward = dynamic_cast<ast::VariadicForwardExpr *>(call->arguments[i].get()))
                {
                    if (!variadic)
                        core::throwDiagnostic(forward->location, "'(" + forward->name + ")' can only be passed to a variadic function");
                    if (variadicForwardIndex != static_cast<std::size_t>(-1))
                        core::throwDiagnostic(forward->location, "only one variadic forward argument is allowed per call");
                    if (i != fixedCount || call->arguments.size() != fixedCount + 1)
                        core::throwDiagnostic(forward->location, "variadic forward '(...)' must be the only variadic tail argument in the call");
                    if (!hasVariadicStorage(scopes_, forward->name))
                        core::throwDiagnostic(forward->location, "'(" + forward->name + ")' requires a variadic parameter in scope");
                    variadicForwardIndex = i;
                }
            }
            for (std::size_t i = 0; i < fixedCount; ++i)
            {
                auto actual = analyzeExpr(*call->arguments[i]);
                auto expected = function.parameters[i].type;
                expected = specializePlaceholderType(expected, actual);
                actual = specializePlaceholderType(actual, expected);
                if (!isImplicitlyConvertibleInContext(actual, expected, call->arguments[i]->location))
                    core::throwDiagnostic(call->arguments[i]->location, "argument " + std::to_string(i + 1) + " of '" + call->callee + "' expects " + core::toString(expected) + ", got " + core::toString(actual));
            }
            const ast::Parameter *variadicParameter = variadic ? &function.parameters.back() : nullptr;
            for (std::size_t i = fixedCount; i < call->arguments.size(); ++i)
            {
                if (i == variadicForwardIndex)
                    continue;
                auto actual = analyzeExpr(*call->arguments[i]);
                if (variadicParameter != nullptr && !variadicArgumentMatchesConstraint(variadicParameter->type, actual))
                    core::throwDiagnostic(call->arguments[i]->location, "variadic argument " + std::to_string(i - fixedCount + 1) + " of '" + call->callee + "' expects " + core::toString(variadicParameter->type) + ", got " + core::toString(actual));
            }
            return expr.inferredType = function.returnType;
        }
        core::throwDiagnostic(expr.location, "unsupported expression in semantic analysis");
    }

    // Function: Analyzer::findConstructor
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
    const ast::MemberFunctionDecl *Analyzer::findConstructor(const ClassSymbol &klass,
                                                            const std::string &callableName,
                                                            const std::vector<core::TypeRef> &argumentTypes,
                                                            const core::SourceLocation &location) const
    {
        const auto candidates = methodOverloadCandidates(klass, callableName);
        if (candidates.empty())
            return nullptr;

        const auto canonicalizeConstructorMatchType = [&](core::TypeRef type, const std::string &file) -> core::TypeRef
        {
            if (!file.empty())
            {
                resolveUsingQualifiedType(type, file);
                type = resolveAliasType(type, core::SourceLocation{file, location.line, location.column});
                type = lowerEnumType(type, core::SourceLocation{file, location.line, location.column});
            }
            if (type.kind == core::BuiltinTypeKind::Class && !type.genericArguments.empty())
                type.name = concretizeClassTypeName(type);
            return type;
        };

        const auto conversionCost = [&](const core::TypeRef &actualType,
                                        const core::TypeRef &expectedType,
                                        const core::TypeRef &expectedAtCallSite) -> int
        {
            const auto exactTypeCost = [&](const core::TypeRef &expected) -> int
            {
                if (actualType == expected)
                    return 0;
                if (actualType.isNumeric() && expected.isNumeric())
                {
                    if ((actualType.isFloat() || actualType.isDouble()) && (expected.isFloat() || expected.isDouble()))
                        return 1;
                    if ((actualType.isFloat() || actualType.isDouble()) != (expected.isFloat() || expected.isDouble()))
                        return 3;
                    if ((actualType.isLong() && expected.kind == core::BuiltinTypeKind::Int) ||
                        (actualType.kind == core::BuiltinTypeKind::Int && expected.isLong()))
                        return 1;
                    if (actualType.isUInt() != expected.isUInt())
                        return 2;
                    return 1;
                }
                if (actualType.isArray() && expected.isPointer())
                    return 1;
                if (hasImplicitAliasConversion(actualType, expected, location) ||
                    hasImplicitAliasConversion(actualType, expectedAtCallSite, location))
                    return 2;
                if (hasImplicitFactoryConversion(actualType, expected, location) ||
                    hasImplicitFactoryConversion(actualType, expectedAtCallSite, location))
                    return 3;
                if ((actualType.isPointer() && (expected.isInt() || expected.isUInt())) ||
                    (expected.isPointer() && (actualType.isInt() || actualType.isUInt())))
                    return 4;
                if (actualType.kind == core::BuiltinTypeKind::Unknown || expected.kind == core::BuiltinTypeKind::Unknown)
                    return 6;
                return 8;
            };

            return std::min(exactTypeCost(expectedType), exactTypeCost(expectedAtCallSite));
        };

        std::vector<const ast::MemberFunctionDecl *> exact;
        std::vector<const ast::MemberFunctionDecl *> compatible;
        std::unordered_map<const ast::MemberFunctionDecl *, int> compatibilityScores;
        std::unordered_map<const ast::MemberFunctionDecl *, std::size_t> rawSpecificityPenalties;
        std::unordered_map<const ast::MemberFunctionDecl *, std::size_t> specificityPenalties;

        for (const auto *candidate : candidates)
        {
            if (candidate == nullptr)
                continue;
            const bool variadic = !candidate->parameters.empty() && candidate->parameters.back().isVariadic;
            const std::size_t fixedCount = variadic ? candidate->parameters.size() - 1 : candidate->parameters.size();
            if ((!variadic && argumentTypes.size() != candidate->parameters.size()) || (variadic && argumentTypes.size() < fixedCount))
                continue;

            bool allExact = argumentTypes.size() == fixedCount;
            bool allCompatible = true;
            int totalScore = variadic ? 16 : 0;
            for (std::size_t i = 0; i < fixedCount; ++i)
            {
                const auto actualCanonical = canonicalizeConstructorMatchType(argumentTypes[i], location.file);
                auto expectedType = candidate->parameters[i].type;
                expectedType = specializePlaceholderType(expectedType, actualCanonical);
                const auto expectedCanonical = canonicalizeConstructorMatchType(expectedType,
                                                                               candidate->location.file.empty() ? location.file : candidate->location.file);
                const auto expectedAtCallSite = canonicalizeConstructorMatchType(expectedType, location.file);
                const bool exactMatch = (actualCanonical == expectedCanonical) || (actualCanonical == expectedAtCallSite);
                if (!exactMatch)
                    allExact = false;
                if (!(isImplicitlyConvertibleInContext(actualCanonical, expectedCanonical, location) ||
                      isImplicitlyConvertibleInContext(actualCanonical, expectedAtCallSite, location)))
                {
                    allCompatible = false;
                    break;
                }
                totalScore += conversionCost(actualCanonical, expectedCanonical, expectedAtCallSite);
            }
            if (!allCompatible)
                continue;
            if (variadic)
            {
                const auto &variadicParameter = candidate->parameters.back();
                for (std::size_t i = fixedCount; i < argumentTypes.size(); ++i)
                {
                    if (!variadicArgumentMatchesConstraint(variadicParameter.type, argumentTypes[i]))
                    {
                        allCompatible = false;
                        break;
                    }
                    totalScore += 1;
                }
                if (!allCompatible)
                    continue;
            }

            if (allExact)
                exact.push_back(candidate);
            compatible.push_back(candidate);
            compatibilityScores[candidate] = totalScore;

            std::size_t rawPenalty = 0;
            for (std::size_t i = 0; i < fixedCount; ++i)
            {
                const auto actualCanonical = canonicalizeConstructorMatchType(argumentTypes[i], location.file);
                const auto expectedCanonical = canonicalizeConstructorMatchType(candidate->parameters[i].type,
                                                                               candidate->location.file.empty() ? location.file : candidate->location.file);
                const auto expectedAtCallSite = canonicalizeConstructorMatchType(candidate->parameters[i].type, location.file);
                if (actualCanonical != expectedCanonical && actualCanonical != expectedAtCallSite)
                    ++rawPenalty;
            }
            rawSpecificityPenalties[candidate] = rawPenalty;
            specificityPenalties[candidate] = parameterTemplatePlaceholderPenalty(candidate->parameters, {});
        }

        const auto pickMostSpecificConstructor = [&](const std::vector<const ast::MemberFunctionDecl *> &pool) -> const ast::MemberFunctionDecl *
        {
            const ast::MemberFunctionDecl *best = nullptr;
            std::size_t bestRawPenalty = std::numeric_limits<std::size_t>::max();
            std::size_t bestPenalty = std::numeric_limits<std::size_t>::max();
            bool tied = false;
            for (const auto *candidate : pool)
            {
                const auto rawPenalty = rawSpecificityPenalties.contains(candidate) ? rawSpecificityPenalties.at(candidate) : 0;
                const auto penalty = specificityPenalties.contains(candidate) ? specificityPenalties.at(candidate) : 0;
                if (best == nullptr || rawPenalty < bestRawPenalty || (rawPenalty == bestRawPenalty && penalty < bestPenalty))
                {
                    best = candidate;
                    bestRawPenalty = rawPenalty;
                    bestPenalty = penalty;
                    tied = false;
                }
                else if (rawPenalty == bestRawPenalty && penalty == bestPenalty)
                {
                    tied = true;
                }
            }
            return tied ? nullptr : best;
        };

        if (argumentTypes.empty())
        {
            std::vector<const ast::MemberFunctionDecl *> zeroArg;
            for (const auto *candidate : candidates)
                if (candidate != nullptr && candidate->parameters.empty())
                    zeroArg.push_back(candidate);
            if (zeroArg.empty())
                return nullptr;
            if (zeroArg.size() == 1)
                return zeroArg.front();
            if (const auto *best = pickMostSpecificConstructor(zeroArg))
                return best;
            core::throwDiagnostic(location, "ambiguous overloaded constructor: " + callableName);
        }

        if (exact.size() == 1)
            return exact.front();
        if (exact.size() > 1)
        {
            if (const auto *best = pickMostSpecificConstructor(exact))
                return best;
            core::throwDiagnostic(location, "ambiguous overloaded constructor: " + callableName);
        }
        if (compatible.size() == 1)
            return compatible.front();
        if (compatible.size() > 1)
        {
            const ast::MemberFunctionDecl *best = nullptr;
            int bestScore = 0;
            std::size_t bestRawPenalty = std::numeric_limits<std::size_t>::max();
            std::size_t bestPenalty = std::numeric_limits<std::size_t>::max();
            bool tied = false;
            for (const auto *candidate : compatible)
            {
                const int score = compatibilityScores.contains(candidate) ? compatibilityScores.at(candidate) : 1000000;
                const auto rawPenalty = rawSpecificityPenalties.contains(candidate) ? rawSpecificityPenalties.at(candidate) : 0;
                const auto penalty = specificityPenalties.contains(candidate) ? specificityPenalties.at(candidate) : 0;
                if (best == nullptr || score < bestScore || (score == bestScore && (rawPenalty < bestRawPenalty || (rawPenalty == bestRawPenalty && penalty < bestPenalty))))
                {
                    best = candidate;
                    bestScore = score;
                    bestRawPenalty = rawPenalty;
                    bestPenalty = penalty;
                    tied = false;
                }
                else if (score == bestScore && rawPenalty == bestRawPenalty && penalty == bestPenalty)
                {
                    tied = true;
                }
            }
            if (best != nullptr && !tied)
                return best;
            core::throwDiagnostic(location, "ambiguous overloaded constructor: " + callableName);
        }

        std::vector<core::DiagnosticNote> overloadNotes;
        std::string actualTypes = "actual argument types: (";
        for (std::size_t i = 0; i < argumentTypes.size(); ++i)
        {
            if (i != 0)
                actualTypes += ", ";
            actualTypes += core::toString(canonicalizeConstructorMatchType(argumentTypes[i], location.file));
        }
        actualTypes += ")";
        overloadNotes.push_back(core::DiagnosticNote{location, actualTypes});
        for (const auto *candidate : candidates)
        {
            if (candidate == nullptr)
                continue;
            std::string candidateSig = "candidate: " + candidate->name + "(";
            for (std::size_t i = 0; i < candidate->parameters.size(); ++i)
            {
                if (i != 0)
                    candidateSig += ", ";
                candidateSig += core::toString(canonicalizeConstructorMatchType(candidate->parameters[i].type,
                                                                               candidate->location.file.empty() ? location.file : candidate->location.file));
                if (candidate->parameters[i].isVariadic)
                    candidateSig += "...";
            }
            candidateSig += ")";
            overloadNotes.push_back(core::DiagnosticNote{candidate->location, candidateSig});
        }
        core::throwDiagnostic(location, "no overload matches constructor: " + callableName,
                              "check argument types at the constructor call site and compare them with the candidate signatures below",
                              std::move(overloadNotes));
    }

    // Function: Analyzer::resolveTypeQuery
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
    core::TypeRef Analyzer::resolveTypeQuery(const core::TypeRef &type, const core::SourceLocation &location) const
    {
        if (type.kind != core::BuiltinTypeKind::TypeQuery)
            return type;
        if (isEncodedTypeChainingQuery(type.name))
            return resolveTypeChainingQuery(type.name, location);

        const auto &symbol = requireVariable(type.name, location);
        if (symbol.type.kind == core::BuiltinTypeKind::TypeQuery)
            core::throwDiagnostic(location, "nested #type(...) resolution is not allowed");

        return symbol.type;
    }

    // Function: Analyzer::usingNamespacesForFile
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
    std::vector<std::string> Analyzer::usingNamespacesForFile(const std::string &file) const
    {
        return rail::sema::imports::bareVisibleNamespacesForFile(currentProgram_, file);
    }

    // Function: Analyzer::aliasTargetForFile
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
    std::optional<std::string> Analyzer::aliasTargetForFile(const std::string &alias, const std::string &file) const
    {
        if (currentProgram_ != nullptr)
        {
            if (const auto it = currentProgram_->imports.namespaceAliasesByFile.find(file); it != currentProgram_->imports.namespaceAliasesByFile.end())
            {
                if (const auto jt = it->second.find(alias); jt != it->second.end())
                    return jt->second;
            }
        }

        return std::nullopt;
    }

    // Function: Analyzer::symbolAliasTargetForFile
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
    std::optional<std::string> Analyzer::symbolAliasTargetForFile(const std::string &alias, const std::string &file) const
    {
        if (currentProgram_ != nullptr)
        {
            if (const auto it = currentProgram_->imports.symbolAliasesByFile.find(file); it != currentProgram_->imports.symbolAliasesByFile.end())
            {
                if (const auto jt = it->second.find(alias); jt != it->second.end())
                    return jt->second;
            }
        }

        return std::nullopt;
    }

    bool Analyzer::isQualifiedNamespaceAccessible(const std::string &name, const std::string &file) const
    {
        if (name.empty())
            return true;
        if (currentProgram_ == nullptr)
            return true;

        std::unordered_set<std::string> accessible;
        std::vector<std::string> descendantRoots;

        const auto pushRootUnique = [&](const std::string &qualified)
        {
            if (qualified.empty())
                return;
            if (std::find(descendantRoots.begin(), descendantRoots.end(), qualified) == descendantRoots.end())
                descendantRoots.push_back(qualified);
        };

        auto addNamespaceChain = [&](const std::string &qualified)
        {
            if (qualified.empty())
                return;
            accessible.insert(qualified);
            std::size_t split = 0;
            while ((split = qualified.find("::", split)) != std::string::npos)
            {
                const auto prefix = qualified.substr(0, split);
                if (!prefix.empty())
                    accessible.insert(prefix);
                split += 2;
            }
        };

        if (const auto it = currentProgram_->imports.moduleNamesByFile.find(file); it != currentProgram_->imports.moduleNamesByFile.end())
        {
            addNamespaceChain(it->second);
            pushRootUnique(it->second);
        }

        if (const auto it = currentProgram_->imports.namespaceAliasesByFile.find(file); it != currentProgram_->imports.namespaceAliasesByFile.end())
        {
            for (const auto &[alias, target] : it->second)
            {
                addNamespaceChain(alias);
                addNamespaceChain(target);
                pushRootUnique(alias);
                pushRootUnique(target);
            }
        }

        if (const auto it = currentProgram_->imports.usingNamespacesByFile.find(file); it != currentProgram_->imports.usingNamespacesByFile.end())
        {
            for (const auto &ns : it->second)
                addNamespaceChain(ns);

            for (const auto &ns : it->second)
            {
                if (ns.empty())
                    continue;
                bool isStrictPrefix = false;
                const auto prefix = ns + "::";
                for (const auto &other : it->second)
                {
                    if (other.size() <= ns.size())
                        continue;
                    if (other.rfind(prefix, 0) == 0)
                    {
                        isStrictPrefix = true;
                        break;
                    }
                }
                if (!isStrictPrefix)
                    pushRootUnique(ns);
            }
        }

        if (accessible.contains(name))
            return true;

        for (const auto &root : descendantRoots)
        {
            if (root.empty() || name.size() <= root.size())
                continue;
            if (name.rfind(root, 0) == 0 && name.compare(root.size(), 2, "::") == 0)
                return true;
        }

        return false;
    }

    // Function: Analyzer::expandQualifiedAlias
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
    std::string Analyzer::expandQualifiedAlias(const std::string &name, const core::SourceLocation &location) const
    {
        const auto firstSplit = findFirstTopLevelNamespaceSeparator(name);
        if (firstSplit == std::string::npos)
            return name;
        const auto prefix = name.substr(0, firstSplit);
        const auto suffix = name.substr(firstSplit);

        const auto isAccessibleTypeLike = [&](const std::string &probe) -> bool
        {
            if (probe.empty())
                return false;
            if (const auto it = classes_.find(probe); it != classes_.end())
                return canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            for (const auto &[privateKey, symbol] : privateClasses_)
            {
                (void)privateKey;
                if (symbol.name == probe && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    return true;
            }
            if (const auto it = typeTemplates_.find(probe); it != typeTemplates_.end())
                return canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            for (const auto &[privateKey, symbol] : privateTypeTemplates_)
            {
                (void)privateKey;
                if (symbol.name == probe && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    return true;
            }
            if (const auto it = typeAliases_.find(probe); it != typeAliases_.end())
                return canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            for (const auto &[privateKey, symbol] : privateTypeAliases_)
            {
                (void)privateKey;
                if (symbol.name == probe && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    return true;
            }
            if (const auto it = enums_.find(probe); it != enums_.end())
                return canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            for (const auto &[privateKey, symbol] : privateEnums_)
            {
                (void)privateKey;
                if (symbol.name == probe && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    return true;
            }
            return false;
        };

        const auto resolvesAsTypeLike = [&](const std::string &candidate) -> bool
        {
            if (candidate.empty())
                return false;
            if (!hasTopLevelNamespaceSeparator(candidate) &&
                core::parseBuiltinType(candidate).kind != core::BuiltinTypeKind::Unknown)
            {
                return true;
            }
            if (resolveLocalClassName(candidate).has_value())
                return true;
            if (isAccessibleTypeLike(candidate))
                return true;

            const std::string family = canonicalClassFamilyName(candidate);
            if (family != candidate && isAccessibleTypeLike(family))
                return true;

            if (!hasTopLevelNamespaceSeparator(candidate))
            {
                if (const auto resolved = resolveUsingClassName(candidate, location); resolved)
                    return true;
                if (const auto resolved = resolveUsingTypeAliasName(candidate, location); resolved)
                    return true;
                if (const auto resolved = resolveUsingEnumName(candidate, location); resolved)
                    return true;
            }
            return false;
        };

        const bool prefixIsTypeLike = resolvesAsTypeLike(prefix);

        if (!prefixIsTypeLike)
        {
            if (const auto target = symbolAliasTargetForFile(prefix, location.file); target)
                return *target + suffix;
            if (const auto target = aliasTargetForFile(prefix, location.file); target)
            {
                const auto nestedType = *target + "::" + prefix;
                const auto nestedFamily = canonicalClassFamilyName(nestedType);
                if (isAccessibleTypeLike(nestedType) || (nestedFamily != nestedType && isAccessibleTypeLike(nestedFamily)))
                    return nestedType + suffix;
                return *target + suffix;
            }
        }

        const auto ownerSplit = findLastTopLevelNamespaceSeparator(name);
        if (ownerSplit != std::string::npos)
        {
            const auto owner = name.substr(0, ownerSplit);
            const auto fullFamily = canonicalClassFamilyName(name);
            const bool fullNameIsAccessibleTypeLike = isAccessibleTypeLike(name) || (fullFamily != name && isAccessibleTypeLike(fullFamily));
            if (!prefixIsTypeLike && !resolvesAsTypeLike(owner) && !isQualifiedNamespaceAccessible(owner, location.file) && !fullNameIsAccessibleTypeLike)
                core::throwDiagnostic(location, "namespace not imported: " + owner);
        }
        return name;
    }

    // Function: Analyzer::resolveUsingFunctionName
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
    std::optional<std::string> Analyzer::resolveUsingFunctionName(const std::string &name, const core::SourceLocation &location) const
    {
        auto hasAccessibleFunction = [&](const std::string &candidate) -> bool
        {
            if (candidate.empty())
                return false;

            const auto splitQualifiedMember = [](const std::string &qualified) -> std::pair<std::string, std::string>
            {
                const auto split = findLastTopLevelNamespaceSeparator(qualified);
                if (split == std::string::npos)
                    return {std::string{}, qualified};
                return {qualified.substr(0, split), qualified.substr(split + 2)};
            };

            const auto matchesCandidate = [&](const FunctionSymbol &symbol) -> bool
            {
                if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    return false;
                if (functionSymbolMatchesProbe(symbol, candidate))
                    return true;

                const auto [candidateOwner, candidateMember] = splitQualifiedMember(candidate);
                if (candidateOwner.empty() || candidateMember.empty())
                    return false;

                const auto [symbolOwner, symbolMember] = splitQualifiedMember(symbol.name);
                if (symbolMember != candidateMember)
                    return false;

                const std::string candidateOwnerFamily = canonicalClassFamilyName(candidateOwner);
                const std::string symbolOwnerFamily = canonicalClassFamilyName(symbolOwner);
                if (candidateOwnerFamily == symbolOwnerFamily)
                    return true;

                const std::string candidateOwnerLeaf = topLevelNamespaceLeaf(candidateOwnerFamily);
                const std::string symbolOwnerLeaf = topLevelNamespaceLeaf(symbolOwnerFamily);
                if (candidateOwnerLeaf != symbolOwnerLeaf)
                    return false;

                if (!hasTopLevelNamespaceSeparator(candidateOwnerFamily))
                {
                    return isQualifiedNamespaceAccessible(symbolOwnerFamily, location.file) ||
                           isQualifiedNamespaceAccessible(symbolOwner, location.file) ||
                           rail::sema::imports::isRailCorePath(symbol.sourceFile);
                }

                return isQualifiedNamespaceAccessible(symbolOwnerFamily, location.file) ||
                       isQualifiedNamespaceAccessible(symbolOwner, location.file);
            };

            for (const auto &[key, symbol] : functions_)
            {
                (void)key;
                if (matchesCandidate(symbol))
                    return true;
            }
            for (const auto &[privateKey, symbol] : privateFunctions_)
            {
                (void)privateKey;
                if (matchesCandidate(symbol))
                    return true;
            }
            return false;
        };

        const auto resolveAutomaticCoreFunction = [&](const std::string &leafName) -> std::optional<std::string>
        {
            if (leafName.empty() || hasTopLevelNamespaceSeparator(leafName))
                return std::nullopt;

            std::optional<std::string> resolved;
            bool ambiguous = false;

            const auto considerSymbol = [&](const FunctionSymbol &symbol)
            {
                if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    return;
                if (!rail::sema::imports::isRailCorePath(symbol.sourceFile))
                    return;

                const auto split = findLastTopLevelNamespaceSeparator(symbol.name);
                const std::string leaf = split == std::string::npos ? symbol.name : symbol.name.substr(split + 2);
                if (leaf != leafName)
                    return;

                if (resolved && *resolved != symbol.name)
                {
                    ambiguous = true;
                    return;
                }
                resolved = symbol.name;
            };

            for (const auto &[privateKey, symbol] : privateFunctions_)
            {
                (void)privateKey;
                considerSymbol(symbol);
            }
            for (const auto &[key, symbol] : functions_)
            {
                (void)key;
                considerSymbol(symbol);
            }

            if (ambiguous)
                return std::nullopt;
            return resolved;
        };

        const auto visibleCallableNamespacesForFile = [&](const std::string &file) -> std::vector<std::string>
        {
            return rail::sema::imports::bareVisibleNamespacesForFile(currentProgram_, file);
        };

        const auto extensionProviderNamespacesForFile = [&](const std::string &file) -> std::vector<std::string>
        {
            auto result = visibleCallableNamespacesForFile(file);
            std::unordered_set<std::string> seen(result.begin(), result.end());

            const auto pushUnique = [&](const std::string &ns)
            {
                if (ns.empty() || !seen.insert(ns).second)
                    return;
                result.push_back(ns);
            };

            if (currentProgram_ != nullptr)
            {
                if (const auto it = currentProgram_->imports.namespaceAliasesByFile.find(file); it != currentProgram_->imports.namespaceAliasesByFile.end())
                {
                    for (const auto &[alias, targetNs] : it->second)
                    {
                        (void)alias;
                        pushUnique(targetNs);
                    }
                }
                if (const auto it = currentProgram_->imports.symbolAliasesByFile.find(file); it != currentProgram_->imports.symbolAliasesByFile.end())
                {
                    for (const auto &[alias, target] : it->second)
                    {
                        (void)alias;
                        const auto split = findLastTopLevelNamespaceSeparator(target);
                        if (split == std::string::npos)
                            continue;
                        auto provider = target.substr(0, split);
                        while (!provider.empty())
                        {
                            pushUnique(provider);
                            const auto parent = findLastTopLevelNamespaceSeparator(provider);
                            if (parent == std::string::npos)
                                break;
                            provider = provider.substr(0, parent);
                        }
                    }
                }
            }

            return result;
        };

        if (hasTopLevelNamespaceSeparator(name))
        {
            if (hasAccessibleFunction(name))
                return name;

            const auto split = findLastTopLevelNamespaceSeparator(name);
            const auto owner = name.substr(0, split);
            const auto member = name.substr(split + 2);

            const auto namespaceLeaf = [](const std::string &qualified) -> std::string
            {
                const auto leafSplit = findLastTopLevelNamespaceSeparator(qualified);
                return leafSplit == std::string::npos ? qualified : qualified.substr(leafSplit + 2);
            };

            const auto tryResolvedOwner = [&](const std::string &resolvedOwner) -> std::optional<std::string>
            {
                if (resolvedOwner.empty())
                    return std::nullopt;
                const auto candidate = resolvedOwner + "::" + member;
                if (hasAccessibleFunction(candidate))
                    return candidate;
                return std::nullopt;
            };

            const auto tryNamespaceOwner = [&](const std::string &ns) -> std::optional<std::string>
            {
                if (ns.empty())
                    return std::nullopt;
                if (namespaceLeaf(ns) == owner)
                {
                    if (const auto candidate = tryResolvedOwner(ns); candidate)
                        return candidate;
                }
                if (const auto candidate = tryResolvedOwner(ns + "::" + owner); candidate)
                    return candidate;
                return std::nullopt;
            };

            if (!hasTopLevelNamespaceSeparator(owner))
            {
                const std::string ownerFamily = canonicalClassFamilyName(owner);

                if (const auto localOwner = resolveLocalClassName(owner); localOwner)
                {
                    if (const auto candidate = tryResolvedOwner(*localOwner); candidate)
                        return candidate;
                }
                if (ownerFamily != owner)
                {
                    if (const auto localOwnerFamily = resolveLocalClassName(ownerFamily); localOwnerFamily)
                    {
                        if (const auto candidate = tryResolvedOwner(*localOwnerFamily); candidate)
                            return candidate;
                    }
                }
                if (currentProgram_ != nullptr)
                {
                    if (const auto it = currentProgram_->imports.moduleNamesByFile.find(location.file);
                        it != currentProgram_->imports.moduleNamesByFile.end() && !it->second.empty())
                    {
                        if (const auto candidate = tryNamespaceOwner(it->second); candidate)
                            return candidate;
                        if (ownerFamily != owner)
                        {
                            const auto familyCandidate = it->second + "::" + ownerFamily + "::" + member;
                            if (hasAccessibleFunction(familyCandidate))
                                return familyCandidate;
                        }
                    }
                }
                if (const auto resolvedOwner = resolveUsingClassName(owner, location); resolvedOwner)
                {
                    if (const auto candidate = tryResolvedOwner(*resolvedOwner); candidate)
                        return candidate;
                }
                if (ownerFamily != owner)
                {
                    if (const auto resolvedOwnerFamily = resolveUsingClassName(ownerFamily, location); resolvedOwnerFamily)
                    {
                        if (const auto candidate = tryResolvedOwner(*resolvedOwnerFamily); candidate)
                            return candidate;
                    }
                }
                for (const auto &ns : extensionProviderNamespacesForFile(location.file))
                {
                    if (const auto candidate = tryNamespaceOwner(ns); candidate)
                        return candidate;
                }
            }

            if (const auto aliasOwner = symbolAliasTargetForFile(owner, location.file); aliasOwner)
            {
                if (const auto candidate = tryResolvedOwner(*aliasOwner); candidate)
                    return candidate;
            }
            if (const auto aliasOwner = aliasTargetForFile(owner, location.file); aliasOwner)
            {
                const auto nestedOwner = *aliasOwner + "::" + owner;
                if (const auto candidate = tryResolvedOwner(nestedOwner); candidate)
                    return candidate;
                if (const auto candidate = tryResolvedOwner(*aliasOwner); candidate)
                    return candidate;
            }
            return std::nullopt;
        }

        if (const auto aliasTarget = symbolAliasTargetForFile(name, location.file); aliasTarget)
        {
            if (hasAccessibleFunction(*aliasTarget))
                return *aliasTarget;
        }

        if (hasAccessibleFunction(name))
            return name;
        if (const auto automaticCore = resolveAutomaticCoreFunction(name); automaticCore)
            return automaticCore;

        std::optional<std::string> resolved;
        bool ambiguous = false;

        auto considerNamespace = [&](const std::string &ns)
        {
            if (ns.empty())
                return;
            const auto candidate = ns + "::" + name;
            if (!hasAccessibleFunction(candidate))
                return;
            if (resolved && *resolved != candidate)
            {
                ambiguous = true;
                return;
            }
            resolved = candidate;
        };

        const auto visibleNamespaces = visibleCallableNamespacesForFile(location.file);
        for (const auto &ns : visibleNamespaces)
            considerNamespace(ns);

        if (!resolved)
        {
            const auto considerVisibleLeaf = [&](const auto &mapRef)
            {
                for (const auto &[key, symbol] : mapRef)
                {
                    (void)key;
                    if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                        continue;

                    const auto split = findLastTopLevelNamespaceSeparator(symbol.name);
                    const std::string owner = split == std::string::npos ? std::string{} : symbol.name.substr(0, split);
                    const std::string leaf = split == std::string::npos ? symbol.name : symbol.name.substr(split + 2);
                    if (leaf != name)
                        continue;
                    if (owner.empty() || std::find(visibleNamespaces.begin(), visibleNamespaces.end(), owner) == visibleNamespaces.end())
                        continue;

                    if (resolved && *resolved != symbol.name)
                    {
                        ambiguous = true;
                        return;
                    }
                    resolved = symbol.name;
                }
            };

            considerVisibleLeaf(privateFunctions_);
            if (!ambiguous)
                considerVisibleLeaf(functions_);
        }

        if (ambiguous)
            return std::nullopt;
        return resolved;
    }

    // Function: Analyzer::resolveUsingVariableName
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
    std::optional<std::string> Analyzer::resolveUsingVariableName(const std::string &name, const core::SourceLocation &location) const
    {
        if (hasTopLevelNamespaceSeparator(name))
            return std::nullopt;
        if (const auto aliasTarget = symbolAliasTargetForFile(name, location.file); aliasTarget)
        {
            for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
            {
                const auto found = it->find(*aliasTarget);
                if (found == it->end())
                    continue;
                if (!canAccessFileScopedDeclaration(found->second.isPrivate, found->second.sourceFile, location))
                    continue;
                return *aliasTarget;
            }
        }
        std::optional<std::string> resolved;
        for (const auto &ns : usingNamespacesForFile(location.file))
        {
            const auto candidate = ns + "::" + name;
            for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
            {
                const auto found = it->find(candidate);
                if (found == it->end())
                    continue;
                if (!canAccessFileScopedDeclaration(found->second.isPrivate, found->second.sourceFile, location))
                    continue;
                if (resolved && *resolved != candidate)
                    core::throwDiagnostic(location, "ambiguous using namespace variable: " + name);
                resolved = candidate;
                break;
            }
        }
        return resolved;
    }

    // Function: Analyzer::resolveUsingClassName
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
    std::optional<std::string> Analyzer::resolveUsingClassName(const std::string &name, const core::SourceLocation &location) const
    {
        if (hasTopLevelNamespaceSeparator(name))
            return std::nullopt;

        const auto isAccessibleClassLike = [&](const std::string &probe) -> bool
        {
            if (const auto it = classes_.find(probe); it != classes_.end())
                return canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            for (const auto &[privateKey, symbol] : privateClasses_)
            {
                (void)privateKey;
                if (symbol.name == probe && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    return true;
            }
            if (const auto it = typeTemplates_.find(probe); it != typeTemplates_.end())
                return canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            for (const auto &[privateKey, symbol] : privateTypeTemplates_)
            {
                (void)privateKey;
                if (symbol.name == probe && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    return true;
            }
            return false;
        };

        const auto directChildClassLike = [&](const std::string &ns, const std::string &leaf) -> std::optional<std::string>
        {
            if (ns.empty() || leaf.empty())
                return std::nullopt;
            const auto candidate = ns + "::" + leaf;
            if (isAccessibleClassLike(candidate))
                return candidate;
            return std::nullopt;
        };

        if (const auto symbolAlias = symbolAliasTargetForFile(name, location.file); symbolAlias)
        {
            if (isAccessibleClassLike(*symbolAlias))
                return *symbolAlias;
        }
        if (const auto namespaceAlias = aliasTargetForFile(name, location.file); namespaceAlias)
        {
            if (isAccessibleClassLike(*namespaceAlias))
                return *namespaceAlias;
            if (const auto child = directChildClassLike(*namespaceAlias, name))
                return child;
        }

        std::optional<std::string> resolved;
        for (const auto &ns : usingNamespacesForFile(location.file))
        {
            if (const auto candidate = directChildClassLike(ns, name))
            {
                if (resolved && *resolved != *candidate)
                    core::throwDiagnostic(location, "ambiguous using namespace struct: " + name);
                resolved = *candidate;
            }
        }

        if (!resolved)
        {
            const auto classLeaf = [](const std::string &qualified) -> std::string
            {
                const auto split = findLastTopLevelNamespaceSeparator(qualified);
                return split == std::string::npos ? qualified : qualified.substr(split + 2);
            };

            const auto considerVisibleLeaf = [&](const auto &table)
            {
                for (const auto &[key, symbol] : table)
                {
                    (void)key;
                    if (classLeaf(symbol.name) != name)
                        continue;
                    if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                        continue;
                    if (!isQualifiedNamespaceAccessible(symbol.name, location.file) && !rail::sema::imports::isRailCorePath(symbol.sourceFile))
                        continue;
                    if (resolved && *resolved != symbol.name)
                        core::throwDiagnostic(location, "ambiguous using namespace struct: " + name);
                    resolved = symbol.name;
                }
            };

            considerVisibleLeaf(privateClasses_);
            considerVisibleLeaf(classes_);
            considerVisibleLeaf(privateTypeTemplates_);
            considerVisibleLeaf(typeTemplates_);
        }
        return resolved;
    }

    // Function: Analyzer::resolveUsingEnumName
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
    std::optional<std::string> Analyzer::resolveUsingEnumName(const std::string &name, const core::SourceLocation &location) const
    {
        if (hasTopLevelNamespaceSeparator(name))
            return std::nullopt;
        if (const auto aliasTarget = symbolAliasTargetForFile(name, location.file); aliasTarget)
        {
            bool accessible = false;
            if (const auto it = enums_.find(*aliasTarget); it != enums_.end())
                accessible = canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            if (!accessible)
            {
                for (const auto &[privateKey, symbol] : privateEnums_)
                {
                    (void)privateKey;
                    if (symbol.name == *aliasTarget && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    {
                        accessible = true;
                        break;
                    }
                }
            }
            if (accessible)
                return *aliasTarget;
        }
        if (const auto symbolAlias = symbolAliasTargetForFile(name, location.file); symbolAlias)
        {
            bool accessible = false;
            if (const auto it = enums_.find(*symbolAlias); it != enums_.end())
                accessible = canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            if (!accessible)
            {
                for (const auto &[privateKey, symbol] : privateEnums_)
                {
                    (void)privateKey;
                    if (symbol.name == *symbolAlias && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    {
                        accessible = true;
                        break;
                    }
                }
            }
            if (accessible)
                return *symbolAlias;
        }
        if (const auto namespaceAlias = aliasTargetForFile(name, location.file); namespaceAlias)
        {
            bool accessible = false;
            if (const auto it = enums_.find(*namespaceAlias); it != enums_.end())
                accessible = canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            if (!accessible)
            {
                for (const auto &[privateKey, symbol] : privateEnums_)
                {
                    (void)privateKey;
                    if (symbol.name == *namespaceAlias && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    {
                        accessible = true;
                        break;
                    }
                }
            }
            if (accessible)
                return *namespaceAlias;
        }

        std::optional<std::string> resolved;
        for (const auto &ns : usingNamespacesForFile(location.file))
        {
            const auto candidate = ns + "::" + name;
            bool accessible = false;
            if (const auto it = enums_.find(candidate); it != enums_.end())
                accessible = canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            if (!accessible)
            {
                for (const auto &[privateKey, symbol] : privateEnums_)
                {
                    (void)privateKey;
                    if (symbol.name == candidate && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    {
                        accessible = true;
                        break;
                    }
                }
            }
            if (!accessible)
                continue;
            if (resolved && *resolved != candidate)
                core::throwDiagnostic(location, "ambiguous using namespace enum: " + name);
            resolved = candidate;
        }
        return resolved;
    }

    // Function: Analyzer::resolveUsingTypeAliasName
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
    std::optional<std::string> Analyzer::resolveUsingTypeAliasName(const std::string &name, const core::SourceLocation &location) const
    {
        if (hasTopLevelNamespaceSeparator(name))
            return std::nullopt;
        if (const auto aliasTarget = symbolAliasTargetForFile(name, location.file); aliasTarget)
        {
            bool accessible = false;
            if (const auto it = typeAliases_.find(*aliasTarget); it != typeAliases_.end())
                accessible = canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            if (!accessible)
            {
                for (const auto &[privateKey, symbol] : privateTypeAliases_)
                {
                    (void)privateKey;
                    if (symbol.name == *aliasTarget && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    {
                        accessible = true;
                        break;
                    }
                }
            }
            if (accessible)
                return *aliasTarget;
        }
        if (const auto symbolAlias = symbolAliasTargetForFile(name, location.file); symbolAlias)
        {
            bool accessible = false;
            if (const auto it = typeAliases_.find(*symbolAlias); it != typeAliases_.end())
                accessible = canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            if (!accessible)
            {
                for (const auto &[privateKey, symbol] : privateTypeAliases_)
                {
                    (void)privateKey;
                    if (symbol.name == *symbolAlias && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    {
                        accessible = true;
                        break;
                    }
                }
            }
            if (accessible)
                return *symbolAlias;
        }
        if (const auto namespaceAlias = aliasTargetForFile(name, location.file); namespaceAlias)
        {
            bool accessible = false;
            if (const auto it = typeAliases_.find(*namespaceAlias); it != typeAliases_.end())
                accessible = canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            if (!accessible)
            {
                for (const auto &[privateKey, symbol] : privateTypeAliases_)
                {
                    (void)privateKey;
                    if (symbol.name == *namespaceAlias && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    {
                        accessible = true;
                        break;
                    }
                }
            }
            if (accessible)
                return *namespaceAlias;
        }

        std::optional<std::string> resolved;
        for (const auto &ns : usingNamespacesForFile(location.file))
        {
            const auto candidate = ns + "::" + name;
            bool accessible = false;
            if (const auto it = typeAliases_.find(candidate); it != typeAliases_.end())
                accessible = canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            if (!accessible)
            {
                for (const auto &[privateKey, symbol] : privateTypeAliases_)
                {
                    (void)privateKey;
                    if (symbol.name == candidate && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    {
                        accessible = true;
                        break;
                    }
                }
            }
            if (!accessible)
                continue;
            if (resolved && *resolved != candidate)
                core::throwDiagnostic(location, "ambiguous using namespace type alias: " + name);
            resolved = candidate;
        }
        return resolved;
    }

    bool Analyzer::isAccessibleEnumTypeName(const std::string &name, const core::SourceLocation &location) const
    {
        if (name.empty())
            return false;

        auto probeOne = [&](const std::string &candidate) -> bool
        {
            if (candidate.empty())
                return false;
            if (const auto it = enums_.find(candidate); it != enums_.end())
                return canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            const std::string privateKey = location.file + "::" + candidate;
            if (const auto it = privateEnums_.find(privateKey); it != privateEnums_.end())
                return canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
            for (const auto &[key, symbol] : privateEnums_)
            {
                (void)key;
                if (symbol.name == candidate && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    return true;
            }
            return false;
        };

        std::vector<std::string> candidates;
        candidates.push_back(name);
        if (const auto resolved = resolveUsingEnumName(name, location); resolved)
        {
            if (std::find(candidates.begin(), candidates.end(), *resolved) == candidates.end())
                candidates.push_back(*resolved);
        }
        if (const auto leafPos = findLastTopLevelNamespaceSeparator(name); leafPos != std::string::npos)
        {
            const auto leaf = name.substr(leafPos + 2);
            if (std::find(candidates.begin(), candidates.end(), leaf) == candidates.end())
                candidates.push_back(leaf);
        }

        for (const auto &candidate : candidates)
        {
            if (probeOne(candidate))
                return true;
        }
        return false;
    }

    core::TypeRef Analyzer::lowerEnumType(const core::TypeRef &type, const core::SourceLocation &location) const
    {
        core::TypeRef out = type;
        if (out.kind == core::BuiltinTypeKind::Array)
        {
            auto element = lowerEnumType(out.arrayElementType(), location);
            out.elementType = std::make_shared<core::TypeRef>(element);
            out.elementKind = element.kind;
            out.elementName = element.name;
            return out;
        }
        if (out.kind == core::BuiltinTypeKind::Map)
        {
            out.keyType = std::make_shared<core::TypeRef>(lowerEnumType(out.mapKeyType(), location));
            out.valueType = std::make_shared<core::TypeRef>(lowerEnumType(out.mapValueType(), location));
            return out;
        }
        for (auto &arg : out.genericArguments)
            arg = lowerEnumType(arg, location);
        if (out.kind == core::BuiltinTypeKind::Class && out.pointerDepth == 0 && out.genericArguments.empty() && !out.name.empty() && isAccessibleEnumTypeName(out.name, location))
            return core::TypeRef{core::BuiltinTypeKind::Int, ""};
        return out;
    }

    // Function: Analyzer::resolveAliasType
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
    core::TypeRef Analyzer::resolveAliasType(const core::TypeRef &type, const core::SourceLocation &location) const
    {
        std::unordered_set<std::string> active;
        // Function: std::function<core::TypeRef
        // Area: semantic analysis and symbol resolution.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        std::function<core::TypeRef(const core::TypeRef &)> resolveOne = [&](const core::TypeRef &input) -> core::TypeRef
        {
            core::TypeRef out = input;
            for (auto &arg : out.genericArguments)
                arg = resolveOne(arg);
            if (out.kind == core::BuiltinTypeKind::Array)
            {
                auto resolvedElem = resolveOne(out.arrayElementType());
                out.elementKind = resolvedElem.kind;
                out.elementName = resolvedElem.name;
                out.elementType = std::make_shared<core::TypeRef>(resolvedElem);
                return out;
            }
            if (out.kind == core::BuiltinTypeKind::Map)
            {
                auto resolvedKey = resolveOne(out.mapKeyType());
                auto resolvedValue = resolveOne(out.mapValueType());
                out.keyType = std::make_shared<core::TypeRef>(resolvedKey);
                out.valueType = std::make_shared<core::TypeRef>(resolvedValue);
                return out;
            }
            if (out.kind != core::BuiltinTypeKind::Class || out.name.empty())
                return out;

            std::string key = out.name;
            if (hasTopLevelNamespaceSeparator(key))
                key = expandQualifiedAlias(key, location);
            if (!hasTopLevelNamespaceSeparator(key))
            {
                if (const auto localClass = resolveLocalClassName(key); localClass)
                    key = *localClass;
            }
            if (!hasTopLevelNamespaceSeparator(key))
            {
                if (const auto resolvedAlias = resolveUsingTypeAliasName(key, location); resolvedAlias)
                    key = *resolvedAlias;
            }
            if (!hasTopLevelNamespaceSeparator(key))
            {
                if (const auto resolvedClass = resolveUsingClassName(key, location); resolvedClass)
                    key = *resolvedClass;
            }

            if (key != out.name)
                out.name = key;

            const TypeAliasSymbol *alias = nullptr;
            const std::string privateKey = location.file + "::" + key;
            if (const auto it = privateTypeAliases_.find(privateKey); it != privateTypeAliases_.end())
                alias = &it->second;
            else
            {
                for (const auto &[entryKey, symbol] : privateTypeAliases_)
                {
                    (void)entryKey;
                    if (symbol.name == key && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                    {
                        alias = &symbol;
                        break;
                    }
                }
                if (alias == nullptr)
                {
                    if (const auto it = typeAliases_.find(key); it != typeAliases_.end())
                        alias = &it->second;
                }
            }

            if (alias == nullptr)
                return out;

            if (!active.insert(alias->name).second)
                core::throwDiagnostic(location, "cyclic type alias detected: " + alias->name);

            auto resolved = resolveOne(alias->targetType);
            active.erase(alias->name);
            resolved.pointerDepth += out.pointerDepth;
            return resolved;
        };
        return resolveOne(type);
    }

    // Function: Analyzer::resolveUsingQualifiedType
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
    void Analyzer::resolveUsingQualifiedType(core::TypeRef &type, const std::string &file) const
    {
        const core::SourceLocation location{file, 1, 1};
        for (auto &arg : type.genericArguments)
            resolveUsingQualifiedType(arg, file);
        if (type.kind == core::BuiltinTypeKind::Class && !type.name.empty())
        {
            auto sameFileClassLike = [&](const std::string &leaf) -> std::optional<std::string>
            {
                auto classLeaf = [](const std::string &qualified) -> std::string
                {
                    const auto split = findLastTopLevelNamespaceSeparator(qualified);
                    const std::string rawLeaf = split == std::string::npos ? qualified : qualified.substr(split + 2);
                    const auto generic = rawLeaf.find('<');
                    return generic == std::string::npos ? rawLeaf : rawLeaf.substr(0, generic);
                };

                std::optional<std::string> resolved;
                for (const auto &[privateKey, symbol] : privateClasses_)
                {
                    (void)privateKey;
                    if (symbol.sourceFile != file)
                        continue;
                    if (classLeaf(symbol.name) != leaf)
                        continue;
                    if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                        continue;
                    if (resolved && *resolved != symbol.name)
                        core::throwDiagnostic(location, "ambiguous type in file: " + leaf);
                    resolved = symbol.name;
                }
                for (const auto &[key, symbol] : classes_)
                {
                    (void)key;
                    if (symbol.sourceFile != file)
                        continue;
                    if (classLeaf(symbol.name) != leaf)
                        continue;
                    if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                        continue;
                    if (resolved && *resolved != symbol.name)
                        core::throwDiagnostic(location, "ambiguous type in file: " + leaf);
                    resolved = symbol.name;
                }
                for (const auto &[privateKey, symbol] : privateTypeTemplates_)
                {
                    (void)privateKey;
                    if (symbol.sourceFile != file)
                        continue;
                    if (classLeaf(symbol.name) != leaf)
                        continue;
                    if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                        continue;
                    if (resolved && *resolved != symbol.name)
                        core::throwDiagnostic(location, "ambiguous type in file: " + leaf);
                    resolved = symbol.name;
                }
                for (const auto &[key, symbol] : typeTemplates_)
                {
                    (void)key;
                    if (symbol.sourceFile != file)
                        continue;
                    if (classLeaf(symbol.name) != leaf)
                        continue;
                    if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                        continue;
                    if (resolved && *resolved != symbol.name)
                        core::throwDiagnostic(location, "ambiguous type in file: " + leaf);
                    resolved = symbol.name;
                }
                return resolved;
            };

            const std::string originalName = type.name;
            const std::string family = canonicalClassFamilyName(originalName);
            const bool nameWasSpecialized = family != originalName;
            const bool familyQualified = hasTopLevelNamespaceSeparator(family);

            std::optional<std::string> resolvedFamily;
            if (familyQualified)
            {
                const std::string expandedFamily = expandQualifiedAlias(family, location);
                if (expandedFamily != family)
                    resolvedFamily = expandedFamily;
            }
            if (!resolvedFamily)
            {
                if (const auto resolvedLocal = sameFileClassLike(family); resolvedLocal)
                    resolvedFamily = *resolvedLocal;
                else if (!familyQualified)
                {
                    if (const auto resolvedAlias = resolveUsingTypeAliasName(family, location); resolvedAlias)
                        resolvedFamily = *resolvedAlias;
                    else if (const auto resolved = resolveUsingClassName(family, location); resolved)
                        resolvedFamily = *resolved;
                }
            }

            if (resolvedFamily)
            {
                type.name = *resolvedFamily;
                if (nameWasSpecialized || !type.genericArguments.empty())
                    type.name = concretizeClassTypeName(type);
            }
        }
        if (type.kind == core::BuiltinTypeKind::TypeQuery && !type.name.empty() && !hasTopLevelNamespaceSeparator(type.name))
        {
            if (const auto resolved = resolveUsingVariableName(type.name, location); resolved)
                type.name = *resolved;
        }
        if (type.kind == core::BuiltinTypeKind::Array)
        {
            auto element = type.arrayElementType();
            resolveUsingQualifiedType(element, file);
            type.elementKind = element.kind;
            type.elementName = element.name;
            type.elementType = std::make_shared<core::TypeRef>(element);
        }
        if (type.kind == core::BuiltinTypeKind::Map)
        {
            auto key = type.mapKeyType();
            auto value = type.mapValueType();
            resolveUsingQualifiedType(key, file);
            resolveUsingQualifiedType(value, file);
            type.keyType = std::make_shared<core::TypeRef>(key);
            type.valueType = std::make_shared<core::TypeRef>(value);
        }
    }

    // Function: Analyzer::resolveTypeChainingQuery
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
    core::TypeRef Analyzer::resolveTypeChainingQuery(const std::string &encoded, const core::SourceLocation &location) const
    {
        const auto parts = splitTypeChainingQuery(encoded);
        if (parts.size() < 2)
            core::throwDiagnostic(location, "invalid chained type query");

        core::TypeRef current{core::BuiltinTypeKind::Class, parts.front()};
        current = resolveAliasType(current, location);
        validateKnownType(current, location);

        for (std::size_t i = 1; i < parts.size(); ++i)
        {
            if (current.kind != core::BuiltinTypeKind::Class)
                core::throwDiagnostic(location, "type chaining requires each method to return a struct type before the next step");

            const auto &klass = requireClass(current.name, location);
            std::string chainedMethodName = parts[i];
            if (chainedMethodName == "init")
            {
                const std::string ctorName = shortClassName(klass.name);
                if (!methodOverloadCandidates(klass, ctorName).empty())
                    chainedMethodName = ctorName;
            }
            const auto candidates = methodOverloadCandidates(klass, chainedMethodName);
            const ast::MemberFunctionDecl *decl = nullptr;
            for (const auto *candidate : candidates)
            {
                if (candidate == nullptr || !candidate->parameters.empty())
                    continue;
                if (decl != nullptr)
                    core::throwDiagnostic(location, "ambiguous chained type method: " + parts[i]);
                decl = candidate;
            }
            if (decl == nullptr)
                core::throwDiagnostic(location, "unknown chained type method '" + parts[i] + "' for '" + klass.name + "'");
            current = resolveAliasType(decl->returnType, decl->location);
            validateKnownType(current, decl->location);
        }

        return current;
    }

    void Analyzer::validateKnownType(const core::TypeRef &type,
                                     const core::SourceLocation &location,
                                     const std::unordered_set<std::string> *templateParameters) const
    {
        const auto isAccessibleClassTemplateLike = [&](const std::string &probe) -> bool
        {
            auto probeOne = [&](const std::string &candidate) -> bool
            {
                if (candidate.empty())
                    return false;
                if (const auto local = resolveLocalClassName(candidate); local)
                {
                    const std::string localPrivateKey = location.file + "::" + *local;
                    if (const auto privateIt = privateClasses_.find(localPrivateKey); privateIt != privateClasses_.end())
                        return canAccessFileScopedDeclaration(privateIt->second.isPrivate, privateIt->second.sourceFile, location);
                    if (const auto it = classes_.find(*local); it != classes_.end())
                        return canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
                }
                if (const auto it = classes_.find(candidate); it != classes_.end())
                    return canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
                for (const auto &[privateKey, symbol] : privateClasses_)
                {
                    (void)privateKey;
                    if (symbol.name == candidate && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                        return true;
                }
                if (const auto it = typeTemplates_.find(candidate); it != typeTemplates_.end())
                    return canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location);
                for (const auto &[privateKey, symbol] : privateTypeTemplates_)
                {
                    (void)privateKey;
                    if (symbol.name == candidate && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                        return true;
                }
                return false;
            };

            if (probe.empty())
                return false;
            if (probeOne(probe))
                return true;

            const std::string expanded = expandQualifiedAlias(probe, location);
            if (expanded != probe && probeOne(expanded))
                return true;

            const std::string family = canonicalClassFamilyName(probe);
            if (family != probe && probeOne(family))
                return true;

            const auto leafPos = findLastTopLevelNamespaceSeparator(probe);
            if (leafPos != std::string::npos)
            {
                const std::string leaf = probe.substr(leafPos + 2);
                const std::string nested = probe + "::" + leaf;
                if (probeOne(nested))
                    return true;

                const std::string expandedNested = expanded + "::" + leaf;
                if (expandedNested != nested && probeOne(expandedNested))
                    return true;
            }
            return false;
        };

        // Function: std::function<void
        // Area: semantic analysis and symbol resolution.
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
        std::function<void(const core::TypeRef &)> validateOne = [&](const core::TypeRef &current)
        {
            for (const auto &arg : current.genericArguments)
                validateOne(arg);

            if (current.kind == core::BuiltinTypeKind::Array)
            {
                validateOne(current.arrayElementType());
                return;
            }
            if (current.kind == core::BuiltinTypeKind::Map)
            {
                validateOne(current.mapKeyType());
                validateOne(current.mapValueType());
                return;
            }
            if (current.kind == core::BuiltinTypeKind::TypeQuery)
            {
                validateOne(resolveTypeQuery(current, location));
                return;
            }
            if (current.kind != core::BuiltinTypeKind::Class || current.name.empty())
                return;
            if (templateParameters != nullptr && templateParameters->contains(current.name))
                return;
            if (isLikelyTemplatePlaceholderType(current) || isStructRefPlaceholderType(current))
                return;
            if (isAccessibleClassTemplateLike(current.name))
                return;
            if (isAccessibleEnumTypeName(current.name, location))
                return;

            const auto family = canonicalClassFamilyName(current.name);
            if (family != current.name && isAccessibleClassTemplateLike(family))
                return;

            if (const auto resolved = resolveUsingClassName(current.name, location); resolved)
            {
                if (isAccessibleClassTemplateLike(*resolved))
                    return;
                const auto resolvedFamily = canonicalClassFamilyName(*resolved);
                if (resolvedFamily != *resolved && isAccessibleClassTemplateLike(resolvedFamily))
                    return;
            }

            core::throwDiagnostic(location, "unknown type: " + current.name);
        };

        validateOne(type);
    }

    // Function: Analyzer::resolveUsingQualifiedTypes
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
    void Analyzer::resolveUsingQualifiedTypes(ast::Program &program)
    {
        for (auto &decl : program.declarations)
        {
            if (auto *ext = dynamic_cast<ast::ExternDecl *>(decl.get()))
            {
                resolveUsingQualifiedType(ext->returnType, ext->location.file);
                for (auto &param : ext->parameters)
                    resolveUsingQualifiedType(param.type, ext->location.file);
            }
            else if (auto *fn = dynamic_cast<ast::FunctionDecl *>(decl.get()))
            {
                resolveUsingQualifiedType(fn->returnType, fn->location.file);
                for (auto &param : fn->parameters)
                    resolveUsingQualifiedType(param.type, fn->location.file);
            }
            else if (auto *global = dynamic_cast<ast::GlobalVarDecl *>(decl.get()))
            {
                resolveUsingQualifiedType(global->type, global->location.file);
            }
            else if (auto *klass = dynamic_cast<ast::ClassDecl *>(decl.get()))
            {
                for (auto &field : klass->fields)
                    resolveUsingQualifiedType(field.type, klass->location.file);
                for (auto &method : klass->methods)
                {
                    resolveUsingQualifiedType(method.returnType, method.location.file);
                    for (auto &param : method.parameters)
                        resolveUsingQualifiedType(param.type, method.location.file);
                }
            }
            else if (auto *tmpl = dynamic_cast<ast::TypeTemplateDecl *>(decl.get()))
            {
                for (auto &field : tmpl->fields)
                    resolveUsingQualifiedType(field.type, tmpl->location.file);
                for (auto &method : tmpl->methods)
                {
                    resolveUsingQualifiedType(method.returnType, method.location.file);
                    for (auto &param : method.parameters)
                        resolveUsingQualifiedType(param.type, method.location.file);
                }
            }
            else if (auto *typeAlias = dynamic_cast<ast::TypeAliasDecl *>(decl.get()))
            {
                resolveUsingQualifiedType(typeAlias->targetType, typeAlias->location.file);
            }
        }
    }

}
