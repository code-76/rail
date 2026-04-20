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
 *   Top-level build orchestration for IR modules, objects, executables, and shared outputs.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * Code generation guide:
 *   - Coordinates whole-program lowering and LLVM module finalization.
 *   - Comments highlight phase boundaries so code generation stays understandable even as lowering coverage grows.
 *   - Performance-sensitive emission logic should remain close to specialized helpers rather than expanding this coordinator unnecessarily.
 */

#include "unit.hpp"
#include "detail.hpp"
#include "rail/codegen/internal/memory_ops.hpp"
#include "rail/core/progress.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <exception>
#include <cstdlib>
#include <iostream>
#include <llvm/ADT/StringMap.h>
#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/IR/DiagnosticInfo.h>
#include <llvm/IR/DiagnosticPrinter.h>
#include <llvm/Support/raw_ostream.h>
#include <unistd.h>

/*
 * Section map:
 *   1. File-local helpers and utility routines.
 *   2. Main subsystem implementation entry points.
 *   3. Supporting logic kept close to the code it serves for easier maintenance.
 *
 * Reading tip:
 *   Start with the public-facing entry functions, then work downward into the helper routines they call.
 */

namespace rail::codegen
{

    namespace
    {
        [[nodiscard]] bool envFlagEnabled(const char *name);

        void silenceNonErrorLLVMDiagnostics(const llvm::DiagnosticInfo *diagnostic, void *)
        {
            if (diagnostic == nullptr)
                return;

            const bool verbose = envFlagEnabled("RAIL_VERBOSE");
            if (!verbose && diagnostic->getSeverity() != llvm::DS_Error)
                return;

            auto &stream = llvm::errs();
            stream << llvm::LLVMContext::getDiagnosticMessagePrefix(diagnostic->getSeverity()) << ": ";
            llvm::DiagnosticPrinterRawOStream printer(stream);
            diagnostic->print(printer);
            stream << '\n';
        }

        [[nodiscard]] bool envFlagEnabled(const char *name)
        {
            const char *value = std::getenv(name);
            if (value == nullptr || *value == '\0')
                return false;
            const std::string_view text(value);
            return text != "0" && text != "false" && text != "FALSE" && text != "off" && text != "OFF";
        }

        [[nodiscard]] bool containsUnresolvedAnyForCodegen(const rail::core::TypeRef &type)
        {
            if (type.kind == rail::core::BuiltinTypeKind::Unknown)
                return true;
            if (type.elementType && containsUnresolvedAnyForCodegen(*type.elementType))
                return true;
            if (type.keyType && containsUnresolvedAnyForCodegen(*type.keyType))
                return true;
            if (type.valueType && containsUnresolvedAnyForCodegen(*type.valueType))
                return true;
            for (const auto &arg : type.genericArguments)
            {
                if (containsUnresolvedAnyForCodegen(arg))
                    return true;
            }
            return false;
        }

        [[nodiscard]] bool functionHasDeferredAnyForCodegen(const rail::ast::FunctionDecl &function)
        {
            if (containsUnresolvedAnyForCodegen(function.returnType))
                return true;
            for (const auto &param : function.parameters)
            {
                if (!param.isVariadic && containsUnresolvedAnyForCodegen(param.type))
                    return true;
            }
            return false;
        }

        [[nodiscard]] bool hasFunctionAnnotation(const std::vector<rail::ast::Annotation> &annotations, const std::string &name)
        {
            for (const auto &ann : annotations)
            {
                if (ann.name == name)
                    return true;
            }
            return false;
        }

        [[nodiscard]] const rail::ast::FunctionDecl *findAnnotatedEntryFunction(const rail::ast::Program &program)
        {
            for (const auto &decl : program.declarations)
            {
                const auto *function = dynamic_cast<const rail::ast::FunctionDecl *>(decl.get());
                if (function == nullptr)
                    continue;
                if (hasFunctionAnnotation(function->annotations, "entry"))
                    return function;
            }
            return nullptr;
        }

        void collectAnnotationLinkProfiles(const rail::ast::Program &program, std::vector<std::string> &profiles)
        {
            std::unordered_set<std::string> seen(profiles.begin(), profiles.end());
            for (const auto &decl : program.declarations)
            {
                const auto *function = dynamic_cast<const rail::ast::FunctionDecl *>(decl.get());
                if (function == nullptr)
                    continue;
                for (const auto &ann : function->annotations)
                {
                    if (ann.name != "link" || ann.argument.empty())
                        continue;
                    if (seen.insert(ann.argument).second)
                        profiles.push_back(ann.argument);
                }
            }
        }

        [[nodiscard]] std::string buildHostTargetFeatures()
        {
            auto features = llvm::sys::getHostCPUFeatures();

            std::string out;
            bool first = true;
            for (const auto &feature : features)
            {
                if (!first)
                    out.push_back(',');
                out.push_back(feature.getValue() ? '+' : '-');
                out += feature.getKey().str();
                first = false;
            }
            return out;
        }

        [[nodiscard]] llvm::CodeGenOptLevel toLLVMCodeGenOptLevel(OptimizationMode mode)
        {
            switch (mode)
            {
            case OptimizationMode::O1:
                return llvm::CodeGenOptLevel::Less;
            case OptimizationMode::O2:
                return llvm::CodeGenOptLevel::Default;
            case OptimizationMode::O3:
            case OptimizationMode::Ox:
                return llvm::CodeGenOptLevel::Aggressive;
            case OptimizationMode::None:
            case OptimizationMode::O0:
            default:
                return llvm::CodeGenOptLevel::None;
            }
        }

        [[nodiscard]] bool isAtLeastO2(OptimizationMode mode)
        {
            return mode == OptimizationMode::O2 || mode == OptimizationMode::O3 || mode == OptimizationMode::Ox;
        }

        [[nodiscard]] std::string quoteShellArg(const std::string &value)
        {
            std::string out = "\"";
            for (const char c : value)
            {
                if (c == '\\' || c == '"')
                    out.push_back('\\');
                out.push_back(c);
            }
            out.push_back('"');
            return out;
        }



        [[nodiscard]] std::unique_ptr<llvm::TargetMachine> createTunedTargetMachine(const llvm::Target &target,
                                                                                    const llvm::Triple &triple,
                                                                                    bool positionIndependent,
                                                                                    OptimizationMode optimizationMode,
                                                                                    BuildProfile buildProfile,
                                                                                    bool fastNo,
                                                                                    bool stripOutput,
                                                                                    const std::string &requestedCpu)
        {
            llvm::TargetOptions targetOptions;
            const bool useLeanSections = buildProfile == BuildProfile::Release || fastNo || stripOutput;
            if (useLeanSections)
            {
                targetOptions.FunctionSections = 1;
                targetOptions.DataSections = 1;
                targetOptions.UniqueSectionNames = 1;
            }
            if (buildProfile == BuildProfile::Release || fastNo)
            {
                targetOptions.EnableIPRA = isAtLeastO2(optimizationMode) ? 1 : 0;
                if (optimizationMode == OptimizationMode::Ox)
                    targetOptions.LoopAlignment = 32u;
                else if (optimizationMode == OptimizationMode::O3)
                    targetOptions.LoopAlignment = 32u;
                else
                    targetOptions.LoopAlignment = 0u;
            }
            const auto relocModel = positionIndependent ? std::optional<llvm::Reloc::Model>(llvm::Reloc::PIC_) : std::nullopt;

            std::string cpu = requestedCpu;
            std::string features;
            if (cpu.empty() || cpu == "native" || cpu == "host")
            {
                cpu = llvm::sys::getHostCPUName().str();
                if (cpu.empty())
                    cpu = "generic";
                if (cpu != "generic")
                    features = buildHostTargetFeatures();
            }
            else if (cpu == "generic")
            {
                features.clear();
            }
            return std::unique_ptr<llvm::TargetMachine>(
                target.createTargetMachine(triple,
                                           cpu,
                                           features,
                                           targetOptions,
                                           relocModel,
                                           std::nullopt,
                                           toLLVMCodeGenOptLevel(optimizationMode)));
        }
    }


        struct LoweringPlan
        {
            std::vector<ast::ClassDecl *> classes;
            std::vector<ast::EnumDecl *> enums;
            std::vector<ast::GlobalVarDecl *> globals;
            std::vector<const ast::ExternDecl *> externs;
            std::vector<const ast::FunctionDecl *> abiFunctions;
            std::vector<const ast::FunctionDecl *> loweredFunctions;
            const ast::FunctionDecl *entryFunction{nullptr};
        };

        struct VerbosePhase
        {
            bool enabled{false};
            std::string label;
            std::chrono::steady_clock::time_point startedAt{};
            int uncaughtAtStart{0};

            VerbosePhase(bool enabledIn, std::string labelIn)
                : enabled(enabledIn), label(std::move(labelIn)), startedAt(std::chrono::steady_clock::now()), uncaughtAtStart(std::uncaught_exceptions())
            {
                if (enabled)
                    std::cerr << "rail: codegen " << label << "..." << '\n';
            }

            ~VerbosePhase()
            {
                if (!enabled || std::uncaught_exceptions() != uncaughtAtStart)
                    return;
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startedAt).count();
                std::cerr << "rail: codegen " << label << " done in " << elapsed << " ms" << '\n';
            }
        };

        [[nodiscard]] LoweringPlan buildLoweringPlan(ast::Program &program)
        {
            LoweringPlan plan;
            plan.classes.reserve(program.declarations.size());
            plan.enums.reserve(program.declarations.size());
            plan.globals.reserve(program.declarations.size());
            plan.externs.reserve(program.declarations.size());
            plan.abiFunctions.reserve(program.declarations.size());
            plan.loweredFunctions.reserve(program.declarations.size());

            for (auto &decl : program.declarations)
            {
                if (auto *klass = dynamic_cast<ast::ClassDecl *>(decl.get()))
                {
                    plan.classes.push_back(klass);
                    continue;
                }
                if (auto *enumDecl = dynamic_cast<ast::EnumDecl *>(decl.get()))
                {
                    plan.enums.push_back(enumDecl);
                    continue;
                }
                if (auto *global = dynamic_cast<ast::GlobalVarDecl *>(decl.get()))
                {
                    plan.globals.push_back(global);
                    continue;
                }
                if (const auto *externDecl = dynamic_cast<const ast::ExternDecl *>(decl.get()))
                {
                    plan.externs.push_back(externDecl);
                    continue;
                }
                if (const auto *function = dynamic_cast<const ast::FunctionDecl *>(decl.get()))
                {
                    if (plan.entryFunction == nullptr && hasFunctionAnnotation(function->annotations, "entry"))
                        plan.entryFunction = function;
                    if (!function->templateParameters.empty())
                        continue;
                    if (functionHasDeferredAnyForCodegen(*function))
                        continue;
                    plan.abiFunctions.push_back(function);
                    plan.loweredFunctions.push_back(function);
                }
            }

            return plan;
        }


        struct ReachableBodies
        {
            std::vector<const ast::FunctionDecl *> loweredFunctions;
            std::unordered_set<const ast::FunctionDecl *> functionSet;
            std::unordered_set<const ast::MemberFunctionDecl *> methodSet;
        };

        [[nodiscard]] ReachableBodies selectReachableBodies(const ast::Program &program,
                                                           const LoweringPlan &plan,
                                                           const CompileOptions &options,
                                                           const std::unordered_map<std::string, ClassLayout> &classes)
        {
            ReachableBodies reachable;

            std::unordered_map<std::string, const ast::FunctionDecl *> functionDeclsByKey;
            std::unordered_map<std::string, const ast::MemberFunctionDecl *> staticMethodDeclsByKey;
            functionDeclsByKey.reserve(plan.loweredFunctions.size());
            for (const auto *function : plan.loweredFunctions)
                functionDeclsByKey.emplace(codegenFunctionKey(function->name, function->parameters), function);

            for (const auto &decl : program.declarations)
            {
                const auto *klass = dynamic_cast<const ast::ClassDecl *>(decl.get());
                if (klass == nullptr)
                    continue;
                for (const auto &method : klass->methods)
                {
                    if (!method.isStatic || method.isExtern)
                        continue;
                    const std::string logicalName = klass->name + "::" + method.name;
                    staticMethodDeclsByKey.emplace(codegenFunctionKey(logicalName, method.parameters), &method);
                }
            }

            std::deque<const ast::FunctionDecl *> pendingFunctions;
            std::deque<const ast::MemberFunctionDecl *> pendingMethods;

            const auto enqueueFunctionDecl = [&](const ast::FunctionDecl *function) -> void
            {
                if (function == nullptr || function->body == nullptr)
                    return;
                if (!reachable.functionSet.insert(function).second)
                    return;
                reachable.loweredFunctions.push_back(function);
                pendingFunctions.push_back(function);
            };

            const auto enqueueMethodDecl = [&](const ast::MemberFunctionDecl *method) -> void
            {
                if (method == nullptr || method->body == nullptr || method->isExtern)
                    return;
                if (!reachable.methodSet.insert(method).second)
                    return;
                pendingMethods.push_back(method);
            };

            const auto enqueueFunctionByLookup = [&](const std::string &lookupKey)
            {
                const auto resolvedKey = resolveCodegenFunctionLookupKey(functionDeclsByKey, lookupKey);
                if (!resolvedKey.empty())
                {
                    const auto it = functionDeclsByKey.find(resolvedKey);
                    if (it != functionDeclsByKey.end())
                        enqueueFunctionDecl(it->second);
                    return;
                }
                const auto resolvedStaticKey = resolveCodegenFunctionLookupKey(staticMethodDeclsByKey, lookupKey);
                if (resolvedStaticKey.empty())
                    return;
                const auto it = staticMethodDeclsByKey.find(resolvedStaticKey);
                if (it != staticMethodDeclsByKey.end())
                    enqueueMethodDecl(it->second);
            };

            const auto enqueueImplicitFactoryForTypes = [&](const core::TypeRef &actualType,
                                                            const core::TypeRef &expectedType,
                                                            const core::SourceLocation &location)
            {
                if (!expectedType.isClass() || actualType == expectedType)
                    return;

                const std::string factoryName = expectedType.name + "::from";
                const auto conversionCost = [&](const core::TypeRef &expectedParam) -> int
                {
                    if (actualType == expectedParam)
                        return 0;
                    if (actualType.isNumeric() && expectedParam.isNumeric())
                    {
                        if ((actualType.isFloat() || actualType.isDouble()) && (expectedParam.isFloat() || expectedParam.isDouble()))
                            return 1;
                        if ((actualType.isFloat() || actualType.isDouble()) != (expectedParam.isFloat() || expectedParam.isDouble()))
                            return 3;
                        if ((actualType.isLong() && expectedParam.kind == core::BuiltinTypeKind::Int) ||
                            (actualType.kind == core::BuiltinTypeKind::Int && expectedParam.isLong()))
                            return 1;
                        if (actualType.isUInt() != expectedParam.isUInt())
                            return 2;
                        return 1;
                    }
                    if (actualType.isArray() && expectedParam.isPointer())
                        return 1;
                    if ((actualType.isPointer() && (expectedParam.isInt() || expectedParam.isUInt())) ||
                        (expectedParam.isPointer() && (actualType.isInt() || actualType.isUInt())))
                        return 4;
                    if (actualType.kind == core::BuiltinTypeKind::Unknown || expectedParam.kind == core::BuiltinTypeKind::Unknown)
                        return 6;
                    return 8;
                };

                const ast::FunctionDecl *best = nullptr;
                int bestScore = 0;
                bool tied = false;
                for (const auto *function : plan.loweredFunctions)
                {
                    if (function == nullptr || function->name != factoryName || function->parameters.size() != 1)
                        continue;
                    if (!(core::isImplicitlyConvertible(function->returnType, expectedType) || function->returnType == expectedType))
                        continue;
                    if (!core::isImplicitlyConvertible(actualType, function->parameters.front().type))
                        continue;
                    const int score = conversionCost(function->parameters.front().type);
                    if (best == nullptr || score < bestScore)
                    {
                        best = function;
                        bestScore = score;
                        tied = false;
                    }
                    else if (score == bestScore)
                    {
                        tied = true;
                    }
                }

                if (!tied && best != nullptr)
                    enqueueFunctionDecl(best);
            };

            const auto placeholderCountMatches = [](const ast::CallExpr &call) -> bool
            {
                if (call.arguments.size() < 2)
                    return false;
                const auto *fmt = dynamic_cast<const ast::StringLiteralExpr *>(call.arguments[0].get());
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
                return placeholders == (call.arguments.size() - 1);
            };

            const auto suffixFor = [&](const core::TypeRef &type) -> std::string
            {
                if (type.kind == core::BuiltinTypeKind::Class)
                {
                    if (const auto *layout = lookupClassLayoutByName(classes, type.name); layout != nullptr && isTextLikeClassLayout(*layout))
                        return "_string";
                }
                if (type.isString() || isBuiltinTextScalar(type))
                    return "_string";
                if (type.isPointer())
                {
                    const auto pointee = type.pointeeType();
                    if (pointee.kind == core::BuiltinTypeKind::Char && pointee.pointerDepth == 0)
                        return "";
                    return "_ptr";
                }
                if (type.isChar())
                    return "_char";
                if (type.isBool())
                    return "_bool";
                if (type.isFloat())
                    return "_float";
                if (type.isDouble())
                    return "_double";
                if (type.isLong())
                    return "_long";
                if (type.isUInt())
                    return "_uint";
                if (type.isInt())
                    return "_int";
                if (isBuiltinTextScalar(type))
                    return "";
                return "_ptr";
            };

            std::function<void(const ast::Expr &)> visitExpr;
            std::function<void(const ast::Stmt &)> visitStmt;
            std::function<void(const ast::BlockStmt &)> visitBlock;
            core::TypeRef currentReturnType{};

            visitExpr = [&](const ast::Expr &expr)
            {
                if (const auto *cast = dynamic_cast<const ast::CastExpr *>(&expr))
                {
                    if (cast->operand)
                        visitExpr(*cast->operand);
                    return;
                }
                if (const auto *ctor = dynamic_cast<const ast::ConstructorCallExpr *>(&expr))
                {
                    for (const auto &arg : ctor->arguments)
                        visitExpr(*arg);
                    const auto initName = ctor->initializerMethod.empty() ? qualifiedLeafName(canonicalClassFamilyName(ctor->targetType.name)) : ctor->initializerMethod;
                    if (const auto *layout = lookupClassLayoutByName(classes, ctor->targetType.name); layout != nullptr)
                    {
                        if (const auto it = layout->methods.find(initName); it != layout->methods.end())
                            enqueueMethodDecl(it->second);
                    }
                    return;
                }
                if (const auto *objectInit = dynamic_cast<const ast::ObjectInitExpr *>(&expr))
                {
                    for (const auto &value : objectInit->fieldValues)
                        visitExpr(*value);
                    return;
                }
                if (const auto *array = dynamic_cast<const ast::ArrayLiteralExpr *>(&expr))
                {
                    for (const auto &item : array->elements)
                        visitExpr(*item);
                    return;
                }
                if (const auto *entry = dynamic_cast<const ast::MapEntryLiteralExpr *>(&expr))
                {
                    visitExpr(*entry->key);
                    if (entry->value)
                        visitExpr(*entry->value);
                    return;
                }
                if (const auto *map = dynamic_cast<const ast::MapLiteralExpr *>(&expr))
                {
                    for (const auto &entry : map->entries)
                    {
                        visitExpr(*entry->key);
                        if (entry->value)
                            visitExpr(*entry->value);
                    }
                    return;
                }
                if (const auto *interp = dynamic_cast<const ast::InterpolatedStringExpr *>(&expr))
                {
                    for (const auto &item : interp->expressions)
                        visitExpr(*item);
                    return;
                }
                if (const auto *paren = dynamic_cast<const ast::ParenExpr *>(&expr))
                {
                    visitExpr(*paren->operand);
                    return;
                }
                if (const auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr))
                {
                    visitExpr(*unary->operand);
                    return;
                }
                if (const auto *binary = dynamic_cast<const ast::BinaryExpr *>(&expr))
                {
                    visitExpr(*binary->left);
                    visitExpr(*binary->right);
                    return;
                }
                if (const auto *ternary = dynamic_cast<const ast::TernaryExpr *>(&expr))
                {
                    visitExpr(*ternary->condition);
                    visitExpr(*ternary->thenExpr);
                    visitExpr(*ternary->elseExpr);
                    return;
                }
                if (const auto *ifExpr = dynamic_cast<const ast::IfExpr *>(&expr))
                {
                    visitExpr(*ifExpr->condition);
                    visitExpr(*ifExpr->thenExpr);
                    if (ifExpr->elseExpr)
                        visitExpr(*ifExpr->elseExpr);
                    return;
                }
                if (const auto *call = dynamic_cast<const ast::CallExpr *>(&expr))
                {
                    for (const auto &arg : call->arguments)
                        visitExpr(*arg);
                    enqueueFunctionByLookup(call->callee);

                    if (const auto resolvedKey = resolveCodegenFunctionLookupKey(functionDeclsByKey, call->callee); !resolvedKey.empty())
                    {
                        if (const auto it = functionDeclsByKey.find(resolvedKey); it != functionDeclsByKey.end() && it->second != nullptr)
                        {
                            const auto *decl = it->second;
                            const bool variadic = !decl->parameters.empty() && decl->parameters.back().isVariadic;
                            const std::size_t fixedCount = variadic ? decl->parameters.size() - 1 : decl->parameters.size();
                            for (std::size_t i = 0; i < fixedCount && i < call->arguments.size(); ++i)
                            {
                                if (call->arguments[i])
                                    enqueueImplicitFactoryForTypes(call->arguments[i]->inferredType, decl->parameters[i].type, call->arguments[i]->location);
                            }
                        }
                    }

                    if (placeholderCountMatches(*call))
                    {
                        const auto calleeBaseName = [&]() -> std::string
                        {
                            const auto open = call->callee.find('(');
                            if (open == std::string::npos)
                                return call->callee;
                            return call->callee.substr(0, open);
                        }();

                        auto splitQualified = [](const std::string &qualified) -> std::pair<std::string, std::string>
                        {
                            const auto split = qualified.rfind("::");
                            if (split == std::string::npos)
                                return {"", qualified};
                            return {qualified.substr(0, split), qualified.substr(split + 2)};
                        };
                        auto joinQualified = [](const std::string &owner, const std::string &leaf) -> std::string
                        {
                            return owner.empty() ? leaf : owner + "::" + leaf;
                        };

                        std::string segmentBase = calleeBaseName;
                        std::string valueBase = calleeBaseName;
                        std::string newlineCall;
                        const auto [calleeOwner, calleeLeaf] = splitQualified(calleeBaseName);
                        if (calleeLeaf.size() > 2 && calleeLeaf.substr(calleeLeaf.size() - 2) == "ln")
                        {
                            const std::string baseLeaf = calleeLeaf.substr(0, calleeLeaf.size() - 2);
                            segmentBase = joinQualified(calleeOwner, baseLeaf);
                            valueBase = segmentBase;
                            newlineCall = joinQualified(calleeOwner, baseLeaf.find("error") != std::string::npos ? "endl_err" : "endl");
                        }

                        enqueueFunctionByLookup(segmentBase);
                        for (std::size_t argIndex = 1; argIndex < call->arguments.size(); ++argIndex)
                        {
                            const auto targetName = valueBase + suffixFor(call->arguments[argIndex]->inferredType);
                            enqueueFunctionByLookup(targetName);
                        }
                        if (!newlineCall.empty())
                            enqueueFunctionByLookup(newlineCall);
                    }
                    return;
                }
                if (const auto *index = dynamic_cast<const ast::IndexExpr *>(&expr))
                {
                    visitExpr(*index->object);
                    visitExpr(*index->index);
                    return;
                }
                if (const auto *sizeExpr = dynamic_cast<const ast::SizeExpr *>(&expr))
                {
                    visitExpr(*sizeExpr->object);
                    return;
                }
                if (const auto *push = dynamic_cast<const ast::ArrayPushExpr *>(&expr))
                {
                    visitExpr(*push->array);
                    visitExpr(*push->value);
                    if (push->index)
                        visitExpr(*push->index);
                    return;
                }
                if (const auto *insert = dynamic_cast<const ast::ArrayInsertExpr *>(&expr))
                {
                    visitExpr(*insert->array);
                    visitExpr(*insert->index);
                    visitExpr(*insert->value);
                    return;
                }
                if (const auto *setExpr = dynamic_cast<const ast::ArraySetExpr *>(&expr))
                {
                    visitExpr(*setExpr->array);
                    visitExpr(*setExpr->index);
                    visitExpr(*setExpr->value);
                    return;
                }
                if (const auto *remove = dynamic_cast<const ast::ArrayRemoveExpr *>(&expr))
                {
                    visitExpr(*remove->array);
                    visitExpr(*remove->index);
                    return;
                }
                if (const auto *pop = dynamic_cast<const ast::ArrayPopExpr *>(&expr))
                {
                    visitExpr(*pop->array);
                    return;
                }
                if (const auto *member = dynamic_cast<const ast::MemberExpr *>(&expr))
                {
                    visitExpr(*member->object);
                    return;
                }
                if (const auto *method = dynamic_cast<const ast::MethodCallExpr *>(&expr))
                {
                    visitExpr(*method->object);
                    for (const auto &arg : method->arguments)
                        visitExpr(*arg);

                    bool resolvedDirectMethod = false;
                    const ast::MemberFunctionDecl *resolvedLayoutMethod = nullptr;
                    if (method->object && method->object->inferredType.kind == core::BuiltinTypeKind::Class)
                    {
                        if (const auto *layout = lookupClassLayoutByName(classes, method->object->inferredType.name); layout != nullptr)
                        {
                            if (!method->resolvedOverloadKey.empty())
                            {
                                if (const auto it = layout->methodsByOverloadKey.find(method->resolvedOverloadKey); it != layout->methodsByOverloadKey.end())
                                    resolvedLayoutMethod = it->second;
                            }
                            if (resolvedLayoutMethod == nullptr)
                            {
                                if (const auto it = layout->methods.find(method->method); it != layout->methods.end())
                                    resolvedLayoutMethod = it->second;
                            }
                            if (resolvedLayoutMethod != nullptr)
                            {
                                resolvedDirectMethod = true;
                                enqueueMethodDecl(resolvedLayoutMethod);
                                for (std::size_t i = 0; i < resolvedLayoutMethod->parameters.size() && i < method->arguments.size(); ++i)
                                {
                                    if (method->arguments[i])
                                        enqueueImplicitFactoryForTypes(method->arguments[i]->inferredType, resolvedLayoutMethod->parameters[i].type, method->arguments[i]->location);
                                }
                                if (inferStructMethodRoleFromCallSite(*layout, *method) == InferredStructMethodRole::AppendOne)
                                {
                                    for (const auto &[_, candidate] : layout->methods)
                                    {
                                        if (candidate != nullptr && inferStructMethodRole(*layout, *candidate) == InferredStructMethodRole::ReserveLike)
                                            enqueueMethodDecl(candidate);
                                    }
                                }
                            }
                        }
                    }
                    if (!resolvedDirectMethod)
                    {
                        const std::string lookupKey = !method->resolvedOverloadKey.empty() ? method->resolvedOverloadKey : method->method;
                        enqueueFunctionByLookup(lookupKey);
                        const auto resolvedKey = resolveCodegenFunctionLookupKey(functionDeclsByKey, lookupKey);
                        if (!resolvedKey.empty())
                        {
                            if (const auto it = functionDeclsByKey.find(resolvedKey); it != functionDeclsByKey.end() && it->second != nullptr)
                            {
                                const auto *decl = it->second;
                                const bool variadic = !decl->parameters.empty() && decl->parameters.back().isVariadic;
                                const std::size_t fixedCount = variadic ? decl->parameters.size() - 1 : decl->parameters.size();
                                if (!decl->parameters.empty() && method->object)
                                    enqueueImplicitFactoryForTypes(method->object->inferredType, decl->parameters.front().type, method->object->location);
                                for (std::size_t i = 1; i < fixedCount && i <= method->arguments.size(); ++i)
                                {
                                    if (method->arguments[i - 1])
                                        enqueueImplicitFactoryForTypes(method->arguments[i - 1]->inferredType, decl->parameters[i].type, method->arguments[i - 1]->location);
                                }
                            }
                        }
                    }
                    return;
                }
                if (const auto *builtin = dynamic_cast<const ast::BuiltinDataExpr *>(&expr))
                {
                    for (const auto &arg : builtin->arguments)
                        visitExpr(*arg);
                    return;
                }
                if (const auto *aggregate = dynamic_cast<const ast::AggregateMemberInitExpr *>(&expr))
                {
                    visitExpr(*aggregate->object);
                    visitExpr(*aggregate->value);
                    return;
                }
                if (const auto *variadicIndex = dynamic_cast<const ast::VariadicIndexExpr *>(&expr))
                {
                    if (variadicIndex->index)
                        visitExpr(*variadicIndex->index);
                    return;
                }
                if (dynamic_cast<const ast::VariadicSizeExpr *>(&expr) != nullptr)
                    return;
                if (dynamic_cast<const ast::VariadicForwardExpr *>(&expr) != nullptr)
                    return;
            };

            visitBlock = [&](const ast::BlockStmt &block)
            {
                for (const auto &stmt : block.statements)
                    visitStmt(*stmt);
            };

            visitStmt = [&](const ast::Stmt &stmt)
            {
                if (const auto *variable = dynamic_cast<const ast::VariableDeclStmt *>(&stmt))
                {
                    if (variable->initializer)
                    {
                        visitExpr(*variable->initializer);
                        enqueueImplicitFactoryForTypes(variable->initializer->inferredType, variable->type, variable->initializer->location);
                    }
                    return;
                }
                if (const auto *group = dynamic_cast<const ast::DeclGroupStmt *>(&stmt))
                {
                    for (const auto &item : group->statements)
                        visitStmt(*item);
                    return;
                }
                if (const auto *localType = dynamic_cast<const ast::LocalTypeDeclStmt *>(&stmt))
                {
                    if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(localType->decl.get()))
                    {
                        for (const auto &field : klass->fields)
                        {
                            if (field.initializer)
                                visitExpr(*field.initializer);
                        }
                    }
                    return;
                }
                if (const auto *assignment = dynamic_cast<const ast::AssignmentStmt *>(&stmt))
                {
                    visitExpr(*assignment->value);
                    return;
                }
                if (const auto *memberAssignment = dynamic_cast<const ast::MemberAssignmentStmt *>(&stmt))
                {
                    visitExpr(*memberAssignment->object);
                    visitExpr(*memberAssignment->value);
                    return;
                }
                if (const auto *deref = dynamic_cast<const ast::DerefAssignmentStmt *>(&stmt))
                {
                    visitExpr(*deref->pointer);
                    visitExpr(*deref->value);
                    return;
                }
                if (const auto *ret = dynamic_cast<const ast::ReturnStmt *>(&stmt))
                {
                    if (ret->value)
                    {
                        visitExpr(*ret->value);
                        enqueueImplicitFactoryForTypes(ret->value->inferredType, currentReturnType, ret->value->location);
                    }
                    return;
                }
                if (const auto *exprStmt = dynamic_cast<const ast::ExprStmt *>(&stmt))
                {
                    visitExpr(*exprStmt->expr);
                    return;
                }
                if (const auto *block = dynamic_cast<const ast::BlockStmt *>(&stmt))
                {
                    visitBlock(*block);
                    return;
                }
                if (const auto *asmStmt = dynamic_cast<const ast::AsmStmt *>(&stmt))
                {
                    for (const auto &input : asmStmt->inputs)
                    {
                        if (input.value)
                            visitExpr(*input.value);
                    }
                    return;
                }
                if (const auto *ifStmt = dynamic_cast<const ast::IfStmt *>(&stmt))
                {
                    visitExpr(*ifStmt->condition);
                    visitBlock(*ifStmt->thenBlock);
                    if (ifStmt->elseBranch)
                        visitStmt(*ifStmt->elseBranch);
                    return;
                }
                if (const auto *whileStmt = dynamic_cast<const ast::WhileStmt *>(&stmt))
                {
                    visitExpr(*whileStmt->condition);
                    visitBlock(*whileStmt->body);
                    return;
                }
                if (const auto *doWhile = dynamic_cast<const ast::DoWhileStmt *>(&stmt))
                {
                    visitBlock(*doWhile->body);
                    visitExpr(*doWhile->condition);
                    return;
                }
                if (const auto *forStmt = dynamic_cast<const ast::ForStmt *>(&stmt))
                {
                    if (forStmt->initializer)
                        visitStmt(*forStmt->initializer);
                    if (forStmt->condition)
                        visitExpr(*forStmt->condition);
                    if (forStmt->increment)
                        visitStmt(*forStmt->increment);
                    visitBlock(*forStmt->body);
                    return;
                }
                if (const auto *sw = dynamic_cast<const ast::SwitchStmt *>(&stmt))
                {
                    if (sw->lowered)
                        visitStmt(*sw->lowered);
                    return;
                }
                if (const auto *match = dynamic_cast<const ast::MatchStmt *>(&stmt))
                {
                    if (match->lowered)
                        visitStmt(*match->lowered);
                    return;
                }
            };

            const bool preserveObjectAbi = options.emitObjectOnly;
            const bool preserveSharedExports = options.emitShared;

            if (preserveObjectAbi)
            {
                for (const auto *function : plan.loweredFunctions)
                    enqueueFunctionDecl(function);
            }
            else if (preserveSharedExports)
            {
                bool hadExport = false;
                for (const auto *function : plan.loweredFunctions)
                {
                    if (!function->isExport)
                        continue;
                    hadExport = true;
                    enqueueFunctionDecl(function);
                }
                if (!hadExport)
                {
                    for (const auto *function : plan.loweredFunctions)
                    {
                        if (!function->isPrivate)
                            enqueueFunctionDecl(function);
                    }
                }
            }
            else
            {
                if (plan.entryFunction != nullptr)
                    enqueueFunctionDecl(plan.entryFunction);
                else
                {
                    for (const auto *function : plan.loweredFunctions)
                    {
                        if (function->name == "main")
                        {
                            enqueueFunctionDecl(function);
                            break;
                        }
                    }
                }
                if (reachable.functionSet.empty())
                {
                    for (const auto *function : plan.loweredFunctions)
                    {
                        if (!function->isPrivate)
                            enqueueFunctionDecl(function);
                    }
                }
            }

            for (const auto *global : plan.globals)
            {
                if (global != nullptr && !global->isExtern && global->initializer)
                    visitExpr(*global->initializer);
            }
            for (const auto &[_, layout] : classes)
            {
                for (const auto &[fieldName, initializer] : layout.fieldInitializers)
                {
                    (void)fieldName;
                    if (initializer != nullptr)
                        visitExpr(*initializer);
                }
            }

            while (!pendingFunctions.empty() || !pendingMethods.empty())
            {
                while (!pendingFunctions.empty())
                {
                    const auto *function = pendingFunctions.front();
                    pendingFunctions.pop_front();
                    if (function != nullptr && function->body != nullptr)
                    {
                        const auto savedReturnType = currentReturnType;
                        currentReturnType = function->returnType;
                        visitBlock(*function->body);
                        currentReturnType = savedReturnType;
                    }
                }
                while (!pendingMethods.empty())
                {
                    const auto *method = pendingMethods.front();
                    pendingMethods.pop_front();
                    if (method != nullptr && method->body != nullptr)
                    {
                        const auto savedReturnType = currentReturnType;
                        currentReturnType = method->returnType;
                        visitBlock(*method->body);
                        currentReturnType = savedReturnType;
                    }
                }
            }

            std::sort(reachable.loweredFunctions.begin(), reachable.loweredFunctions.end(),
                      [&](const ast::FunctionDecl *lhs, const ast::FunctionDecl *rhs)
                      {
                          const auto lhsIt = std::find(plan.loweredFunctions.begin(), plan.loweredFunctions.end(), lhs);
                          const auto rhsIt = std::find(plan.loweredFunctions.begin(), plan.loweredFunctions.end(), rhs);
                          return lhsIt < rhsIt;
                      });
            return reachable;
        }

    llvm::Value *CodeGenerator::emitArrayTypedData(llvm::IRBuilder<> &builder,
                                                   llvm::Value *dataPtr,
                                                   llvm::Type *elementType)
    {
        if (!dataPtr)
            return nullptr;

        if (!dataPtr->getType()->isPointerTy())
            return nullptr;

        auto facts = internal::derivePointerFactsFromValue(module_->getDataLayout(), dataPtr, elementType);
        if (facts.internal && facts.owned)
        {
            auto preferredInternal = internal::makeInternalOwnedBufferFacts(module_->getDataLayout(), elementType);
            if (!facts.align || (preferredInternal.align && facts.align->value() < preferredInternal.align->value()))
                facts.align = preferredInternal.align;
        }

        if (facts.align && facts.align->value() > 1)
        {
            internal::emitPointerAlignmentAssume(builder, *module_, context_, dataPtr, facts);
        }
        else if (auto abiAlign = internal::abiAlignmentForType(module_->getDataLayout(), elementType);
                 abiAlign && abiAlign->value() > 1)
        {
            internal::PointerFacts typedFacts{};
            typedFacts.align = abiAlign;
            internal::emitPointerAlignmentAssume(builder, *module_, context_, dataPtr, typedFacts);
        }

        if (facts.nonNull)
            internal::emitPointerNonNullAssume(builder, *module_, context_, dataPtr, facts);

        auto *targetPtrType = llvm::PointerType::get(elementType, 0);

        if (dataPtr->getType() == targetPtrType)
            return dataPtr;

        return builder.CreatePointerCast(dataPtr, targetPtrType, "array.typed.data");
    }

    CodeGenerator::CodeGenerator()
    {
        llvm::InitializeNativeTarget();
        llvm::InitializeNativeTargetAsmPrinter();
        llvm::InitializeNativeTargetAsmParser();
        context_.setDiagnosticHandlerCallBack(&silenceNonErrorLLVMDiagnostics, nullptr, false);
        verbose_ = envFlagEnabled("RAIL_VERBOSE");
    }

    void CodeGenerator::compile(ast::Program &program, const CompileOptions &options)
    {
        emitShared_ = options.emitShared;
        verbose_ = options.verbose;
        auto mergedLinkProfiles = options.linkProfiles;
        auto mergedExtraLinkArgs = options.extraLinkArgs;
        collectAnnotationLinkProfiles(program, mergedLinkProfiles);
        const auto plan = buildLoweringPlan(program);

        rootInputPath_ = normalizePathString(options.inputPath);
        optimizationMode_ = options.optimizationMode;
        buildProfile_ = options.buildProfile;
        aggressiveOptimize_ = options.aggressiveOptimize;
        fastNo_ = options.fastNo;
        stripOutput_ = options.stripOutput;
        emitDebugSymbols_ = options.emitDebugSymbols;
        compileJobs_ = options.compileJobs;
        targetCpu_ = options.targetCpu;

        initializeModule(std::filesystem::path(options.inputPath).stem().string());
        emitRailSignature();
        populateManualRailAbiLinkSymbols(mergedExtraLinkArgs);

        {
            VerbosePhase phase(verbose_, "register abi symbols");
            for (const auto *global : plan.globals)
            {
                if (global->isExtern)
                    continue;
                const auto symbolName = mangleRailAbiGlobalName(global->location, global->name, global->type);
                railAbiGlobalDefinitionSymbols_[railAbiGlobalLogicalKey(global->location, global->name, global->type)] = symbolName;
                const auto uq = railAbiGlobalUnqualifiedKey(global->name, global->type);
                if (const auto it = railAbiGlobalUniqueSymbols_.find(uq); it == railAbiGlobalUniqueSymbols_.end())
                    railAbiGlobalUniqueSymbols_[uq] = symbolName;
                else if (it->second != symbolName)
                    it->second.clear();
            }

            for (const auto *function : plan.abiFunctions)
            {
                if (function->name == "main")
                    continue;
                const auto symbolName = mangleRailAbiFunctionName(function->location, function->name, function->parameters, function->returnType);
                railAbiFunctionDefinitionSymbols_[railAbiFunctionLogicalKey(function->location, function->name, function->parameters, function->returnType)] = symbolName;
                const auto uq = railAbiFunctionUnqualifiedKey(function->name, function->parameters, function->returnType);
                if (const auto it = railAbiFunctionUniqueSymbols_.find(uq); it == railAbiFunctionUniqueSymbols_.end())
                    railAbiFunctionUniqueSymbols_[uq] = symbolName;
                else if (it->second != symbolName)
                    it->second.clear();
            }
        }

        {
            VerbosePhase phase(verbose_, "declare aggregate types");
            for (auto *klass : plan.classes)
                declareClass(*klass);
            for (const auto *enumDecl : plan.enums)
            {
                auto &items = enums_[enumDecl->name];
                for (const auto &item : enumDecl->items)
                    items[item.name] = item.value;
            }
        }

        {
            VerbosePhase phase(verbose_, "declare globals and functions");
            for (auto *global : plan.globals)
                declareGlobal(*global);
            for (const auto *externDecl : plan.externs)
                declareFunction(*externDecl);
            for (const auto *function : plan.loweredFunctions)
                declareFunction(*function);
        }

        const auto reachableBodies = [&]()
        {
            VerbosePhase phase(verbose_, "build reachable lowering graph");
            return selectReachableBodies(program, plan, options, classes_);
        }();
        selectedMethodBodies_ = reachableBodies.methodSet;

        {
            VerbosePhase phase(verbose_, "lower methods and functions");
            for (auto *klass : plan.classes)
                emitClassMethods(*klass);
            for (const auto *function : reachableBodies.loweredFunctions)
            {
                if (function->body == nullptr)
                    continue;
                emitFunction(*function);
            }
        }

        if (const auto *entryFunction = plan.entryFunction; entryFunction != nullptr && entryFunction->name != "main")
        {
            VerbosePhase phase(verbose_, "materialize entry wrapper");
            auto *entryTarget = functions_.at(codegenFunctionKey(entryFunction->name, entryFunction->parameters));
            auto *mainType = llvm::FunctionType::get(
                llvm::Type::getInt32Ty(context_),
                {llvm::Type::getInt32Ty(context_), llvm::PointerType::get(context_, 0)},
                false);

            auto *mainFunction = module_->getFunction("main");
            if (mainFunction == nullptr)
            {
                mainFunction = llvm::Function::Create(mainType, llvm::Function::ExternalLinkage, "main", module_.get());
            }
            else
            {
                if (mainFunction->getFunctionType() != mainType)
                    core::throwDiagnostic(entryFunction->location, "#[entry] conflicts with an existing symbol named main");
                if (!mainFunction->empty())
                    core::throwDiagnostic(entryFunction->location, "#[entry] conflicts with an existing main function body");
                mainFunction->setLinkage(llvm::Function::ExternalLinkage);
            }

            mainFunction->setCallingConv(llvm::CallingConv::C);
            auto argIt = mainFunction->arg_begin();
            llvm::Value *argcArg = &*argIt++;
            argcArg->setName("argc");
            llvm::Value *argvArg = &*argIt++;
            argvArg->setName("argv");

            auto *entryBlock = llvm::BasicBlock::Create(context_, "entry", mainFunction);
            llvm::IRBuilder<> wrapperBuilder(entryBlock);

            std::vector<llvm::Value *> callArgs;
            callArgs.reserve(entryFunction->parameters.size());
            if (!entryFunction->parameters.empty())
                callArgs.push_back(castMainAbiArgument(wrapperBuilder, context_, argcArg, entryFunction->parameters[0].type));
            if (entryFunction->parameters.size() >= 2)
            {
                llvm::Value *argvArray = llvm::UndefValue::get(arrayType_);
                argvArray = wrapperBuilder.CreateInsertValue(argvArray, wrapperBuilder.CreatePointerCast(argvArg, llvm::PointerType::get(context_, 0)), {0});
                auto *argcValue64 = wrapperBuilder.CreateSExtOrTrunc(argcArg, llvm::Type::getInt64Ty(context_), "entry.argc.i64");
                argvArray = wrapperBuilder.CreateInsertValue(argvArray, argcValue64, {1});
                argvArray = wrapperBuilder.CreateInsertValue(argvArray, argcValue64, {2});
                argvArray = wrapperBuilder.CreateInsertValue(argvArray, llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 0), {3});
                callArgs.push_back(argvArray);
            }

            auto *entryResult = wrapperBuilder.CreateCall(entryTarget, callArgs, "entry.call");
            if (entryResult->getType()->isVoidTy())
            {
                wrapperBuilder.CreateRet(llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0));
            }
            else
            {
                llvm::Value *castResult = entryResult;
                if (!castResult->getType()->isIntegerTy(32))
                    castResult = wrapperBuilder.CreateSExtOrTrunc(castResult, llvm::Type::getInt32Ty(context_), "entry.ret.i32");
                wrapperBuilder.CreateRet(castResult);
            }
        }

        {
            VerbosePhase phase(verbose_, "finalize module initializers and debug info");
            emitModuleRuntimeInitializers(program);
            finalizeDebugInfo();
            module_->setDataLayout(targetMachine_->createDataLayout());
            module_->setTargetTriple(targetMachine_->getTargetTriple());
        }

        const bool verifyIr = envFlagEnabled("RAIL_VERIFY_IR");
        const bool fastIrOnlyPath = options.emitLLVM && (optimizationMode_ == OptimizationMode::None || optimizationMode_ == OptimizationMode::O0);

        if (!fastIrOnlyPath)
        {
            VerbosePhase phase(verbose_, "optimize llvm module");
            optimizeModule(*targetMachine_);
        }

        if (verifyIr)
        {
            VerbosePhase phase(verbose_, "verify llvm module");
            if (llvm::verifyModule(*module_, &llvm::errs()))
                core::throwDiagnostic(core::SourceLocation{options.inputPath, 1, 1}, "LLVM module verification failed after optimization");
        }

        if (options.emitLLVM)
        {
            VerbosePhase phase(verbose_, "write llvm ir");
            emitLLVMToFile(options.outputPath);
            return;
        }

        std::filesystem::path outputPath = options.outputPath;
        if (options.emitObjectOnly)
        {
            VerbosePhase phase(verbose_, "emit object file");
            emitObjectFile(outputPath.string(), options.emitShared);
            return;
        }

        if (!outputPath.parent_path().empty())
            std::filesystem::create_directories(outputPath.parent_path());

        const auto objectPath = outputPath.parent_path() / (outputPath.stem().string() + ".o");
        {
            VerbosePhase phase(verbose_, "emit object file");
            emitObjectFile(objectPath.string(), options.emitShared);
        }

        if (options.emitShared)
        {
            VerbosePhase phase(verbose_, "link shared library");
            linkSharedLibrary(objectPath.string(), outputPath.string(), mergedLinkProfiles, mergedExtraLinkArgs, options.useRailRuntime, options.smartLinking);
        }
        else
        {
            VerbosePhase phase(verbose_, "link executable");
            linkExecutable(objectPath.string(), outputPath.string(), mergedLinkProfiles, mergedExtraLinkArgs, options.useRailRuntime, options.smartLinking);
        }

        if (options.stripOutput)
        {
            VerbosePhase phase(verbose_, "strip binary");
            const std::string stripCommand = std::string("strip --strip-all ") + quoteShellArg(outputPath.string());
            if (std::system(stripCommand.c_str()) != 0)
                core::throwDiagnostic(core::SourceLocation{}, "strip step failed: " + stripCommand);
        }

        std::error_code removeError;
        std::filesystem::remove(objectPath, removeError);
    }

    void CodeGenerator::initializeModule(const std::string &moduleName)
    {
        module_ = std::make_unique<llvm::Module>(moduleName, context_);
        builder_ = std::make_unique<llvm::IRBuilder<>>(context_);
        functions_.clear();
        functionAbis_.clear();
        functionSymbolNames_.clear();
        railAbiFunctionDefinitionSymbols_.clear();
        railAbiFunctionUniqueSymbols_.clear();
        manualRailAbiFunctionUniqueSymbols_.clear();
        manualRailAbiModuleNames_.clear();
        railAbiGlobalDefinitionSymbols_.clear();
        railAbiGlobalUniqueSymbols_.clear();
        manualRailAbiGlobalUniqueSymbols_.clear();
        classes_.clear();
        functionParameterTypes_.clear();
        globals_.clear();
        globalTypes_.clear();
        globalSymbolNames_.clear();
        externalGlobalSymbols_.clear();
        selectedMethodBodies_.clear();
        manualLinkFunctionSymbols_.clear();
        manualLinkGlobalSymbols_.clear();
        usedExternCSymbols_.clear();
        localScopes_.clear();
        localTypeScopes_.clear();
        mainArgvRawLocals_.clear();
        loopReadCaches_.clear();
        loopPushCaches_.clear();
        currentClass_ = nullptr;
        arrayType_ = llvm::StructType::create(context_, "rail.array");
        arrayType_->setBody({llvm::PointerType::get(context_, 0),
                             llvm::Type::getInt64Ty(context_),
                             llvm::Type::getInt64Ty(context_),
                             llvm::Type::getInt1Ty(context_)});
        mapType_ = llvm::StructType::create(context_, "rail.map");
        mapType_->setBody({llvm::PointerType::get(context_, 0),
                           llvm::Type::getInt64Ty(context_),
                           llvm::Type::getInt64Ty(context_),
                           llvm::Type::getInt64Ty(context_),
                           llvm::Type::getInt1Ty(context_)});
        mapBucketTypes_.clear();
        mallocFunction_ = nullptr;
        freeFunction_ = nullptr;
        snprintfFunction_ = nullptr;
        strlenFunction_ = nullptr;
        strcmpFunction_ = nullptr;
        railInterpUIntLenFunction_ = nullptr;
        railInterpWriteUIntFunction_ = nullptr;
        railInterpWriteIntFunction_ = nullptr;
        powFunction_ = nullptr;
        debugBuilder_.reset();
        debugCompileUnit_ = nullptr;
        currentDebugScope_ = nullptr;
        currentDebugLine_ = 0;
        currentDebugColumn_ = 0;
        debugFiles_.clear();
        debugTypes_.clear();

        module_->setTargetTriple(llvm::Triple(llvm::sys::getDefaultTargetTriple()));

        std::string error;
        const llvm::Target *target = llvm::TargetRegistry::lookupTarget(module_->getTargetTriple(), error);
        if (target == nullptr)
        {
            core::throwDiagnostic(core::SourceLocation{}, "failed to resolve LLVM target: " + error);
        }

        targetMachine_ = createTunedTargetMachine(
            *target,
            module_->getTargetTriple(),
            emitShared_,
            optimizationMode_,
            buildProfile_,
            fastNo_,
            stripOutput_,
            targetCpu_);
        module_->setDataLayout(targetMachine_->createDataLayout());
        initializeDebugInfo();
    }

    namespace
    {
        [[nodiscard]] std::string debugTypeKey(const rail::core::TypeRef &type)
        {
            std::string out = std::to_string(static_cast<int>(type.kind)) + ":" + type.name + ":" + std::to_string(type.pointerDepth);
            if (type.elementType)
                out += "|e=" + debugTypeKey(*type.elementType);
            else if (type.elementKind != rail::core::BuiltinTypeKind::Unknown || !type.elementName.empty())
                out += "|ek=" + std::to_string(static_cast<int>(type.elementKind)) + ":" + type.elementName;
            if (type.keyType)
                out += "|k=" + debugTypeKey(*type.keyType);
            if (type.valueType)
                out += "|v=" + debugTypeKey(*type.valueType);
            if (type.hasArraySize)
                out += "|n=" + std::to_string(type.arraySize);
            if (type.structRef)
                out += "|ref";
            for (const auto &arg : type.genericArguments)
                out += "|g=" + debugTypeKey(arg);
            return out;
        }

        [[nodiscard]] std::string debugLeafName(const std::string &qualified)
        {
            const auto split = qualified.rfind("::");
            return split == std::string::npos ? qualified : qualified.substr(split + 2);
        }
    }

    void CodeGenerator::initializeDebugInfo()
    {
        if (!emitDebugSymbols_)
            return;

        module_->addModuleFlag(llvm::Module::Warning, "Dwarf Version", 5u);
        module_->addModuleFlag(llvm::Module::Warning, "Debug Info Version", llvm::DEBUG_METADATA_VERSION);

        debugBuilder_ = std::make_unique<llvm::DIBuilder>(*module_);
        auto *mainFile = getOrCreateDebugFile(rootInputPath_);
        const auto debugEmissionKind = envFlagEnabled("RAIL_FULL_DEBUG")
                                           ? llvm::DICompileUnit::FullDebug
                                           : llvm::DICompileUnit::LineTablesOnly;
        debugCompileUnit_ = debugBuilder_->createCompileUnit(
            llvm::dwarf::DW_LANG_C_plus_plus,
            mainFile,
            "railc",
            optimizationMode_ != OptimizationMode::None,
            "",
            0,
            "",
            debugEmissionKind);
    }

    void CodeGenerator::finalizeDebugInfo()
    {
        if (debugBuilder_)
            debugBuilder_->finalize();
    }

    llvm::DIFile *CodeGenerator::getOrCreateDebugFile(const std::string &path)
    {
        if (!debugBuilder_)
            return nullptr;

        std::filesystem::path fsPath = path.empty() ? std::filesystem::path(rootInputPath_) : std::filesystem::path(path);
        std::error_code ec;
        if (fsPath.is_relative())
            fsPath = std::filesystem::absolute(fsPath, ec);

        const std::string cacheKey = fsPath.empty() ? std::string("<unknown>") : fsPath.string();
        if (const auto it = debugFiles_.find(cacheKey); it != debugFiles_.end())
            return it->second;

        const auto fileName = fsPath.filename().string().empty() ? cacheKey : fsPath.filename().string();
        const auto directory = fsPath.parent_path().string();
        auto *file = debugBuilder_->createFile(fileName, directory);
        debugFiles_.emplace(cacheKey, file);
        return file;
    }

    llvm::DIType *CodeGenerator::getOrCreateDebugType(const core::TypeRef &type)
    {
        if (!debugBuilder_)
            return nullptr;

        const auto key = debugTypeKey(type);
        if (const auto it = debugTypes_.find(key); it != debugTypes_.end())
            return it->second;

        llvm::DIType *result = nullptr;
        const auto pointerBits = static_cast<uint64_t>(module_->getDataLayout().getPointerSizeInBits());
        const auto basicFor = [&](const char *name, uint64_t bits, llvm::dwarf::TypeKind encoding) -> llvm::DIType *
        {
            return debugBuilder_->createBasicType(name, bits, encoding);
        };

        if (type.pointerDepth > 0)
        {
            auto pointee = type.pointeeType();
            auto *base = getOrCreateDebugType(pointee);
            result = debugBuilder_->createPointerType(
                base != nullptr ? base : debugBuilder_->createUnspecifiedType("void"),
                pointerBits,
                0,
                std::nullopt,
                debugLeafName(key));
        }
        else
        {
            switch (type.kind)
            {
            case core::BuiltinTypeKind::Void:
                result = debugBuilder_->createUnspecifiedType("void");
                break;
            case core::BuiltinTypeKind::Bool:
                result = basicFor("bool", 8, llvm::dwarf::DW_ATE_boolean);
                break;
            case core::BuiltinTypeKind::Byte:
                result = basicFor("byte", 8, llvm::dwarf::DW_ATE_signed);
                break;
            case core::BuiltinTypeKind::Char:
                result = basicFor("char", 8, llvm::dwarf::DW_ATE_unsigned_char);
                break;
            case core::BuiltinTypeKind::Short:
                result = basicFor("short", 16, llvm::dwarf::DW_ATE_signed);
                break;
            case core::BuiltinTypeKind::Int:
                result = basicFor("int", 32, llvm::dwarf::DW_ATE_signed);
                break;
            case core::BuiltinTypeKind::Long:
                result = basicFor("long", 64, llvm::dwarf::DW_ATE_signed);
                break;
            case core::BuiltinTypeKind::UInt:
                result = basicFor("uint", 32, llvm::dwarf::DW_ATE_unsigned);
                break;
            case core::BuiltinTypeKind::Float:
                result = basicFor("float", 32, llvm::dwarf::DW_ATE_float);
                break;
            case core::BuiltinTypeKind::Double:
                result = basicFor("double", 64, llvm::dwarf::DW_ATE_float);
                break;
            case core::BuiltinTypeKind::String:
                result = debugBuilder_->createUnspecifiedType("String");
                break;
            case core::BuiltinTypeKind::Class:
            case core::BuiltinTypeKind::Array:
            case core::BuiltinTypeKind::Map:
            case core::BuiltinTypeKind::TypeQuery:
            case core::BuiltinTypeKind::Unknown:
            default:
                result = debugBuilder_->createUnspecifiedType(type.name.empty() ? debugLeafName(key) : debugLeafName(type.name));
                break;
            }
        }

        debugTypes_.emplace(key, result);
        return result;
    }

    void CodeGenerator::beginFunctionDebug(const ast::FunctionDecl &decl)
    {
        if (!debugBuilder_ || currentFunction_ == nullptr)
            return;

        auto *file = getOrCreateDebugFile(decl.location.file);
        std::vector<llvm::Metadata *> typeNodes;
        typeNodes.push_back(getOrCreateDebugType(decl.returnType));
        for (const auto &param : decl.parameters)
        {
            if (param.isVariadic)
                continue;
            typeNodes.push_back(getOrCreateDebugType(param.type));
        }

        auto typeArray = debugBuilder_->getOrCreateTypeArray(typeNodes);
        auto *subroutineType = debugBuilder_->createSubroutineType(typeArray);
        auto spFlags = llvm::DISubprogram::SPFlagDefinition;
        if (optimizationMode_ != OptimizationMode::None)
            spFlags |= llvm::DISubprogram::SPFlagOptimized;

        auto *subprogram = debugBuilder_->createFunction(
            file,
            decl.name,
            currentFunction_->getName(),
            file,
            static_cast<unsigned>(std::max<std::size_t>(decl.location.line, 1)),
            subroutineType,
            static_cast<unsigned>(std::max<std::size_t>(decl.location.line, 1)),
            llvm::DINode::FlagZero,
            spFlags);

        currentFunction_->setSubprogram(subprogram);
        currentDebugScope_ = subprogram;
        currentDebugLine_ = 0;
        currentDebugColumn_ = 0;
    }

    void CodeGenerator::beginFunctionDebug(const ast::MemberFunctionDecl &decl, const std::string &ownerName)
    {
        if (!debugBuilder_ || currentFunction_ == nullptr)
            return;

        auto *file = getOrCreateDebugFile(decl.location.file);
        std::vector<llvm::Metadata *> typeNodes;
        typeNodes.push_back(getOrCreateDebugType(decl.returnType));
        if (!decl.isStatic)
        {
            core::TypeRef selfType{core::BuiltinTypeKind::Class, ownerName};
            typeNodes.push_back(getOrCreateDebugType(selfType));
        }
        for (const auto &param : decl.parameters)
        {
            if (param.isVariadic)
                continue;
            typeNodes.push_back(getOrCreateDebugType(param.type));
        }

        auto typeArray = debugBuilder_->getOrCreateTypeArray(typeNodes);
        auto *subroutineType = debugBuilder_->createSubroutineType(typeArray);
        auto spFlags = llvm::DISubprogram::SPFlagDefinition;
        if (optimizationMode_ != OptimizationMode::None)
            spFlags |= llvm::DISubprogram::SPFlagOptimized;

        auto *subprogram = debugBuilder_->createFunction(
            file,
            ownerName + "::" + decl.name,
            currentFunction_->getName(),
            file,
            static_cast<unsigned>(std::max<std::size_t>(decl.location.line, 1)),
            subroutineType,
            static_cast<unsigned>(std::max<std::size_t>(decl.location.line, 1)),
            llvm::DINode::FlagZero,
            spFlags);

        currentFunction_->setSubprogram(subprogram);
        currentDebugScope_ = subprogram;
        currentDebugLine_ = 0;
        currentDebugColumn_ = 0;
    }

    void CodeGenerator::endFunctionDebug()
    {
        if (builder_)
            builder_->SetCurrentDebugLocation(llvm::DebugLoc());
        currentDebugScope_ = nullptr;
        currentDebugLine_ = 0;
        currentDebugColumn_ = 0;
    }

    void CodeGenerator::applyDebugLocation(const core::SourceLocation &location)
    {
        if (!emitDebugSymbols_ || !builder_ || currentDebugScope_ == nullptr)
            return;

        const auto line = static_cast<unsigned>(std::max<std::size_t>(location.line, 1));
        const auto column = static_cast<unsigned>(std::max<std::size_t>(location.column, 1));
        if (currentDebugLine_ == line && currentDebugColumn_ == column)
            return;
        builder_->SetCurrentDebugLocation(llvm::DILocation::get(context_, line, column, currentDebugScope_));
        currentDebugLine_ = line;
        currentDebugColumn_ = column;
    }

    void CodeGenerator::restoreDebugLocation(const llvm::DebugLoc &location)
    {
        if (builder_)
            builder_->SetCurrentDebugLocation(location);
        if (location)
        {
            currentDebugLine_ = location.getLine();
            currentDebugColumn_ = location.getCol();
        }
        else
        {
            currentDebugLine_ = 0;
            currentDebugColumn_ = 0;
        }
    }

    llvm::DebugLoc CodeGenerator::currentDebugLocation() const
    {
        if (!builder_)
            return llvm::DebugLoc();
        return builder_->getCurrentDebugLocation();
    }

    void CodeGenerator::emitRailSignature()
    {
        auto *signatureData = llvm::ConstantDataArray::getString(context_, kRailArtifactSignature, true);
        auto *signatureGlobal = new llvm::GlobalVariable(
            *module_,
            signatureData->getType(),
            true,
            llvm::GlobalValue::PrivateLinkage,
            signatureData,
            "__rail_signature");
        signatureGlobal->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
        signatureGlobal->setAlignment(llvm::Align(1));
        signatureGlobal->setSection(".rail.signature");

        llvm::appendToUsed(*module_, {signatureGlobal});
        llvm::appendToCompilerUsed(*module_, {signatureGlobal});

        module_->addModuleFlag(llvm::Module::Warning, "rail.signature.present", 1U);
        module_->addModuleFlag(
            llvm::Module::Warning,
            "rail.signature.text",
            llvm::MDString::get(context_, kRailArtifactSignature));

        auto *named = module_->getOrInsertNamedMetadata("rail.signature");
        named->addOperand(llvm::MDNode::get(context_, {llvm::MDString::get(context_, "artifact"),
                                                       llvm::MDString::get(context_, kRailArtifactSignature)}));
    }

}
