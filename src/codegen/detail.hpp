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
 *   Internal code generation constants and helper declarations shared across LLVM-backed emission units.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * Internal helper guide:
 *   - Contains internal code generation helpers intentionally kept out of the public codegen API.
 *   - These comments help future maintainers understand why certain utilities live close to codegen implementation files.
 *   - Keep this header focused on small, reusable building blocks for lowering.
 */

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <functional>
#include <memory>
#include <optional>
#include <sstream>
#include <system_error>

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/MDBuilder.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/Analysis/CGSCCPassManager.h>
#include <llvm/Analysis/LoopAnalysisManager.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/PassManager.h>
#include <llvm/IR/Verifier.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/Transforms/Utils/ModuleUtils.h>

namespace rail::codegen
{
    namespace
    {
        [[nodiscard]] bool isBuiltinTextScalar(const core::TypeRef &type);
        [[nodiscard]] bool isPointerLikeValueType(const core::TypeRef &type);
        [[nodiscard]] bool isPrintfStringCompatibleType(const core::TypeRef &type);
        [[nodiscard]] bool isTextLikeType(const ClassLayout *layout, const core::TypeRef &type);

        [[nodiscard]] inline llvm::Value *emitCheckedIntCast(
            llvm::IRBuilder<> &builder,
            llvm::LLVMContext &context,
            llvm::Value *value,
            llvm::Type *targetType,
            bool isSigned,
            const llvm::Twine &name = "")
        {
            (void)context;
            if (value == nullptr || targetType == nullptr)
                return value;
            if (value->getType() == targetType)
                return value;
            if (!value->getType()->isIntegerTy() || !targetType->isIntegerTy())
                return value;
            if (value->getType()->isIntegerTy(1) && targetType->getIntegerBitWidth() > 1 && !isSigned)
            {
                return builder.CreateSelect(
                    value,
                    llvm::ConstantInt::get(targetType, 1),
                    llvm::ConstantInt::get(targetType, 0),
                    name);
            }
            return builder.CreateIntCast(value, targetType, isSigned, name);
        }

        [[nodiscard]] inline llvm::Value *emitCheckedZeroExtendOrTrunc(
            llvm::IRBuilder<> &builder,
            llvm::LLVMContext &context,
            llvm::Value *value,
            llvm::Type *targetType,
            const llvm::Twine &name = "")
        {
            return emitCheckedIntCast(builder, context, value, targetType, false, name);
        }

        constexpr const char *kRailArtifactSignature = "Built with Rail Programming Language (c) (1.0.0 Release)";

        [[nodiscard]] std::string canonicalClassFamilyName(const std::string &name)
        {
            const auto genericStart = name.find('<');
            if (genericStart == std::string::npos)
                return name;
            return name.substr(0, genericStart);
        }

        [[nodiscard]] std::string qualifiedLeafName(const std::string &name)
        {
            const auto family = canonicalClassFamilyName(name);
            const auto pos = family.rfind("::");
            return pos == std::string::npos ? family : family.substr(pos + 2);
        }

        [[nodiscard]] inline std::string concretizeClassTypeName(const core::TypeRef &type)
        {
            if (type.kind != core::BuiltinTypeKind::Class)
                return type.name;
            if (type.genericArguments.empty())
                return type.name;
            if (type.name.find('<') != std::string::npos)
                return type.name;
            std::string out = type.name + "<";
            for (std::size_t i = 0; i < type.genericArguments.size(); ++i)
            {
                if (i != 0)
                    out += ", ";
                out += core::toString(type.genericArguments[i]);
            }
            out += ">";
            return out;
        }

        [[nodiscard]] inline std::string functionLookupLeafKey(const std::string &name)
        {
            const auto lparen = name.find('(');
            const auto base = lparen == std::string::npos ? name : name.substr(0, lparen);
            const auto suffix = lparen == std::string::npos ? std::string{} : name.substr(lparen);
            return qualifiedLeafName(base) + suffix;
        }

        [[nodiscard]] inline bool codegenLookupBaseMatches(const std::string &candidateBase,
                                                           const std::string &lookupBase)
        {
            if (candidateBase.empty() || lookupBase.empty())
                return false;

            const auto canonicalCandidate = canonicalClassFamilyName(candidateBase);
            const auto canonicalLookup = canonicalClassFamilyName(lookupBase);
            if (canonicalCandidate == canonicalLookup)
                return true;

            if (canonicalLookup.rfind("::") == std::string::npos &&
                qualifiedLeafName(canonicalCandidate) == qualifiedLeafName(canonicalLookup))
                return true;

            if (canonicalCandidate.size() >= canonicalLookup.size() + 2 &&
                canonicalCandidate.compare(canonicalCandidate.size() - canonicalLookup.size(), canonicalLookup.size(), canonicalLookup) == 0 &&
                canonicalCandidate[canonicalCandidate.size() - canonicalLookup.size() - 1] == ':' &&
                canonicalCandidate[canonicalCandidate.size() - canonicalLookup.size() - 2] == ':')
            {
                return true;
            }

            return false;
        }

        template <typename AssocMap>
        [[nodiscard]] inline std::string resolveCodegenFunctionLookupKey(
            const AssocMap &map,
            const std::string &lookupKey)
        {
            if (lookupKey.empty())
                return {};
            if (map.find(lookupKey) != map.end())
                return lookupKey;

            const auto lparen = lookupKey.find('(');
            const auto base = lparen == std::string::npos ? lookupKey : lookupKey.substr(0, lparen);
            const auto signature = lparen == std::string::npos ? std::string{} : lookupKey.substr(lparen);
            const auto canonicalBase = canonicalClassFamilyName(base);
            const auto leafKey = functionLookupLeafKey(lookupKey);
            const auto canonicalKey = canonicalBase + signature;
            const auto canonicalLeafKey = functionLookupLeafKey(canonicalKey);

            if (map.find(canonicalKey) != map.end())
                return canonicalKey;
            if (map.find(leafKey) != map.end())
                return leafKey;
            if (map.find(canonicalLeafKey) != map.end())
                return canonicalLeafKey;
            if (map.find(base) != map.end())
                return base;
            if (map.find(canonicalBase) != map.end())
                return canonicalBase;
            const auto leafBase = qualifiedLeafName(base);
            if (map.find(leafBase) != map.end())
                return leafBase;

            std::unordered_map<std::string, std::string> bestByBase;
            std::string uniqueBase;
            for (const auto &[candidateKey, _] : map)
            {
                const auto candidateLparen = candidateKey.find('(');
                const auto candidateBase = candidateLparen == std::string::npos ? candidateKey : candidateKey.substr(0, candidateLparen);
                const auto candidateSignature = candidateLparen == std::string::npos ? std::string{} : candidateKey.substr(candidateLparen);
                if (!signature.empty() && candidateSignature != signature)
                    continue;
                if (!codegenLookupBaseMatches(candidateBase, canonicalBase))
                    continue;

                auto chooseBetterKey = [&](const std::string &existingKey) -> std::string
                {
                    const bool existingHasSignature = existingKey.find('(') != std::string::npos;
                    const bool candidateHasSignature = candidateLparen != std::string::npos;
                    if (!signature.empty())
                    {
                        if (candidateHasSignature && !existingHasSignature)
                            return candidateKey;
                        return existingKey;
                    }
                    if (!candidateHasSignature && existingHasSignature)
                        return candidateKey;
                    return existingKey;
                };

                if (const auto it = bestByBase.find(candidateBase); it != bestByBase.end())
                    it->second = chooseBetterKey(it->second);
                else
                    bestByBase.emplace(candidateBase, candidateKey);
            }

            for (const auto &[candidateBase, chosenKey] : bestByBase)
            {
                (void)chosenKey;
                if (uniqueBase.empty())
                {
                    uniqueBase = candidateBase;
                    continue;
                }
                if (uniqueBase != candidateBase)
                    return {};
            }

            if (uniqueBase.empty())
                return {};
            return bestByBase.at(uniqueBase);
        }

        [[nodiscard]] inline const ClassLayout *lookupClassLayoutByName(
            const std::unordered_map<std::string, ClassLayout> &classes,
            const std::string &name)
        {
            if (const auto it = classes.find(name); it != classes.end())
                return &it->second;

            const auto family = canonicalClassFamilyName(name);
            if (const auto it = classes.find(family); it != classes.end())
                return &it->second;

            const auto leaf = qualifiedLeafName(family);
            const ClassLayout *leafMatch = nullptr;
            for (const auto &[candidateName, layout] : classes)
            {
                const auto candidateFamily = canonicalClassFamilyName(candidateName);
                if (candidateFamily == family)
                    return &layout;
                if (qualifiedLeafName(candidateFamily) == leaf)
                {
                    if (leafMatch != nullptr)
                        return nullptr;
                    leafMatch = &layout;
                }
            }
            return leafMatch;
        }

        [[nodiscard]] inline const ClassLayout &requireClassLayoutByName(
            const std::unordered_map<std::string, ClassLayout> &classes,
            const std::string &name,
            const core::SourceLocation &location,
            const char *context)
        {
            if (const auto *layout = lookupClassLayoutByName(classes, name))
                return *layout;
            const bool hasContext = context != nullptr && *context != ' ';
            core::throwDiagnostic(location,
                                  std::string("unknown struct layout in codegen") +
                                      (hasContext ? std::string(" (") + context + ")" : std::string{}) +
                                      ": " + name);
        }

        [[nodiscard]] bool exprMayWriteOrTakeAddressOfVariable(const ast::Expr &expr, const std::string &name)
        {
            if (dynamic_cast<const ast::VariableExpr *>(&expr) != nullptr)
                return false;

            if (const auto *paren = dynamic_cast<const ast::ParenExpr *>(&expr))
                return paren->operand != nullptr && exprMayWriteOrTakeAddressOfVariable(*paren->operand, name);

            if (const auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr))
            {
                if (unary->op == '&')
                {
                    const ast::Expr *operand = unary->operand.get();
                    while (const auto *paren = dynamic_cast<const ast::ParenExpr *>(operand))
                        operand = paren->operand.get();
                    const auto *variable = dynamic_cast<const ast::VariableExpr *>(operand);
                    return variable != nullptr && variable->name == name;
                }
                return unary->operand != nullptr && exprMayWriteOrTakeAddressOfVariable(*unary->operand, name);
            }

            if (const auto *binary = dynamic_cast<const ast::BinaryExpr *>(&expr))
            {
                return (binary->left != nullptr && exprMayWriteOrTakeAddressOfVariable(*binary->left, name)) ||
                       (binary->right != nullptr && exprMayWriteOrTakeAddressOfVariable(*binary->right, name));
            }

            if (const auto *ternary = dynamic_cast<const ast::TernaryExpr *>(&expr))
            {
                return (ternary->condition != nullptr && exprMayWriteOrTakeAddressOfVariable(*ternary->condition, name)) ||
                       (ternary->thenExpr != nullptr && exprMayWriteOrTakeAddressOfVariable(*ternary->thenExpr, name)) ||
                       (ternary->elseExpr != nullptr && exprMayWriteOrTakeAddressOfVariable(*ternary->elseExpr, name));
            }
            if (const auto *ifExpr = dynamic_cast<const ast::IfExpr *>(&expr))
            {
                return (ifExpr->condition != nullptr && exprMayWriteOrTakeAddressOfVariable(*ifExpr->condition, name)) ||
                       (ifExpr->thenExpr != nullptr && exprMayWriteOrTakeAddressOfVariable(*ifExpr->thenExpr, name)) ||
                       (ifExpr->elseExpr != nullptr && exprMayWriteOrTakeAddressOfVariable(*ifExpr->elseExpr, name));
            }

            if (const auto *call = dynamic_cast<const ast::CallExpr *>(&expr))
            {
                for (const auto &argument : call->arguments)
                {
                    if (argument != nullptr && exprMayWriteOrTakeAddressOfVariable(*argument, name))
                        return true;
                }
                return false;
            }

            if (const auto *index = dynamic_cast<const ast::IndexExpr *>(&expr))
            {
                return (index->object != nullptr && exprMayWriteOrTakeAddressOfVariable(*index->object, name)) ||
                       (index->index != nullptr && exprMayWriteOrTakeAddressOfVariable(*index->index, name));
            }

            if (const auto *size = dynamic_cast<const ast::SizeExpr *>(&expr))
                return size->object != nullptr && exprMayWriteOrTakeAddressOfVariable(*size->object, name);

            if (const auto *push = dynamic_cast<const ast::ArrayPushExpr *>(&expr))
            {
                return (push->array != nullptr && exprMayWriteOrTakeAddressOfVariable(*push->array, name)) ||
                       (push->value != nullptr && exprMayWriteOrTakeAddressOfVariable(*push->value, name)) ||
                       (push->index != nullptr && exprMayWriteOrTakeAddressOfVariable(*push->index, name));
            }

            if (const auto *insert = dynamic_cast<const ast::ArrayInsertExpr *>(&expr))
            {
                return (insert->array != nullptr && exprMayWriteOrTakeAddressOfVariable(*insert->array, name)) ||
                       (insert->index != nullptr && exprMayWriteOrTakeAddressOfVariable(*insert->index, name)) ||
                       (insert->value != nullptr && exprMayWriteOrTakeAddressOfVariable(*insert->value, name));
            }

            if (const auto *set = dynamic_cast<const ast::ArraySetExpr *>(&expr))
            {
                return (set->array != nullptr && exprMayWriteOrTakeAddressOfVariable(*set->array, name)) ||
                       (set->index != nullptr && exprMayWriteOrTakeAddressOfVariable(*set->index, name)) ||
                       (set->value != nullptr && exprMayWriteOrTakeAddressOfVariable(*set->value, name));
            }

            if (const auto *remove = dynamic_cast<const ast::ArrayRemoveExpr *>(&expr))
            {
                return (remove->array != nullptr && exprMayWriteOrTakeAddressOfVariable(*remove->array, name)) ||
                       (remove->index != nullptr && exprMayWriteOrTakeAddressOfVariable(*remove->index, name));
            }

            if (const auto *pop = dynamic_cast<const ast::ArrayPopExpr *>(&expr))
                return pop->array != nullptr && exprMayWriteOrTakeAddressOfVariable(*pop->array, name);

            if (const auto *member = dynamic_cast<const ast::MemberExpr *>(&expr))
                return member->object != nullptr && exprMayWriteOrTakeAddressOfVariable(*member->object, name);

            if (const auto *method = dynamic_cast<const ast::MethodCallExpr *>(&expr))
            {
                if (method->object != nullptr && exprMayWriteOrTakeAddressOfVariable(*method->object, name))
                    return true;
                for (const auto &argument : method->arguments)
                {
                    if (argument != nullptr && exprMayWriteOrTakeAddressOfVariable(*argument, name))
                        return true;
                }
                return false;
            }

            if (const auto *builtin = dynamic_cast<const ast::BuiltinDataExpr *>(&expr))
            {
                for (const auto &argument : builtin->arguments)
                {
                    if (argument != nullptr && exprMayWriteOrTakeAddressOfVariable(*argument, name))
                        return true;
                }
                return false;
            }

            if (const auto *ctor = dynamic_cast<const ast::ConstructorCallExpr *>(&expr))
            {
                for (const auto &argument : ctor->arguments)
                {
                    if (argument != nullptr && exprMayWriteOrTakeAddressOfVariable(*argument, name))
                        return true;
                }
                return false;
            }

            if (const auto *objectInit = dynamic_cast<const ast::ObjectInitExpr *>(&expr))
            {
                for (const auto &fieldValue : objectInit->fieldValues)
                {
                    if (fieldValue != nullptr && exprMayWriteOrTakeAddressOfVariable(*fieldValue, name))
                        return true;
                }
                return false;
            }

            if (const auto *aggregateInit = dynamic_cast<const ast::AggregateMemberInitExpr *>(&expr))
            {
                return (aggregateInit->object != nullptr && exprMayWriteOrTakeAddressOfVariable(*aggregateInit->object, name)) ||
                       (aggregateInit->value != nullptr && exprMayWriteOrTakeAddressOfVariable(*aggregateInit->value, name));
            }

            return false;
        }

        [[nodiscard]] bool stmtMayWriteOrTakeAddressOfVariable(const ast::Stmt &stmt, const std::string &name)
        {
            if (const auto *assign = dynamic_cast<const ast::AssignmentStmt *>(&stmt))
                return assign->name == name || (assign->value != nullptr && exprMayWriteOrTakeAddressOfVariable(*assign->value, name));

            if (const auto *derefAssign = dynamic_cast<const ast::DerefAssignmentStmt *>(&stmt))
                return (derefAssign->pointer != nullptr && exprMayWriteOrTakeAddressOfVariable(*derefAssign->pointer, name)) ||
                       (derefAssign->value != nullptr && exprMayWriteOrTakeAddressOfVariable(*derefAssign->value, name));

            if (const auto *memberAssign = dynamic_cast<const ast::MemberAssignmentStmt *>(&stmt))
                return (memberAssign->object != nullptr && exprMayWriteOrTakeAddressOfVariable(*memberAssign->object, name)) ||
                       (memberAssign->value != nullptr && exprMayWriteOrTakeAddressOfVariable(*memberAssign->value, name));

            if (const auto *decl = dynamic_cast<const ast::VariableDeclStmt *>(&stmt))
                return decl->initializer != nullptr && exprMayWriteOrTakeAddressOfVariable(*decl->initializer, name);

            if (const auto *exprStmt = dynamic_cast<const ast::ExprStmt *>(&stmt))
                return exprStmt->expr != nullptr && exprMayWriteOrTakeAddressOfVariable(*exprStmt->expr, name);

            if (const auto *ret = dynamic_cast<const ast::ReturnStmt *>(&stmt))
                return ret->value != nullptr && exprMayWriteOrTakeAddressOfVariable(*ret->value, name);

            if (const auto *group = dynamic_cast<const ast::DeclGroupStmt *>(&stmt))
            {
                for (const auto &child : group->statements)
                {
                    if (child != nullptr && stmtMayWriteOrTakeAddressOfVariable(*child, name))
                        return true;
                }
                return false;
            }

            if (const auto *block = dynamic_cast<const ast::BlockStmt *>(&stmt))
            {
                for (const auto &child : block->statements)
                {
                    if (child != nullptr && stmtMayWriteOrTakeAddressOfVariable(*child, name))
                        return true;
                }
                return false;
            }

            if (const auto *forStmt = dynamic_cast<const ast::ForStmt *>(&stmt))
            {
                return (forStmt->initializer != nullptr && stmtMayWriteOrTakeAddressOfVariable(*forStmt->initializer, name)) ||
                       (forStmt->condition != nullptr && exprMayWriteOrTakeAddressOfVariable(*forStmt->condition, name)) ||
                       (forStmt->increment != nullptr && stmtMayWriteOrTakeAddressOfVariable(*forStmt->increment, name)) ||
                       (forStmt->body != nullptr && stmtMayWriteOrTakeAddressOfVariable(*forStmt->body, name));
            }

            if (const auto *whileStmt = dynamic_cast<const ast::WhileStmt *>(&stmt))
            {
                return (whileStmt->condition != nullptr && exprMayWriteOrTakeAddressOfVariable(*whileStmt->condition, name)) ||
                       (whileStmt->body != nullptr && stmtMayWriteOrTakeAddressOfVariable(*whileStmt->body, name));
            }

            if (const auto *doWhileStmt = dynamic_cast<const ast::DoWhileStmt *>(&stmt))
            {
                return (doWhileStmt->body != nullptr && stmtMayWriteOrTakeAddressOfVariable(*doWhileStmt->body, name)) ||
                       (doWhileStmt->condition != nullptr && exprMayWriteOrTakeAddressOfVariable(*doWhileStmt->condition, name));
            }

            if (const auto *ifStmt = dynamic_cast<const ast::IfStmt *>(&stmt))
            {
                return (ifStmt->condition != nullptr && exprMayWriteOrTakeAddressOfVariable(*ifStmt->condition, name)) ||
                       (ifStmt->thenBlock != nullptr && stmtMayWriteOrTakeAddressOfVariable(*ifStmt->thenBlock, name)) ||
                       (ifStmt->elseBranch != nullptr && stmtMayWriteOrTakeAddressOfVariable(*ifStmt->elseBranch, name));
            }

            if (const auto *switchStmt = dynamic_cast<const ast::SwitchStmt *>(&stmt))
                return switchStmt->lowered != nullptr && stmtMayWriteOrTakeAddressOfVariable(*switchStmt->lowered, name);

            if (const auto *matchStmt = dynamic_cast<const ast::MatchStmt *>(&stmt))
                return matchStmt->lowered != nullptr && stmtMayWriteOrTakeAddressOfVariable(*matchStmt->lowered, name);

            if (const auto *localFn = dynamic_cast<const ast::LocalFunctionDeclStmt *>(&stmt))
                return localFn->body != nullptr && stmtMayWriteOrTakeAddressOfVariable(*localFn->body, name);

            return false;
        }

        void attachCanonicalLoopMetadata(llvm::LLVMContext &context, llvm::Instruction *backedgeBranch)
        {
            // OPTIMIZATION: emit full set of loop hints so LLVM can vectorize,
            // interleave and unroll without fighting each other.
            //
            // Rationale per hint:
            //   vectorize.enable  – activates the loop vectorizer for this loop;
            //                       without it the vectorizer may skip the loop
            //                       even when -O3 / PTO enables it globally.
            //   interleave.count  – 2 iterations in flight hides load/store
            //                       latency without blowing up code size; LLVM
            //                       will still widen to full SIMD width on top.
            //   unroll.enable     – allow LLVM to unroll the (already vectorized)
            //                       loop further; no hard count so the unroller's
            //                       own cost model decides the factor.
            //
            // REMOVED: llvm.loop.unroll.count = 4.  A fixed count forced scalar
            // unrolling *before* vectorization, producing four independent scalar
            // chains that the vectorizer could not merge into a single wide
            // instruction.  Removing the count lets LLVM vectorize first and
            // then unroll the resulting vector loop – the correct order.

            auto *i1Type  = llvm::Type::getInt1Ty(context);
            auto *i32Type = llvm::Type::getInt32Ty(context);

            auto *vectorizeEnable = llvm::MDNode::get(
                context,
                {llvm::MDString::get(context, "llvm.loop.vectorize.enable"),
                 llvm::ConstantAsMetadata::get(llvm::ConstantInt::get(i1Type, 1))});

            auto *interleaveCount = llvm::MDNode::get(
                context,
                {llvm::MDString::get(context, "llvm.loop.interleave.count"),
                 llvm::ConstantAsMetadata::get(llvm::ConstantInt::get(i32Type, 2))});

            auto *unrollEnable = llvm::MDNode::get(
                context,
                {llvm::MDString::get(context, "llvm.loop.unroll.enable"),
                 llvm::ConstantAsMetadata::get(llvm::ConstantInt::get(i1Type, 1))});

            llvm::SmallVector<llvm::Metadata *, 8> loopMetadata;
            loopMetadata.push_back(nullptr); // self-reference placeholder
            loopMetadata.push_back(vectorizeEnable);
            loopMetadata.push_back(interleaveCount);
            loopMetadata.push_back(unrollEnable);

            auto *loopId = llvm::MDNode::get(context, loopMetadata);
            loopId->replaceOperandWith(0, loopId);
            backedgeBranch->setMetadata(llvm::LLVMContext::MD_loop, loopId);
        }

        [[nodiscard]] llvm::Value *emitAssumeAlignedPtr(llvm::IRBuilder<> &builder,
                                                        llvm::Module &module,
                                                        llvm::LLVMContext &context,
                                                        llvm::Value *pointer,
                                                        std::uint64_t alignment,
                                                        const std::string &name)
        {
            if (pointer == nullptr || !pointer->getType()->isPointerTy() || alignment <= 1)
                return pointer;

            // OPTIMIZATION: use llvm.assume with the dedicated "align" operand
            // bundle instead of the older ptrtoint → and → icmp → assume sequence.
            //
            // The old approach generated three visible IR instructions
            // (ptrtoint, and, icmp) that:
            //   1. Obscured the pointer type for alias analysis (ptrtoint breaks
            //      the pointer provenance chain that AA relies on).
            //   2. Added real instructions to the IR that SimplifyCFG and
            //      InstCombine had to spend budget on.
            //   3. Were sometimes not recognized as alignment hints by the
            //      loop vectorizer's memory dependence analysis.
            //
            // The operand-bundle form is a first-class alignment annotation: it
            // is invisible to most passes, never blocks AA, and is directly
            // consumed by the vectorizer, loop access analysis, and the code
            // generator to emit aligned load/store instructions.
            //
            // ABI: operand bundle "align" was introduced in LLVM 12 and is
            // stable in all LLVM versions this project supports.
            auto *assume = llvm::Intrinsic::getOrInsertDeclaration(&module, llvm::Intrinsic::assume);
            auto *trueCond = llvm::ConstantInt::getTrue(context);

            llvm::OperandBundleDef alignBundle(
                "align",
                std::vector<llvm::Value *>{
                    pointer,
                    llvm::ConstantInt::get(llvm::Type::getInt64Ty(context), alignment)});

            builder.CreateCall(assume, {trueCond}, {alignBundle});
            return pointer;
        }

        [[nodiscard]] bool exprMentionsVariable(const ast::Expr &expr, const std::string &name)
        {
            if (const auto *var = dynamic_cast<const ast::VariableExpr *>(&expr))
                return var->name == name;
            if (const auto *paren = dynamic_cast<const ast::ParenExpr *>(&expr))
                return paren->operand != nullptr && exprMentionsVariable(*paren->operand, name);
            if (const auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr))
                return unary->operand != nullptr && exprMentionsVariable(*unary->operand, name);
            if (const auto *binary = dynamic_cast<const ast::BinaryExpr *>(&expr))
                return exprMentionsVariable(*binary->left, name) || exprMentionsVariable(*binary->right, name);
            if (const auto *ternary = dynamic_cast<const ast::TernaryExpr *>(&expr))
                return exprMentionsVariable(*ternary->condition, name) || exprMentionsVariable(*ternary->thenExpr, name) || exprMentionsVariable(*ternary->elseExpr, name);
            if (const auto *ifExpr = dynamic_cast<const ast::IfExpr *>(&expr))
                return exprMentionsVariable(*ifExpr->condition, name) || exprMentionsVariable(*ifExpr->thenExpr, name) || (ifExpr->elseExpr != nullptr && exprMentionsVariable(*ifExpr->elseExpr, name));
            if (const auto *cast = dynamic_cast<const ast::CastExpr *>(&expr))
                return cast->operand != nullptr && exprMentionsVariable(*cast->operand, name);
            if (const auto *call = dynamic_cast<const ast::CallExpr *>(&expr))
            {
                for (const auto &arg : call->arguments)
                    if (exprMentionsVariable(*arg, name))
                        return true;
                return false;
            }
            if (const auto *method = dynamic_cast<const ast::MethodCallExpr *>(&expr))
            {
                if (exprMentionsVariable(*method->object, name))
                    return true;
                for (const auto &arg : method->arguments)
                    if (exprMentionsVariable(*arg, name))
                        return true;
                return false;
            }
            if (const auto *index = dynamic_cast<const ast::IndexExpr *>(&expr))
                return exprMentionsVariable(*index->object, name) || exprMentionsVariable(*index->index, name);
            if (const auto *member = dynamic_cast<const ast::MemberExpr *>(&expr))
                return exprMentionsVariable(*member->object, name);
            if (const auto *arrayLit = dynamic_cast<const ast::ArrayLiteralExpr *>(&expr))
            {
                for (const auto &element : arrayLit->elements)
                    if (exprMentionsVariable(*element, name))
                        return true;
                return false;
            }
            if (const auto *mapLit = dynamic_cast<const ast::MapLiteralExpr *>(&expr))
            {
                for (const auto &entry : mapLit->entries)
                    if (entry && (exprMentionsVariable(*entry->key, name) || exprMentionsVariable(*entry->value, name)))
                        return true;
                return false;
            }
            if (const auto *sizeExpr = dynamic_cast<const ast::SizeExpr *>(&expr))
                return sizeExpr->object != nullptr && exprMentionsVariable(*sizeExpr->object, name);
            if (const auto *push = dynamic_cast<const ast::ArrayPushExpr *>(&expr))
                return exprMentionsVariable(*push->array, name) || exprMentionsVariable(*push->value, name) || (push->index != nullptr && exprMentionsVariable(*push->index, name));
            if (const auto *insert = dynamic_cast<const ast::ArrayInsertExpr *>(&expr))
                return exprMentionsVariable(*insert->array, name) || exprMentionsVariable(*insert->index, name) || exprMentionsVariable(*insert->value, name);
            if (const auto *set = dynamic_cast<const ast::ArraySetExpr *>(&expr))
                return exprMentionsVariable(*set->array, name) || exprMentionsVariable(*set->index, name) || exprMentionsVariable(*set->value, name);
            if (const auto *rem = dynamic_cast<const ast::ArrayRemoveExpr *>(&expr))
                return exprMentionsVariable(*rem->array, name) || exprMentionsVariable(*rem->index, name);
            if (const auto *pop = dynamic_cast<const ast::ArrayPopExpr *>(&expr))
                return exprMentionsVariable(*pop->array, name);
            if (const auto *builtin = dynamic_cast<const ast::BuiltinDataExpr *>(&expr))
            {
                for (const auto &arg : builtin->arguments)
                    if (exprMentionsVariable(*arg, name))
                        return true;
                return false;
            }
            if (const auto *ctor = dynamic_cast<const ast::ConstructorCallExpr *>(&expr))
            {
                for (const auto &arg : ctor->arguments)
                    if (exprMentionsVariable(*arg, name))
                        return true;
                return false;
            }
            if (const auto *objInit = dynamic_cast<const ast::ObjectInitExpr *>(&expr))
            {
                for (const auto &fieldValue : objInit->fieldValues)
                    if (exprMentionsVariable(*fieldValue, name))
                        return true;
                return false;
            }
            if (const auto *agg = dynamic_cast<const ast::AggregateMemberInitExpr *>(&expr))
                return exprMentionsVariable(*agg->object, name) || exprMentionsVariable(*agg->value, name);
            if (const auto *varIdx = dynamic_cast<const ast::VariadicIndexExpr *>(&expr))
                return varIdx->name == name || (varIdx->index != nullptr && exprMentionsVariable(*varIdx->index, name));
            if (const auto *varSize = dynamic_cast<const ast::VariadicSizeExpr *>(&expr))
                return varSize->name == name;
            if (const auto *varFwd = dynamic_cast<const ast::VariadicForwardExpr *>(&expr))
                return varFwd->name == name;
            return false;
        }

        [[nodiscard]] bool stmtMentionsVariable(const ast::Stmt &stmt, const std::string &name)
        {
            if (const auto *block = dynamic_cast<const ast::BlockStmt *>(&stmt))
            {
                for (const auto &inner : block->statements)
                    if (stmtMentionsVariable(*inner, name))
                        return true;
                return false;
            }
            if (const auto *exprStmt = dynamic_cast<const ast::ExprStmt *>(&stmt))
                return exprMentionsVariable(*exprStmt->expr, name);
            if (const auto *decl = dynamic_cast<const ast::VariableDeclStmt *>(&stmt))
                return decl->initializer != nullptr && exprMentionsVariable(*decl->initializer, name);
            if (const auto *assign = dynamic_cast<const ast::AssignmentStmt *>(&stmt))
                return assign->name == name || exprMentionsVariable(*assign->value, name);
            if (const auto *derefAssign = dynamic_cast<const ast::DerefAssignmentStmt *>(&stmt))
                return exprMentionsVariable(*derefAssign->pointer, name) || exprMentionsVariable(*derefAssign->value, name);
            if (const auto *memberAssign = dynamic_cast<const ast::MemberAssignmentStmt *>(&stmt))
                return exprMentionsVariable(*memberAssign->object, name) || exprMentionsVariable(*memberAssign->value, name);
            if (const auto *ret = dynamic_cast<const ast::ReturnStmt *>(&stmt))
                return ret->value != nullptr && exprMentionsVariable(*ret->value, name);
            if (const auto *ifStmt = dynamic_cast<const ast::IfStmt *>(&stmt))
                return (ifStmt->condition != nullptr && exprMentionsVariable(*ifStmt->condition, name)) ||
                       (ifStmt->thenBlock != nullptr && stmtMentionsVariable(*ifStmt->thenBlock, name)) ||
                       (ifStmt->elseBranch != nullptr && stmtMentionsVariable(*ifStmt->elseBranch, name));
            if (const auto *whileStmt = dynamic_cast<const ast::WhileStmt *>(&stmt))
                return (whileStmt->condition != nullptr && exprMentionsVariable(*whileStmt->condition, name)) ||
                       (whileStmt->body != nullptr && stmtMentionsVariable(*whileStmt->body, name));
            if (const auto *doWhileStmt = dynamic_cast<const ast::DoWhileStmt *>(&stmt))
                return (doWhileStmt->condition != nullptr && exprMentionsVariable(*doWhileStmt->condition, name)) ||
                       (doWhileStmt->body != nullptr && stmtMentionsVariable(*doWhileStmt->body, name));
            if (const auto *forStmt = dynamic_cast<const ast::ForStmt *>(&stmt))
                return (forStmt->initializer != nullptr && stmtMentionsVariable(*forStmt->initializer, name)) ||
                       (forStmt->condition != nullptr && exprMentionsVariable(*forStmt->condition, name)) ||
                       (forStmt->increment != nullptr && stmtMentionsVariable(*forStmt->increment, name)) ||
                       (forStmt->body != nullptr && stmtMentionsVariable(*forStmt->body, name));
            if (const auto *switchStmt = dynamic_cast<const ast::SwitchStmt *>(&stmt))
                return switchStmt->lowered != nullptr && stmtMentionsVariable(*switchStmt->lowered, name);
            if (const auto *matchStmt = dynamic_cast<const ast::MatchStmt *>(&stmt))
                return matchStmt->lowered != nullptr && stmtMentionsVariable(*matchStmt->lowered, name);
            if (const auto *group = dynamic_cast<const ast::DeclGroupStmt *>(&stmt))
            {
                for (const auto &inner : group->statements)
                    if (stmtMentionsVariable(*inner, name))
                        return true;
                return false;
            }
            if (const auto *localFn = dynamic_cast<const ast::LocalFunctionDeclStmt *>(&stmt))
                return localFn->body != nullptr && stmtMentionsVariable(*localFn->body, name);
            return false;
        }

        [[nodiscard]] bool areEquivalentAddressableExprs(const ast::Expr &lhs, const ast::Expr &rhs)
        {
            if (const auto *lhsVar = dynamic_cast<const ast::VariableExpr *>(&lhs))
            {
                const auto *rhsVar = dynamic_cast<const ast::VariableExpr *>(&rhs);
                return rhsVar != nullptr && lhsVar->name == rhsVar->name;
            }

            if (const auto *lhsMember = dynamic_cast<const ast::MemberExpr *>(&lhs))
            {
                const auto *rhsMember = dynamic_cast<const ast::MemberExpr *>(&rhs);
                return rhsMember != nullptr && lhsMember->member == rhsMember->member &&
                       areEquivalentAddressableExprs(*lhsMember->object, *rhsMember->object);
            }

            return false;
        }

        [[nodiscard]] const ast::Expr *stripParenExpr(const ast::Expr &expr)
        {
            const ast::Expr *current = &expr;
            while (const auto *paren = dynamic_cast<const ast::ParenExpr *>(current))
                current = paren->operand.get();
            return current;
        }

        [[nodiscard]] bool areEquivalentSimpleExprs(const ast::Expr &lhsExpr, const ast::Expr &rhsExpr)
        {
            const ast::Expr *lhs = stripParenExpr(lhsExpr);
            const ast::Expr *rhs = stripParenExpr(rhsExpr);

            if (const auto *lhsInt = dynamic_cast<const ast::IntegerLiteralExpr *>(lhs))
            {
                const auto *rhsInt = dynamic_cast<const ast::IntegerLiteralExpr *>(rhs);
                return rhsInt != nullptr && lhsInt->value == rhsInt->value && lhsInt->forceUnsigned == rhsInt->forceUnsigned;
            }

            if (const auto *lhsVar = dynamic_cast<const ast::VariableExpr *>(lhs))
            {
                const auto *rhsVar = dynamic_cast<const ast::VariableExpr *>(rhs);
                return rhsVar != nullptr && lhsVar->name == rhsVar->name;
            }

            if (const auto *lhsSize = dynamic_cast<const ast::SizeExpr *>(lhs))
            {
                const auto *rhsSize = dynamic_cast<const ast::SizeExpr *>(rhs);
                return rhsSize != nullptr && lhsSize->object != nullptr && rhsSize->object != nullptr &&
                       areEquivalentAddressableExprs(*lhsSize->object, *rhsSize->object);
            }

            if (const auto *lhsBuiltin = dynamic_cast<const ast::BuiltinDataExpr *>(lhs))
            {
                const auto *rhsBuiltin = dynamic_cast<const ast::BuiltinDataExpr *>(rhs);
                return rhsBuiltin != nullptr && lhsBuiltin->name == rhsBuiltin->name &&
                       lhsBuiltin->arguments.size() == 1 && rhsBuiltin->arguments.size() == 1 &&
                       lhsBuiltin->name == "size" &&
                       areEquivalentAddressableExprs(*lhsBuiltin->arguments[0], *rhsBuiltin->arguments[0]);
            }

            return false;
        }

        [[nodiscard]] bool isZeroLiteralExpr(const ast::Expr *expr)
        {
            if (expr == nullptr)
                return false;

            expr = stripParenExpr(*expr);
            if (const auto *integer = dynamic_cast<const ast::IntegerLiteralExpr *>(expr))
                return integer->value == 0;
            if (const auto *ch = dynamic_cast<const ast::CharLiteralExpr *>(expr))
                return ch->value == 0;
            if (const auto *boolean = dynamic_cast<const ast::BoolLiteralExpr *>(expr))
                return !boolean->value;
            return false;
        }

        [[nodiscard]] bool exprHasObservableIo(const ast::Expr &expr)
        {
            if (const auto *call = dynamic_cast<const ast::CallExpr *>(&expr))
            {
                const auto &name = call->callee;
                if (name.find("print") != std::string::npos || name.find("error") != std::string::npos ||
                    name.find("read") != std::string::npos || name.find("syscall") != std::string::npos)
                    return true;
                for (const auto &arg : call->arguments)
                    if (arg && exprHasObservableIo(*arg))
                        return true;
                return false;
            }
            if (const auto *method = dynamic_cast<const ast::MethodCallExpr *>(&expr))
            {
                if (method->method.find("print") != std::string::npos || method->method.find("error") != std::string::npos ||
                    method->method.find("read") != std::string::npos || method->method.find("syscall") != std::string::npos)
                    return true;
                if (method->object && exprHasObservableIo(*method->object))
                    return true;
                for (const auto &arg : method->arguments)
                    if (arg && exprHasObservableIo(*arg))
                        return true;
                return false;
            }
            if (const auto *binary = dynamic_cast<const ast::BinaryExpr *>(&expr))
                return exprHasObservableIo(*binary->left) || exprHasObservableIo(*binary->right);
            if (const auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr))
                return exprHasObservableIo(*unary->operand);
            if (const auto *index = dynamic_cast<const ast::IndexExpr *>(&expr))
                return exprHasObservableIo(*index->object) || exprHasObservableIo(*index->index);
            if (const auto *member = dynamic_cast<const ast::MemberExpr *>(&expr))
                return exprHasObservableIo(*member->object);
            if (const auto *paren = dynamic_cast<const ast::ParenExpr *>(&expr))
                return exprHasObservableIo(*paren->operand);
            if (const auto *ternary = dynamic_cast<const ast::TernaryExpr *>(&expr))
                return exprHasObservableIo(*ternary->condition) || exprHasObservableIo(*ternary->thenExpr) || exprHasObservableIo(*ternary->elseExpr);
            if (const auto *ifExpr = dynamic_cast<const ast::IfExpr *>(&expr))
                return exprHasObservableIo(*ifExpr->condition) || exprHasObservableIo(*ifExpr->thenExpr) || (ifExpr->elseExpr != nullptr && exprHasObservableIo(*ifExpr->elseExpr));
            return false;
        }

        [[nodiscard]] bool stmtHasObservableIo(const ast::Stmt &stmt)
        {
            if (const auto *exprStmt = dynamic_cast<const ast::ExprStmt *>(&stmt))
                return exprStmt->expr && exprHasObservableIo(*exprStmt->expr);
            if (const auto *block = dynamic_cast<const ast::BlockStmt *>(&stmt))
            {
                for (const auto &inner : block->statements)
                    if (inner && stmtHasObservableIo(*inner))
                        return true;
                return false;
            }
            if (const auto *ifStmt = dynamic_cast<const ast::IfStmt *>(&stmt))
            {
                if (ifStmt->condition && exprHasObservableIo(*ifStmt->condition))
                    return true;
                if (ifStmt->thenBlock && stmtHasObservableIo(*ifStmt->thenBlock))
                    return true;
                return ifStmt->elseBranch && stmtHasObservableIo(*ifStmt->elseBranch);
            }
            if (const auto *whileStmt = dynamic_cast<const ast::WhileStmt *>(&stmt))
                return (whileStmt->condition && exprHasObservableIo(*whileStmt->condition)) || (whileStmt->body && stmtHasObservableIo(*whileStmt->body));
            if (const auto *doWhileStmt = dynamic_cast<const ast::DoWhileStmt *>(&stmt))
                return (doWhileStmt->condition && exprHasObservableIo(*doWhileStmt->condition)) || (doWhileStmt->body && stmtHasObservableIo(*doWhileStmt->body));
            if (const auto *forStmt = dynamic_cast<const ast::ForStmt *>(&stmt))
                return (forStmt->initializer && stmtHasObservableIo(*forStmt->initializer)) ||
                       (forStmt->condition && exprHasObservableIo(*forStmt->condition)) ||
                       (forStmt->increment && stmtHasObservableIo(*forStmt->increment)) ||
                       (forStmt->body && stmtHasObservableIo(*forStmt->body));
            return dynamic_cast<const ast::AsmStmt *>(&stmt) != nullptr;
        }

        [[nodiscard]] bool matchSimpleAccumulatorArrayRead(const ast::BlockStmt &body,
                                                           std::string &accumulatorName,
                                                           const ast::Expr *&arrayExpr,
                                                           std::string &indexName)
        {
            if (body.statements.size() != 1)
                return false;

            const auto *assign = dynamic_cast<const ast::AssignmentStmt *>(body.statements.front().get());
            if (assign == nullptr)
                return false;

            const auto *sumExpr = dynamic_cast<const ast::BinaryExpr *>(stripParenExpr(*assign->value));
            if (sumExpr == nullptr || sumExpr->op != "+")
                return false;

            const auto *lhsVar = dynamic_cast<const ast::VariableExpr *>(stripParenExpr(*sumExpr->left));
            if (lhsVar == nullptr || lhsVar->name != assign->name)
                return false;

            const auto *rhsExpr = stripParenExpr(*sumExpr->right);
            if (const auto *indexExpr = dynamic_cast<const ast::IndexExpr *>(rhsExpr))
            {
                const auto *indexVar = dynamic_cast<const ast::VariableExpr *>(stripParenExpr(*indexExpr->index));
                if (indexVar == nullptr)
                    return false;

                accumulatorName = assign->name;
                arrayExpr = indexExpr->object.get();
                indexName = indexVar->name;
                return true;
            }

            const auto *methodExpr = dynamic_cast<const ast::MethodCallExpr *>(rhsExpr);
            if (methodExpr == nullptr || methodExpr->arguments.size() != 1 || methodExpr->returnsSelf || methodExpr->inferredType.isVoid())
                return false;

            const auto *indexVar = dynamic_cast<const ast::VariableExpr *>(stripParenExpr(*methodExpr->arguments[0]));
            if (indexVar == nullptr)
                return false;

            accumulatorName = assign->name;
            arrayExpr = methodExpr->object.get();
            indexName = indexVar->name;
            return true;
        }
        [[nodiscard]] const ast::Expr *unwrapArraySizeExpr(const ast::Expr &expr)
        {
            if (const auto *builtin = dynamic_cast<const ast::BuiltinDataExpr *>(&expr))
            {
                if (builtin->name == "size" && builtin->arguments.size() == 1 && builtin->arguments[0]->inferredType.isArray())
                    return builtin->arguments[0].get();
            }

            if (const auto *sizeExpr = dynamic_cast<const ast::SizeExpr *>(&expr))
            {
                if (sizeExpr->object != nullptr && sizeExpr->object->inferredType.isArray())
                    return sizeExpr->object.get();
            }

            return nullptr;
        }

        struct CanonicalWrapperLoopMatch
        {
            std::string indexName;
            const ast::Expr *boundExpr{nullptr};
            bool inclusive{false};
            std::size_t bodyStatementCount{0};
        };

        [[nodiscard]] bool stmtContainsContinue(const ast::Stmt &stmt)
        {
            if (dynamic_cast<const ast::ContinueStmt *>(&stmt) != nullptr)
                return true;
            if (const auto *block = dynamic_cast<const ast::BlockStmt *>(&stmt))
            {
                for (const auto &inner : block->statements)
                    if (inner && stmtContainsContinue(*inner))
                        return true;
                return false;
            }
            if (const auto *ifStmt = dynamic_cast<const ast::IfStmt *>(&stmt))
            {
                if (ifStmt->thenBlock && stmtContainsContinue(*ifStmt->thenBlock))
                    return true;
                return ifStmt->elseBranch && stmtContainsContinue(*ifStmt->elseBranch);
            }
            if (const auto *whileStmt = dynamic_cast<const ast::WhileStmt *>(&stmt))
                return whileStmt->body && stmtContainsContinue(*whileStmt->body);
            if (const auto *doWhileStmt = dynamic_cast<const ast::DoWhileStmt *>(&stmt))
                return doWhileStmt->body && stmtContainsContinue(*doWhileStmt->body);
            if (const auto *forStmt = dynamic_cast<const ast::ForStmt *>(&stmt))
                return forStmt->body && stmtContainsContinue(*forStmt->body);
            if (const auto *groupStmt = dynamic_cast<const ast::DeclGroupStmt *>(&stmt))
            {
                for (const auto &inner : groupStmt->statements)
                    if (inner && stmtContainsContinue(*inner))
                        return true;
                return false;
            }
            return false;
        }

        [[nodiscard]] bool matchCanonicalTrailingIncrement(const ast::Stmt &stmt, const std::string &indexName)
        {
            const auto *increment = dynamic_cast<const ast::AssignmentStmt *>(&stmt);
            if (increment == nullptr || increment->name != indexName)
                return false;

            const auto *step = dynamic_cast<const ast::BinaryExpr *>(stripParenExpr(*increment->value));
            if (step == nullptr || step->op != "+")
                return false;

            const auto *stepVar = dynamic_cast<const ast::VariableExpr *>(stripParenExpr(*step->left));
            const auto *stepAmount = dynamic_cast<const ast::IntegerLiteralExpr *>(stripParenExpr(*step->right));
            return stepVar != nullptr && stepVar->name == indexName && stepAmount != nullptr && stepAmount->value == 1;
        }

        [[nodiscard]] bool matchCanonicalAscendingCondition(const ast::Expr &conditionExpr,
                                                            std::string &indexName,
                                                            const ast::Expr *&boundExpr,
                                                            bool &inclusive)
        {
            boundExpr = nullptr;
            inclusive = false;

            const auto *condition = dynamic_cast<const ast::BinaryExpr *>(stripParenExpr(conditionExpr));
            if (condition == nullptr || (condition->op != "<" && condition->op != "<="))
                return false;

            const auto *lhsVar = dynamic_cast<const ast::VariableExpr *>(stripParenExpr(*condition->left));
            if (lhsVar == nullptr)
                return false;

            indexName = lhsVar->name;
            boundExpr = condition->right.get();
            inclusive = condition->op == "<=";
            return true;
        }

        [[nodiscard]] bool matchCanonicalAscendingWhileLoop(const ast::WhileStmt &whileStmt,
                                                            CanonicalWrapperLoopMatch &match)
        {
            match = {};
            if (whileStmt.body == nullptr || whileStmt.condition == nullptr)
                return false;
            if (whileStmt.body->statements.empty())
                return false;
            if (stmtContainsContinue(*whileStmt.body))
                return false;

            if (!matchCanonicalAscendingCondition(*whileStmt.condition, match.indexName, match.boundExpr, match.inclusive))
                return false;
            if (!matchCanonicalTrailingIncrement(*whileStmt.body->statements.back(), match.indexName))
                return false;

            match.bodyStatementCount = whileStmt.body->statements.size() - 1;
            return true;
        }

        [[nodiscard]] bool matchCanonicalAscendingDoWhileLoop(const ast::DoWhileStmt &doWhileStmt,
                                                              CanonicalWrapperLoopMatch &match)
        {
            match = {};
            if (doWhileStmt.body == nullptr || doWhileStmt.condition == nullptr)
                return false;
            if (doWhileStmt.body->statements.empty())
                return false;
            if (stmtContainsContinue(*doWhileStmt.body))
                return false;

            if (!matchCanonicalAscendingCondition(*doWhileStmt.condition, match.indexName, match.boundExpr, match.inclusive))
                return false;
            if (!matchCanonicalTrailingIncrement(*doWhileStmt.body->statements.back(), match.indexName))
                return false;

            match.bodyStatementCount = doWhileStmt.body->statements.size() - 1;
            return true;
        }

        [[nodiscard]] bool matchCanonicalAscendingForLoop(const ast::ForStmt &forStmt,
                                                          std::string &indexName,
                                                          const ast::Expr *&startExpr,
                                                          const ast::Expr *&boundExpr,
                                                          bool &inclusive)
        {
            startExpr = nullptr;
            boundExpr = nullptr;
            inclusive = false;

            if (const auto *decl = dynamic_cast<const ast::VariableDeclStmt *>(forStmt.initializer.get()))
            {
                indexName = decl->name;
                startExpr = decl->initializer.get();
            }
            else if (const auto *assign = dynamic_cast<const ast::AssignmentStmt *>(forStmt.initializer.get()))
            {
                indexName = assign->name;
                startExpr = assign->value.get();
            }
            else if (const auto *group = dynamic_cast<const ast::DeclGroupStmt *>(forStmt.initializer.get()))
            {
                const ast::VariableDeclStmt *loopDecl = nullptr;
                for (auto it = group->statements.rbegin(); it != group->statements.rend(); ++it)
                {
                    if (const auto *candidate = dynamic_cast<const ast::VariableDeclStmt *>((*it).get()))
                    {
                        loopDecl = candidate;
                        break;
                    }
                }
                if (loopDecl == nullptr)
                    return false;
                indexName = loopDecl->name;
                startExpr = loopDecl->initializer.get();
            }
            else
            {
                return false;
            }

            if (startExpr == nullptr)
                return false;

            const auto *condition = dynamic_cast<const ast::BinaryExpr *>(forStmt.condition.get());
            if (condition == nullptr || (condition->op != "<" && condition->op != "<="))
                return false;

            const auto *lhsVar = dynamic_cast<const ast::VariableExpr *>(condition->left.get());
            if (lhsVar == nullptr || lhsVar->name != indexName)
                return false;

            boundExpr = condition->right.get();
            inclusive = condition->op == "<=";

            const auto *increment = dynamic_cast<const ast::AssignmentStmt *>(forStmt.increment.get());
            if (increment == nullptr || increment->name != indexName)
                return false;

            const auto *step = dynamic_cast<const ast::BinaryExpr *>(increment->value.get());
            if (step == nullptr || step->op != "+")
                return false;

            const auto *stepVar = dynamic_cast<const ast::VariableExpr *>(step->left.get());
            const auto *stepAmount = dynamic_cast<const ast::IntegerLiteralExpr *>(step->right.get());
            if (stepVar == nullptr || stepAmount == nullptr)
                return false;

            return stepVar->name == indexName && stepAmount->value == 1;
        }

        [[nodiscard]] const ast::ArrayPushExpr *matchSingleSimpleAppendPush(const ast::BlockStmt &body)
        {
            if (body.statements.size() != 1)
                return nullptr;

            const auto *exprStmt = dynamic_cast<const ast::ExprStmt *>(body.statements.front().get());
            if (exprStmt == nullptr)
                return nullptr;

            const auto *pushExpr = dynamic_cast<const ast::ArrayPushExpr *>(exprStmt->expr.get());
            if (pushExpr == nullptr || pushExpr->index != nullptr)
                return nullptr;

            return pushExpr;
        }

        [[nodiscard]] const ast::MethodCallExpr *matchSimpleMethodCallStmt(const ast::Stmt &stmt,
                                                                           std::size_t argumentCount)
        {
            const auto *exprStmt = dynamic_cast<const ast::ExprStmt *>(&stmt);
            if (exprStmt == nullptr)
                return nullptr;

            const auto *call = dynamic_cast<const ast::MethodCallExpr *>(exprStmt->expr.get());
            if (call == nullptr || call->arguments.size() != argumentCount)
                return nullptr;

            return call;
        }

        [[nodiscard]] const ast::MethodCallExpr *matchSingleSimpleMethodCall(const ast::BlockStmt &body,
                                                                             std::size_t argumentCount)
        {
            if (body.statements.size() != 1)
                return nullptr;

            return matchSimpleMethodCallStmt(*body.statements.front(), argumentCount);
        }

        [[nodiscard]] bool isTriviallyMemTransferableType(const core::TypeRef &type)
        {
            if (type.isPointer() || type.isBool() || type.isChar() || type.isInt() || type.isUInt() ||
                type.isLong() || type.isFloat() || type.isDouble() || isBuiltinTextScalar(type))
                return true;

            if (type.isArray())
                return isTriviallyMemTransferableType(type.arrayElementType());

            return false;
        }

        struct SimpleIndexedCopyLoopMatch
        {
            const ast::Expr *destinationBase{nullptr};
            const ast::Expr *sourceBase{nullptr};
            core::TypeRef destinationType{};
            core::TypeRef sourceType{};
            core::TypeRef elementType{};
        };

        [[nodiscard]] std::optional<SimpleIndexedCopyLoopMatch> matchSimpleIndexedCopyLoopPrefix(const ast::BlockStmt &body,
                                                                                                std::size_t statementCount,
                                                                                                const std::string &indexName)
        {
            if (statementCount != 1 || body.statements.empty())
                return std::nullopt;

            const auto *exprStmt = dynamic_cast<const ast::ExprStmt *>(body.statements.front().get());
            if (exprStmt == nullptr)
                return std::nullopt;

            const auto *setExpr = dynamic_cast<const ast::ArraySetExpr *>(exprStmt->expr.get());
            if (setExpr == nullptr)
                return std::nullopt;

            const auto *dstIndexVar = dynamic_cast<const ast::VariableExpr *>(stripParenExpr(*setExpr->index));
            if (dstIndexVar == nullptr || dstIndexVar->name != indexName)
                return std::nullopt;

            const auto *srcIndex = dynamic_cast<const ast::IndexExpr *>(stripParenExpr(*setExpr->value));
            if (srcIndex == nullptr)
                return std::nullopt;

            const auto *srcIndexVar = dynamic_cast<const ast::VariableExpr *>(stripParenExpr(*srcIndex->index));
            if (srcIndexVar == nullptr || srcIndexVar->name != indexName)
                return std::nullopt;

            const auto *destinationBase = stripParenExpr(*setExpr->array);
            const auto *sourceBase = stripParenExpr(*srcIndex->object);
            const auto destinationType = setExpr->array->inferredType;
            const auto sourceType = srcIndex->object->inferredType;

            core::TypeRef destinationElementType;
            if (destinationType.isPointer())
                destinationElementType = destinationType.pointeeType();
            else if (destinationType.isArray())
                destinationElementType = destinationType.arrayElementType();
            else
                return std::nullopt;

            core::TypeRef sourceElementType;
            if (sourceType.isPointer())
                sourceElementType = sourceType.pointeeType();
            else if (sourceType.isArray())
                sourceElementType = sourceType.arrayElementType();
            else
                return std::nullopt;

            if (!(destinationElementType == sourceElementType) || !isTriviallyMemTransferableType(destinationElementType))
                return std::nullopt;

            return SimpleIndexedCopyLoopMatch{destinationBase, sourceBase, destinationType, sourceType, destinationElementType};
        }

        [[nodiscard]] std::optional<SimpleIndexedCopyLoopMatch> matchSingleSimpleIndexedCopyLoop(const ast::BlockStmt &body,
                                                                                                 const std::string &indexName)
        {
            return matchSimpleIndexedCopyLoopPrefix(body, body.statements.size(), indexName);
        }

        enum class InferredStructMethodRole
        {
            None,
            StorageAccessor,
            SizeAccessor,
            CapacityAccessor,
            IndexedGetter,
            AppendOne,
            ReserveLike,
            ClearLike,
            DestroyLike,
            EmptyCheck,
            ValueBuilder,
        };

        [[nodiscard]] bool isNullLiteralExpr(const ast::Expr *expr)
        {
            if (expr == nullptr)
                return false;
            expr = stripParenExpr(*expr);
            return dynamic_cast<const ast::NullLiteralExpr *>(expr) != nullptr;
        }

        [[nodiscard]] bool isOneLiteralExpr(const ast::Expr *expr)
        {
            if (expr == nullptr)
                return false;
            expr = stripParenExpr(*expr);
            if (const auto *integer = dynamic_cast<const ast::IntegerLiteralExpr *>(expr))
                return integer->value == 1;
            return false;
        }

        [[nodiscard]] std::optional<std::string> referencedLayoutField(const ast::Expr &expr, const ClassLayout &layout)
        {
            const auto *current = stripParenExpr(expr);
            if (const auto *variable = dynamic_cast<const ast::VariableExpr *>(current))
            {
                if (layout.fieldTypes.contains(variable->name))
                    return variable->name;
            }
            if (const auto *member = dynamic_cast<const ast::MemberExpr *>(current))
            {
                if (layout.fieldTypes.contains(member->member))
                    return member->member;
            }
            return std::nullopt;
        }

        void visitExprRecursive(const ast::Expr *expr, const std::function<void(const ast::Expr &)> &visitor)
        {
            if (expr == nullptr)
                return;

            visitor(*expr);
            expr = stripParenExpr(*expr);

            if (const auto *paren = dynamic_cast<const ast::ParenExpr *>(expr))
            {
                visitExprRecursive(paren->operand.get(), visitor);
                return;
            }
            if (const auto *unary = dynamic_cast<const ast::UnaryExpr *>(expr))
            {
                visitExprRecursive(unary->operand.get(), visitor);
                return;
            }
            if (const auto *binary = dynamic_cast<const ast::BinaryExpr *>(expr))
            {
                visitExprRecursive(binary->left.get(), visitor);
                visitExprRecursive(binary->right.get(), visitor);
                return;
            }
            if (const auto *ternary = dynamic_cast<const ast::TernaryExpr *>(expr))
            {
                visitExprRecursive(ternary->condition.get(), visitor);
                visitExprRecursive(ternary->thenExpr.get(), visitor);
                visitExprRecursive(ternary->elseExpr.get(), visitor);
                return;
            }
            if (const auto *ifExpr = dynamic_cast<const ast::IfExpr *>(expr))
            {
                visitExprRecursive(ifExpr->condition.get(), visitor);
                visitExprRecursive(ifExpr->thenExpr.get(), visitor);
                visitExprRecursive(ifExpr->elseExpr.get(), visitor);
                return;
            }
            if (const auto *call = dynamic_cast<const ast::CallExpr *>(expr))
            {
                for (const auto &argument : call->arguments)
                    visitExprRecursive(argument.get(), visitor);
                return;
            }
            if (const auto *index = dynamic_cast<const ast::IndexExpr *>(expr))
            {
                visitExprRecursive(index->object.get(), visitor);
                visitExprRecursive(index->index.get(), visitor);
                return;
            }
            if (const auto *sizeExpr = dynamic_cast<const ast::SizeExpr *>(expr))
            {
                visitExprRecursive(sizeExpr->object.get(), visitor);
                return;
            }
            if (const auto *push = dynamic_cast<const ast::ArrayPushExpr *>(expr))
            {
                visitExprRecursive(push->array.get(), visitor);
                visitExprRecursive(push->value.get(), visitor);
                visitExprRecursive(push->index.get(), visitor);
                return;
            }
            if (const auto *insert = dynamic_cast<const ast::ArrayInsertExpr *>(expr))
            {
                visitExprRecursive(insert->array.get(), visitor);
                visitExprRecursive(insert->index.get(), visitor);
                visitExprRecursive(insert->value.get(), visitor);
                return;
            }
            if (const auto *set = dynamic_cast<const ast::ArraySetExpr *>(expr))
            {
                visitExprRecursive(set->array.get(), visitor);
                visitExprRecursive(set->index.get(), visitor);
                visitExprRecursive(set->value.get(), visitor);
                return;
            }
            if (const auto *remove = dynamic_cast<const ast::ArrayRemoveExpr *>(expr))
            {
                visitExprRecursive(remove->array.get(), visitor);
                visitExprRecursive(remove->index.get(), visitor);
                return;
            }
            if (const auto *pop = dynamic_cast<const ast::ArrayPopExpr *>(expr))
            {
                visitExprRecursive(pop->array.get(), visitor);
                return;
            }
            if (const auto *member = dynamic_cast<const ast::MemberExpr *>(expr))
            {
                visitExprRecursive(member->object.get(), visitor);
                return;
            }
            if (const auto *method = dynamic_cast<const ast::MethodCallExpr *>(expr))
            {
                visitExprRecursive(method->object.get(), visitor);
                for (const auto &argument : method->arguments)
                    visitExprRecursive(argument.get(), visitor);
                return;
            }
            if (const auto *builtin = dynamic_cast<const ast::BuiltinDataExpr *>(expr))
            {
                for (const auto &argument : builtin->arguments)
                    visitExprRecursive(argument.get(), visitor);
                return;
            }
            if (const auto *ctor = dynamic_cast<const ast::ConstructorCallExpr *>(expr))
            {
                for (const auto &argument : ctor->arguments)
                    visitExprRecursive(argument.get(), visitor);
                return;
            }
            if (const auto *objectInit = dynamic_cast<const ast::ObjectInitExpr *>(expr))
            {
                for (const auto &value : objectInit->fieldValues)
                    visitExprRecursive(value.get(), visitor);
                return;
            }
            if (const auto *aggregate = dynamic_cast<const ast::AggregateMemberInitExpr *>(expr))
            {
                visitExprRecursive(aggregate->object.get(), visitor);
                visitExprRecursive(aggregate->value.get(), visitor);
                return;
            }
            if (const auto *cast = dynamic_cast<const ast::CastExpr *>(expr))
            {
                visitExprRecursive(cast->operand.get(), visitor);
                return;
            }
            if (const auto *mapLiteral = dynamic_cast<const ast::MapLiteralExpr *>(expr))
            {
                for (const auto &entry : mapLiteral->entries)
                {
                    if (entry != nullptr)
                    {
                        visitExprRecursive(entry->key.get(), visitor);
                        visitExprRecursive(entry->value.get(), visitor);
                    }
                }
                return;
            }
            if (const auto *arrayLiteral = dynamic_cast<const ast::ArrayLiteralExpr *>(expr))
            {
                for (const auto &element : arrayLiteral->elements)
                    visitExprRecursive(element.get(), visitor);
                return;
            }
        }

        void visitStmtRecursive(const ast::Stmt *stmt,
                                const std::function<void(const ast::Stmt &)> &stmtVisitor,
                                const std::function<void(const ast::Expr &)> &exprVisitor)
        {
            if (stmt == nullptr)
                return;

            stmtVisitor(*stmt);
            if (const auto *decl = dynamic_cast<const ast::VariableDeclStmt *>(stmt))
            {
                visitExprRecursive(decl->initializer.get(), exprVisitor);
                return;
            }
            if (const auto *group = dynamic_cast<const ast::DeclGroupStmt *>(stmt))
            {
                for (const auto &child : group->statements)
                    visitStmtRecursive(child.get(), stmtVisitor, exprVisitor);
                return;
            }
            if (const auto *assign = dynamic_cast<const ast::AssignmentStmt *>(stmt))
            {
                visitExprRecursive(assign->value.get(), exprVisitor);
                return;
            }
            if (const auto *derefAssign = dynamic_cast<const ast::DerefAssignmentStmt *>(stmt))
            {
                visitExprRecursive(derefAssign->pointer.get(), exprVisitor);
                visitExprRecursive(derefAssign->value.get(), exprVisitor);
                return;
            }
            if (const auto *ret = dynamic_cast<const ast::ReturnStmt *>(stmt))
            {
                visitExprRecursive(ret->value.get(), exprVisitor);
                return;
            }
            if (const auto *exprStmt = dynamic_cast<const ast::ExprStmt *>(stmt))
            {
                visitExprRecursive(exprStmt->expr.get(), exprVisitor);
                return;
            }
            if (const auto *block = dynamic_cast<const ast::BlockStmt *>(stmt))
            {
                for (const auto &child : block->statements)
                    visitStmtRecursive(child.get(), stmtVisitor, exprVisitor);
                return;
            }
            if (const auto *localFn = dynamic_cast<const ast::LocalFunctionDeclStmt *>(stmt))
            {
                visitStmtRecursive(localFn->body.get(), stmtVisitor, exprVisitor);
                return;
            }
            if (const auto *ifStmt = dynamic_cast<const ast::IfStmt *>(stmt))
            {
                visitExprRecursive(ifStmt->condition.get(), exprVisitor);
                visitStmtRecursive(ifStmt->thenBlock.get(), stmtVisitor, exprVisitor);
                visitStmtRecursive(ifStmt->elseBranch.get(), stmtVisitor, exprVisitor);
                return;
            }
            if (const auto *whileStmt = dynamic_cast<const ast::WhileStmt *>(stmt))
            {
                visitExprRecursive(whileStmt->condition.get(), exprVisitor);
                visitStmtRecursive(whileStmt->body.get(), stmtVisitor, exprVisitor);
                return;
            }
            if (const auto *doStmt = dynamic_cast<const ast::DoWhileStmt *>(stmt))
            {
                visitStmtRecursive(doStmt->body.get(), stmtVisitor, exprVisitor);
                visitExprRecursive(doStmt->condition.get(), exprVisitor);
                return;
            }
            if (const auto *forStmt = dynamic_cast<const ast::ForStmt *>(stmt))
            {
                visitStmtRecursive(forStmt->initializer.get(), stmtVisitor, exprVisitor);
                visitExprRecursive(forStmt->condition.get(), exprVisitor);
                visitStmtRecursive(forStmt->increment.get(), stmtVisitor, exprVisitor);
                visitStmtRecursive(forStmt->body.get(), stmtVisitor, exprVisitor);
                return;
            }
            if (const auto *switchStmt = dynamic_cast<const ast::SwitchStmt *>(stmt))
            {
                visitStmtRecursive(switchStmt->lowered.get(), stmtVisitor, exprVisitor);
                return;
            }
            if (const auto *matchStmt = dynamic_cast<const ast::MatchStmt *>(stmt))
            {
                visitStmtRecursive(matchStmt->lowered.get(), stmtVisitor, exprVisitor);
                return;
            }
            if (const auto *memberAssign = dynamic_cast<const ast::MemberAssignmentStmt *>(stmt))
            {
                visitExprRecursive(memberAssign->object.get(), exprVisitor);
                visitExprRecursive(memberAssign->value.get(), exprVisitor);
                return;
            }
        }

        [[nodiscard]] bool exprReferencesParameter(const ast::Expr *expr, const std::string &parameterName)
        {
            bool found = false;
            visitExprRecursive(expr, [&](const ast::Expr &node)
                               {
                                   if (const auto *variable = dynamic_cast<const ast::VariableExpr *>(stripParenExpr(node));
                                       variable != nullptr && variable->name == parameterName)
                                       found = true; });
            return found;
        }

        [[nodiscard]] bool methodTouchesField(const ast::MemberFunctionDecl &method,
                                              const ClassLayout &layout,
                                              const std::string &fieldName)
        {
            bool found = false;
            visitStmtRecursive(method.body.get(), [&](const ast::Stmt &) {}, [&](const ast::Expr &node)
                               {
                                   if (!found)
                                   {
                                       const auto referenced = referencedLayoutField(node, layout);
                                       found = referenced.has_value() && *referenced == fieldName;
                                   } });
            return found;
        }

        [[nodiscard]] bool methodReturnsFieldDirectly(const ast::MemberFunctionDecl &method,
                                                      const ClassLayout &layout,
                                                      const std::string &fieldName)
        {
            bool matched = false;
            visitStmtRecursive(method.body.get(), [&](const ast::Stmt &stmt)
                               {
                                   if (matched)
                                       return;
                                   const auto *ret = dynamic_cast<const ast::ReturnStmt *>(&stmt);
                                   if (ret == nullptr || ret->value == nullptr)
                                       return;
                                   const auto referenced = referencedLayoutField(*ret->value, layout);
                                   matched = referenced.has_value() && *referenced == fieldName; }, [&](const ast::Expr &) {});
            return matched;
        }

        [[nodiscard]] bool methodReturnsIndexedField(const ast::MemberFunctionDecl &method,
                                                     const ClassLayout &layout,
                                                     const std::string &fieldName,
                                                     const std::string &parameterName)
        {
            bool matched = false;
            visitStmtRecursive(method.body.get(), [&](const ast::Stmt &stmt)
                               {
                                   if (matched)
                                       return;
                                   const auto *ret = dynamic_cast<const ast::ReturnStmt *>(&stmt);
                                   if (ret == nullptr || ret->value == nullptr)
                                       return;
                                   const auto *indexExpr = dynamic_cast<const ast::IndexExpr *>(stripParenExpr(*ret->value));
                                   if (indexExpr == nullptr || indexExpr->object == nullptr)
                                       return;
                                   const auto referenced = referencedLayoutField(*indexExpr->object, layout);
                                   matched = referenced.has_value() && *referenced == fieldName && exprReferencesParameter(indexExpr->index.get(), parameterName); }, [&](const ast::Expr &) {});
            return matched;
        }

        [[nodiscard]] bool methodWritesZeroToField(const ast::MemberFunctionDecl &method,
                                                   const std::string &fieldName)
        {
            bool matched = false;
            visitStmtRecursive(method.body.get(), [&](const ast::Stmt &stmt)
                               {
                                   if (matched)
                                       return;
                                   if (const auto *assign = dynamic_cast<const ast::AssignmentStmt *>(&stmt))
                                   {
                                       matched = assign->name == fieldName && isZeroLiteralExpr(assign->value.get());
                                       return;
                                   }
                                   if (const auto *memberAssign = dynamic_cast<const ast::MemberAssignmentStmt *>(&stmt))
                                       matched = memberAssign->member == fieldName && isZeroLiteralExpr(memberAssign->value.get()); }, [&](const ast::Expr &) {});
            return matched;
        }

        [[nodiscard]] bool methodWritesNullToField(const ast::MemberFunctionDecl &method,
                                                   const std::string &fieldName)
        {
            bool matched = false;
            visitStmtRecursive(method.body.get(), [&](const ast::Stmt &stmt)
                               {
                                   if (matched)
                                       return;
                                   if (const auto *assign = dynamic_cast<const ast::AssignmentStmt *>(&stmt))
                                   {
                                       matched = assign->name == fieldName && isNullLiteralExpr(assign->value.get());
                                       return;
                                   }
                                   if (const auto *memberAssign = dynamic_cast<const ast::MemberAssignmentStmt *>(&stmt))
                                       matched = memberAssign->member == fieldName && isNullLiteralExpr(memberAssign->value.get()); }, [&](const ast::Expr &) {});
            return matched;
        }

        [[nodiscard]] bool methodAssignsFieldFromParameter(const ast::MemberFunctionDecl &method,
                                                           const std::string &fieldName,
                                                           const std::string &parameterName)
        {
            bool matched = false;
            visitStmtRecursive(method.body.get(), [&](const ast::Stmt &stmt)
                               {
                                   if (matched)
                                       return;
                                   if (const auto *assign = dynamic_cast<const ast::AssignmentStmt *>(&stmt))
                                   {
                                       matched = assign->name == fieldName && exprReferencesParameter(assign->value.get(), parameterName);
                                       return;
                                   }
                                   if (const auto *memberAssign = dynamic_cast<const ast::MemberAssignmentStmt *>(&stmt))
                                       matched = memberAssign->member == fieldName && exprReferencesParameter(memberAssign->value.get(), parameterName); }, [&](const ast::Expr &) {});
            return matched;
        }

        [[nodiscard]] bool methodAdjustsFieldByOne(const ast::MemberFunctionDecl &method,
                                                   const ClassLayout &layout,
                                                   const std::string &fieldName)
        {
            bool matched = false;
            visitStmtRecursive(method.body.get(), [&](const ast::Stmt &stmt)
                               {
                                   if (matched)
                                       return;

                                   const ast::Expr *valueExpr = nullptr;
                                   if (const auto *assign = dynamic_cast<const ast::AssignmentStmt *>(&stmt))
                                   {
                                       if (assign->name != fieldName)
                                           return;
                                       valueExpr = assign->value.get();
                                   }
                                   else if (const auto *memberAssign = dynamic_cast<const ast::MemberAssignmentStmt *>(&stmt))
                                   {
                                       if (memberAssign->member != fieldName)
                                           return;
                                       valueExpr = memberAssign->value.get();
                                   }
                                   else
                                   {
                                       return;
                                   }

                                   const auto *binary = valueExpr != nullptr ? dynamic_cast<const ast::BinaryExpr *>(stripParenExpr(*valueExpr)) : nullptr;
                                   if (binary == nullptr || (binary->op != "+" && binary->op != "-"))
                                       return;
                                   const auto lhsField = binary->left != nullptr ? referencedLayoutField(*binary->left, layout) : std::nullopt;
                                   matched = lhsField.has_value() && *lhsField == fieldName && isOneLiteralExpr(binary->right.get()); }, [&](const ast::Expr &) {});
            return matched;
        }

        [[nodiscard]] bool methodComparesFieldWithParameter(const ast::MemberFunctionDecl &method,
                                                            const ClassLayout &layout,
                                                            const std::string &fieldName,
                                                            const std::string &parameterName)
        {
            bool matched = false;
            visitStmtRecursive(method.body.get(), [&](const ast::Stmt &) {}, [&](const ast::Expr &node)
                               {
                                   if (matched)
                                       return;
                                   const auto *binary = dynamic_cast<const ast::BinaryExpr *>(stripParenExpr(node));
                                   if (binary == nullptr)
                                       return;
                                   const auto lhsField = binary->left != nullptr ? referencedLayoutField(*binary->left, layout) : std::nullopt;
                                   const auto rhsField = binary->right != nullptr ? referencedLayoutField(*binary->right, layout) : std::nullopt;
                                   matched = (lhsField.has_value() && *lhsField == fieldName && exprReferencesParameter(binary->right.get(), parameterName)) ||
                                             (rhsField.has_value() && *rhsField == fieldName && exprReferencesParameter(binary->left.get(), parameterName)); });
            return matched;
        }

        [[nodiscard]] bool methodComparesFieldWithZero(const ast::MemberFunctionDecl &method,
                                                       const ClassLayout &layout,
                                                       const std::string &fieldName)
        {
            bool matched = false;
            visitStmtRecursive(method.body.get(), [&](const ast::Stmt &) {}, [&](const ast::Expr &node)
                               {
                                   if (matched)
                                       return;
                                   const auto *binary = dynamic_cast<const ast::BinaryExpr *>(stripParenExpr(node));
                                   if (binary == nullptr)
                                       return;
                                   const auto lhsField = binary->left != nullptr ? referencedLayoutField(*binary->left, layout) : std::nullopt;
                                   const auto rhsField = binary->right != nullptr ? referencedLayoutField(*binary->right, layout) : std::nullopt;
                                   matched = (lhsField.has_value() && *lhsField == fieldName && isZeroLiteralExpr(binary->right.get())) ||
                                             (rhsField.has_value() && *rhsField == fieldName && isZeroLiteralExpr(binary->left.get())); });
            return matched;
        }

        [[nodiscard]] bool methodWritesIndexedStorage(const ast::MemberFunctionDecl &method,
                                                      const ClassLayout &layout,
                                                      const std::string &fieldName)
        {
            bool matched = false;
            visitStmtRecursive(method.body.get(), [&](const ast::Stmt &) {}, [&](const ast::Expr &node)
                               {
                                   if (matched)
                                       return;
                                   if (const auto *set = dynamic_cast<const ast::ArraySetExpr *>(stripParenExpr(node)))
                                   {
                                       if (set->array != nullptr)
                                       {
                                           const auto referenced = referencedLayoutField(*set->array, layout);
                                           matched = referenced.has_value() && *referenced == fieldName;
                                       }
                                       return;
                                   }
                                   if (const auto *push = dynamic_cast<const ast::ArrayPushExpr *>(stripParenExpr(node)))
                                   {
                                       if (push->array != nullptr)
                                       {
                                           const auto referenced = referencedLayoutField(*push->array, layout);
                                           matched = referenced.has_value() && *referenced == fieldName;
                                       }
                                   } });
            return matched;
        }

        [[nodiscard]] std::string selectBestScoredField(const std::vector<std::pair<std::string, int>> &scores)
        {
            if (scores.empty())
                return {};

            int bestScore = std::numeric_limits<int>::min();
            std::string bestField;
            bool ambiguous = false;
            for (const auto &[fieldName, score] : scores)
            {
                if (score > bestScore)
                {
                    bestScore = score;
                    bestField = fieldName;
                    ambiguous = false;
                }
                else if (score == bestScore)
                {
                    ambiguous = true;
                }
            }
            if (bestScore <= 0 || ambiguous)
                return {};
            return bestField;
        }

        [[nodiscard]] std::string detectIndexedStorageField(const ClassLayout &layout)
        {
            if (!layout.indexedStorageField.empty())
                return layout.indexedStorageField;

            std::vector<std::pair<std::string, int>> scores;
            for (const auto &fieldName : layout.fieldOrder)
            {
                const auto typeIt = layout.fieldTypes.find(fieldName);
                if (typeIt == layout.fieldTypes.end())
                    continue;
                const auto &fieldType = typeIt->second;
                if (!fieldType.isPointer() && !fieldType.isArray())
                    continue;

                int score = 4;
                for (const auto &[_, method] : layout.methods)
                {
                    if (method == nullptr)
                        continue;
                    if (methodReturnsFieldDirectly(*method, layout, fieldName))
                        score += 10;
                    if (!method->parameters.empty() && methodReturnsIndexedField(*method, layout, fieldName, method->parameters.front().name))
                        score += 12;
                    if (methodWritesIndexedStorage(*method, layout, fieldName))
                        score += 9;
                    if (methodWritesNullToField(*method, fieldName))
                        score += 2;
                    if (methodTouchesField(*method, layout, fieldName))
                        score += 1;
                }
                scores.emplace_back(fieldName, score);
            }
            return selectBestScoredField(scores);
        }

        [[nodiscard]] std::string detectIndexedSizeField(const ClassLayout &layout)
        {
            if (!layout.indexedSizeField.empty())
                return layout.indexedSizeField;

            std::vector<std::pair<std::string, int>> scores;
            for (const auto &fieldName : layout.fieldOrder)
            {
                const auto typeIt = layout.fieldTypes.find(fieldName);
                if (typeIt == layout.fieldTypes.end() || !typeIt->second.isNumeric())
                    continue;

                int score = 3;
                for (const auto &[_, method] : layout.methods)
                {
                    if (method == nullptr)
                        continue;
                    if (method->parameters.empty() && method->returnType.isNumeric() && methodReturnsFieldDirectly(*method, layout, fieldName))
                        score += 12;
                    if (methodAdjustsFieldByOne(*method, layout, fieldName))
                        score += 9;
                    if (methodWritesZeroToField(*method, fieldName))
                        score += 5;
                    if (methodComparesFieldWithZero(*method, layout, fieldName))
                        score += 3;
                }
                scores.emplace_back(fieldName, score);
            }
            return selectBestScoredField(scores);
        }

        [[nodiscard]] std::string detectIndexedCapacityField(const ClassLayout &layout)
        {
            const auto sizeField = detectIndexedSizeField(layout);
            std::vector<std::pair<std::string, int>> scores;
            for (const auto &fieldName : layout.fieldOrder)
            {
                if (!sizeField.empty() && fieldName == sizeField)
                    continue;
                const auto typeIt = layout.fieldTypes.find(fieldName);
                if (typeIt == layout.fieldTypes.end() || !typeIt->second.isNumeric())
                    continue;

                int score = 0;
                for (const auto &[_, method] : layout.methods)
                {
                    if (method == nullptr || method->isStatic || method->parameters.size() != 1 || !method->parameters.front().type.isNumeric())
                        continue;
                    const auto &parameterName = method->parameters.front().name;
                    if (methodAssignsFieldFromParameter(*method, fieldName, parameterName))
                        score += 12;
                    if (methodComparesFieldWithParameter(*method, layout, fieldName, parameterName))
                        score += 8;
                }
                for (const auto &[_, method] : layout.methods)
                {
                    if (method != nullptr && methodWritesZeroToField(*method, fieldName))
                    {
                        score += 1;
                        break;
                    }
                }
                scores.emplace_back(fieldName, score);
            }
            return selectBestScoredField(scores);
        }


        struct IndexedStorageAccessMatch
        {
            const ClassLayout *layout{nullptr};
            const ast::Expr *objectExpr{nullptr};
            const ast::Expr *storageExpr{nullptr};
            std::string storageField;
            std::string sizeField;
            core::TypeRef storageType{};
            core::TypeRef sizeType{};
        };

        [[nodiscard]] std::optional<IndexedStorageAccessMatch> matchIndexedStorageAccessExpr(
            const ast::Expr &expr,
            const std::unordered_map<std::string, ClassLayout> &classes)
        {
            const auto *current = stripParenExpr(expr);
            const auto *member = dynamic_cast<const ast::MemberExpr *>(current);
            const ast::Expr *objectExpr = member != nullptr ? stripParenExpr(*member->object) : current;
            if (objectExpr == nullptr || objectExpr->inferredType.kind != core::BuiltinTypeKind::Class)
                return std::nullopt;

            const auto classIt = classes.find(objectExpr->inferredType.name);
            if (classIt == classes.end())
                return std::nullopt;

            const auto &layout = classIt->second;
            const auto storageField = detectIndexedStorageField(layout);
            if (storageField.empty())
                return std::nullopt;

            if (member != nullptr && member->member != storageField)
                return std::nullopt;
            if (member == nullptr && current->inferredType.kind != core::BuiltinTypeKind::Class)
                return std::nullopt;

            const auto storageTypeIt = layout.fieldTypes.find(storageField);
            if (storageTypeIt == layout.fieldTypes.end())
                return std::nullopt;
            if (!storageTypeIt->second.isPointer() && !storageTypeIt->second.isArray())
                return std::nullopt;

            IndexedStorageAccessMatch match;
            match.layout = &layout;
            match.objectExpr = objectExpr;
            match.storageExpr = current;
            match.storageField = storageField;
            match.storageType = storageTypeIt->second;
            match.sizeField = detectIndexedSizeField(layout);
            if (!match.sizeField.empty())
            {
                if (const auto sizeTypeIt = layout.fieldTypes.find(match.sizeField); sizeTypeIt != layout.fieldTypes.end())
                    match.sizeType = sizeTypeIt->second;
            }
            return match;
        }

        [[nodiscard]] bool matchesIndexedStorageAccessExpr(const ast::Expr &candidate,
                                                           const ast::Expr &objectExpr,
                                                           const ClassLayout &layout)
        {
            const auto *current = stripParenExpr(candidate);
            if (areEquivalentAddressableExprs(*current, objectExpr))
                return true;

            const auto storageField = detectIndexedStorageField(layout);
            const auto *member = dynamic_cast<const ast::MemberExpr *>(current);
            return member != nullptr && !storageField.empty() && member->member == storageField &&
                   member->object != nullptr && areEquivalentAddressableExprs(*stripParenExpr(*member->object), objectExpr);
        }

        [[nodiscard]] bool hasIndexedStorageShape(const ClassLayout &layout)
        {
            const auto storageField = detectIndexedStorageField(layout);
            const auto sizeField = detectIndexedSizeField(layout);
            if (storageField.empty() || sizeField.empty())
                return false;
            const auto storageIt = layout.fieldTypes.find(storageField);
            const auto sizeIt = layout.fieldTypes.find(sizeField);
            return storageIt != layout.fieldTypes.end() && sizeIt != layout.fieldTypes.end() &&
                   (storageIt->second.isPointer() || storageIt->second.isArray()) && sizeIt->second.isNumeric();
        }

        [[nodiscard]] bool isBuiltinTextScalar(const core::TypeRef &type)
        {
            return type.kind == core::BuiltinTypeKind::String;
        }

        [[nodiscard]] bool isPointerLikeValueType(const core::TypeRef &type)
        {
            return type.isPointer() || isBuiltinTextScalar(type);
        }

        [[nodiscard]] bool isPrintfStringCompatibleType(const core::TypeRef &type)
        {
            return isBuiltinTextScalar(type) || (type.isPointer() && type.pointeeType().isChar());
        }

        [[nodiscard]] std::string detectTextDataField(const ClassLayout &layout)
        {
            if (!layout.textDataField.empty())
                return layout.textDataField;

            std::vector<std::pair<std::string, int>> scores;
            for (const auto &fieldName : layout.fieldOrder)
            {
                const auto typeIt = layout.fieldTypes.find(fieldName);
                if (typeIt == layout.fieldTypes.end())
                    continue;
                const auto &fieldType = typeIt->second;
                if (!(fieldType.isPointer() && fieldType.pointeeType().isChar()))
                    continue;

                int score = 8;
                const auto storageField = detectIndexedStorageField(layout);
                if (!storageField.empty() && storageField == fieldName)
                    score += 12;
                for (const auto &[_, method] : layout.methods)
                {
                    if (method == nullptr)
                        continue;
                    if (method->parameters.empty() && method->returnType.isPointer() && method->returnType.pointeeType().isChar() &&
                        methodReturnsFieldDirectly(*method, layout, fieldName))
                        score += 10;
                }
                scores.emplace_back(fieldName, score);
            }
            return selectBestScoredField(scores);
        }

        [[nodiscard]] std::string detectTextLengthField(const ClassLayout &layout)
        {
            if (!layout.textLengthField.empty())
                return layout.textLengthField;

            const auto sizeField = detectIndexedSizeField(layout);
            if (!sizeField.empty())
                return sizeField;

            std::vector<std::pair<std::string, int>> scores;
            for (const auto &fieldName : layout.fieldOrder)
            {
                const auto typeIt = layout.fieldTypes.find(fieldName);
                if (typeIt == layout.fieldTypes.end() || !typeIt->second.isNumeric())
                    continue;
                int score = 0;
                for (const auto &[_, method] : layout.methods)
                {
                    if (method != nullptr && method->parameters.empty() && method->returnType.isNumeric() && methodReturnsFieldDirectly(*method, layout, fieldName))
                        score += 8;
                }
                scores.emplace_back(fieldName, score);
            }
            return selectBestScoredField(scores);
        }

        [[nodiscard]] bool isTextLikeClassLayout(const ClassLayout &layout)
        {
            const auto dataField = detectTextDataField(layout);
            if (dataField.empty())
                return false;
            const auto lengthField = detectTextLengthField(layout);
            return !lengthField.empty() || hasIndexedStorageShape(layout);
        }

        [[nodiscard]] InferredStructMethodRole inferStructMethodRole(const ClassLayout &layout,
                                                                     const ast::MemberFunctionDecl &method)
        {
            const auto storageField = detectIndexedStorageField(layout);
            const auto sizeField = detectIndexedSizeField(layout);
            const auto capacityField = detectIndexedCapacityField(layout);
            const auto className = layout.type != nullptr ? layout.type->getName().str() : std::string{};

            if (method.isStatic)
            {
                if (method.returnType.kind == core::BuiltinTypeKind::Class && canonicalClassFamilyName(method.returnType.name) == canonicalClassFamilyName(className))
                    return InferredStructMethodRole::ValueBuilder;
                return InferredStructMethodRole::None;
            }

            if (!storageField.empty())
            {
                const auto storageTypeIt = layout.fieldTypes.find(storageField);
                if (storageTypeIt != layout.fieldTypes.end())
                {
                    if (method.parameters.empty() && (method.returnType.isPointer() || method.returnType.isArray()) &&
                        methodReturnsFieldDirectly(method, layout, storageField))
                        return InferredStructMethodRole::StorageAccessor;

                    if (method.parameters.size() == 1 && methodReturnsIndexedField(method, layout, storageField, method.parameters.front().name))
                        return InferredStructMethodRole::IndexedGetter;

                    if (method.parameters.size() == 1 && (method.returnType.isVoid() || method.returnsSelf) && !sizeField.empty() &&
                        methodTouchesField(method, layout, storageField) && methodAdjustsFieldByOne(method, layout, sizeField))
                        return InferredStructMethodRole::AppendOne;
                }
            }

            if (!sizeField.empty())
            {
                if (method.parameters.empty() && method.returnType.isNumeric() && methodReturnsFieldDirectly(method, layout, sizeField))
                    return InferredStructMethodRole::SizeAccessor;
                if (method.parameters.empty() && method.returnType.isBool() && methodComparesFieldWithZero(method, layout, sizeField))
                    return InferredStructMethodRole::EmptyCheck;
                if (method.parameters.empty() && method.returnType.isVoid() && methodWritesZeroToField(method, sizeField))
                {
                    if (!storageField.empty() && methodTouchesField(method, layout, storageField))
                        return InferredStructMethodRole::ClearLike;
                }
            }

            if (!capacityField.empty() && method.parameters.empty() && method.returnType.isNumeric() &&
                methodReturnsFieldDirectly(method, layout, capacityField))
                return InferredStructMethodRole::CapacityAccessor;

            if (!storageField.empty() && !capacityField.empty() && method.parameters.size() == 1 && method.parameters.front().type.isNumeric() &&
                method.returnType.isVoid() && methodAssignsFieldFromParameter(method, capacityField, method.parameters.front().name) &&
                methodTouchesField(method, layout, storageField))
                return InferredStructMethodRole::ReserveLike;

            if (method.parameters.empty() && method.returnType.isVoid() && !storageField.empty() && methodWritesNullToField(method, storageField))
                return InferredStructMethodRole::DestroyLike;

            return InferredStructMethodRole::None;
        }

        [[nodiscard]] const ast::MemberFunctionDecl *detectReserveLikeMethod(const ClassLayout &layout)
        {
            const ast::MemberFunctionDecl *best = nullptr;
            int bestScore = 0;
            for (const auto &[_, method] : layout.methods)
            {
                if (method == nullptr)
                    continue;
                if (inferStructMethodRole(layout, *method) != InferredStructMethodRole::ReserveLike)
                    continue;
                int score = 0;
                if (!method->isExtern)
                    score += 2;
                if (!method->isStatic)
                    score += 2;
                if (method->returnType.isVoid())
                    score += 1;
                if (score > bestScore)
                {
                    best = method;
                    bestScore = score;
                }
            }
            return best;
        }

        [[nodiscard]] InferredStructMethodRole inferStructMethodRoleFromCallSite(const ClassLayout &layout,
                                                                                 const ast::MethodCallExpr &method)
        {
            if (!method.resolvedOverloadKey.empty())
            {
                if (const auto it = layout.methodsByOverloadKey.find(method.resolvedOverloadKey);
                    it != layout.methodsByOverloadKey.end() && it->second != nullptr)
                    return inferStructMethodRole(layout, *it->second);
            }

            if (const auto it = layout.methods.find(method.method); it != layout.methods.end() && it->second != nullptr)
                return inferStructMethodRole(layout, *it->second);

            if (const auto qualifier = method.method.rfind("::"); qualifier != std::string::npos)
            {
                const auto shortName = method.method.substr(qualifier + 2);
                if (const auto it = layout.methods.find(shortName); it != layout.methods.end() && it->second != nullptr)
                    return inferStructMethodRole(layout, *it->second);
            }

            const auto storageField = detectIndexedStorageField(layout);
            const auto sizeField = detectIndexedSizeField(layout);
            const auto capacityField = detectIndexedCapacityField(layout);
            if (storageField.empty())
                return InferredStructMethodRole::None;

            const auto storageTypeIt = layout.fieldTypes.find(storageField);
            const core::TypeRef storageType = storageTypeIt != layout.fieldTypes.end() ? storageTypeIt->second : core::TypeRef{};
            core::TypeRef elementType;
            if (storageType.isPointer())
                elementType = storageType.pointeeType();
            else if (storageType.isArray())
                elementType = storageType.arrayElementType();

            if (method.arguments.empty())
            {
                if (method.inferredType.isPointer() || method.inferredType.isArray())
                    return InferredStructMethodRole::StorageAccessor;
                if (method.inferredType.isBool() && !sizeField.empty())
                    return InferredStructMethodRole::EmptyCheck;
                if (method.inferredType.isNumeric() && capacityField.empty() && !sizeField.empty())
                    return InferredStructMethodRole::SizeAccessor;
                return InferredStructMethodRole::None;
            }

            if (method.arguments.size() == 1)
            {
                const auto argumentType = method.arguments.front() != nullptr ? method.arguments.front()->inferredType : core::TypeRef{};
                const bool elementMatch =
                    elementType.kind != core::BuiltinTypeKind::Unknown &&
                    (argumentType == elementType || core::isImplicitlyConvertible(argumentType, elementType));
                const bool indexLikeArgument = argumentType.isInt() || argumentType.isUInt();
                const bool getterLikeReturn =
                    elementType.kind != core::BuiltinTypeKind::Unknown &&
                    !method.inferredType.isVoid() &&
                    !method.returnsSelf &&
                    (method.inferredType == elementType || core::isImplicitlyConvertible(elementType, method.inferredType));

                if (indexLikeArgument && getterLikeReturn)
                    return InferredStructMethodRole::IndexedGetter;

                if (!capacityField.empty() && argumentType.isNumeric())
                    return InferredStructMethodRole::ReserveLike;
                if ((storageType.isPointer() || storageType.isArray()) && elementMatch)
                    return InferredStructMethodRole::AppendOne;
            }

            return InferredStructMethodRole::None;
        }

        [[nodiscard]] bool isTextLikeType(const ClassLayout *layout, const core::TypeRef &type)
        {
            return isBuiltinTextScalar(type) || (type.kind == core::BuiltinTypeKind::Class && layout != nullptr && isTextLikeClassLayout(*layout));
        }

        [[nodiscard]] bool isConstructorInitNamed(const ast::VariableDeclStmt &decl, const std::string &initializerName)
        {
            const auto *ctor = dynamic_cast<const ast::ConstructorCallExpr *>(decl.initializer.get());
            return ctor != nullptr && ctor->initializerMethod == initializerName;
        }

        [[nodiscard]] std::string escapeString(const std::string &value)
        {
            std::string out;
            out.reserve(value.size());
            for (std::size_t i = 0; i < value.size(); ++i)
            {
                if (value[i] == '\\' && i + 1 < value.size())
                {
                    const char next = value[i + 1];
                    switch (next)
                    {
                    case 'n':
                        out.push_back('\n');
                        ++i;
                        continue;
                    case 't':
                        out.push_back('\t');
                        ++i;
                        continue;
                    case 'r':
                        out.push_back('\r');
                        ++i;
                        continue;
                    case 'a':
                        out.push_back('\a');
                        ++i;
                        continue;
                    case 'b':
                        out.push_back('\b');
                        ++i;
                        continue;
                    case 'f':
                        out.push_back('\f');
                        ++i;
                        continue;
                    case 'v':
                        out.push_back('\v');
                        ++i;
                        continue;
                    case '0':
                        out.push_back('\0');
                        ++i;
                        continue;
                    case '\'':
                        out.push_back('\'');
                        ++i;
                        continue;
                    case '?':
                        out.push_back('?');
                        ++i;
                        continue;
                    case '"':
                        out.push_back('"');
                        ++i;
                        continue;
                    case '\\':
                        out.push_back('\\');
                        ++i;
                        continue;
                    default:
                        break;
                    }
                }
                out.push_back(value[i]);
            }
            return out;
        }

        /**
         * Re-shapes incoming C ABI arguments into the exact Rail builtin widths expected by `main`.
         *
         * This helper is intentionally explicit so narrow builtins such as `short` and `byte`
         * are truncated or extended once, right at the ABI boundary, instead of bouncing through
         * wider integer types later in lowering.
         */
        [[nodiscard]] llvm::Value *castMainAbiArgument(llvm::IRBuilder<> &builder, llvm::LLVMContext &context,
                                                       llvm::Value *value, const core::TypeRef &type)
        {
            switch (type.kind)
            {
            case core::BuiltinTypeKind::Int:
                return value->getType()->isIntegerTy() ? builder.CreateSExtOrTrunc(value, llvm::Type::getInt32Ty(context), "main.arg.i32") : value;
            case core::BuiltinTypeKind::Short:
                return value->getType()->isIntegerTy() ? builder.CreateSExtOrTrunc(value, llvm::Type::getInt16Ty(context), "main.arg.i16") : value;
            case core::BuiltinTypeKind::Long:
                return value->getType()->isIntegerTy() ? builder.CreateSExtOrTrunc(value, llvm::Type::getInt64Ty(context), "main.arg.i64") : value;
            case core::BuiltinTypeKind::UInt:
                if (value->getType()->isPointerTy())
                    return builder.CreatePtrToInt(value, llvm::Type::getInt64Ty(context), "main.argv.cast");
                if (value->getType()->isIntegerTy())
                    return emitCheckedZeroExtendOrTrunc(builder, context, value, llvm::Type::getInt64Ty(context), "main.arg.u64");
                return value;
            case core::BuiltinTypeKind::Double:
                if (value->getType()->isDoubleTy())
                    return value;
                if (value->getType()->isFloatTy())
                    return builder.CreateFPExt(value, llvm::Type::getDoubleTy(context), "main.arg.f64");
                if (value->getType()->isIntegerTy())
                    return builder.CreateSIToFP(value, llvm::Type::getDoubleTy(context), "main.arg.f64");
                return value;
            case core::BuiltinTypeKind::Float:
                if (value->getType()->isFloatTy())
                    return value;
                if (value->getType()->isDoubleTy())
                    return builder.CreateFPTrunc(value, llvm::Type::getFloatTy(context), "main.arg.f32");
                if (value->getType()->isIntegerTy())
                    return builder.CreateSIToFP(value, llvm::Type::getFloatTy(context), "main.arg.f32");
                return value;
            case core::BuiltinTypeKind::Char:
                return value->getType()->isIntegerTy() ? builder.CreateTruncOrBitCast(value, llvm::Type::getInt8Ty(context), "main.arg.i8") : value;
            case core::BuiltinTypeKind::Byte:
                return value->getType()->isIntegerTy() ? builder.CreateSExtOrTrunc(value, llvm::Type::getInt8Ty(context), "main.arg.byte") : value;
            case core::BuiltinTypeKind::Bool:
                if (value->getType()->isIntegerTy(1))
                    return value;
                if (value->getType()->isIntegerTy())
                    return builder.CreateICmpNE(value, llvm::ConstantInt::get(value->getType(), 0), "main.arg.bool");
                return value;
            case core::BuiltinTypeKind::String:
                if (value->getType()->isPointerTy())
                    return builder.CreatePointerCast(value, llvm::PointerType::get(context, 0), "main.arg.str");
                return value;
            default:
                return value;
            }
        }

        [[nodiscard]] std::uint64_t variadicTagForType(const core::TypeRef &type)
        {
            if (type.isPointer())
                return 6;
            switch (type.kind)
            {
            case core::BuiltinTypeKind::String:
                return 1;
            case core::BuiltinTypeKind::Int:
                return 2;
            case core::BuiltinTypeKind::Short:
                return 2;
            case core::BuiltinTypeKind::Long:
                return 2;
            case core::BuiltinTypeKind::Double:
                return 3;
            case core::BuiltinTypeKind::Float:
                return 8;
            case core::BuiltinTypeKind::Bool:
                return 4;
            case core::BuiltinTypeKind::UInt:
                return 5;
            case core::BuiltinTypeKind::Char:
                return 7;
            case core::BuiltinTypeKind::Byte:
                return 2;
            default:
                return 0;
            }
        }

        constexpr std::uint64_t VariadicRefFlag = (1ull << 63);
        [[nodiscard]] std::uint64_t variadicBaseTag(std::uint64_t tag)
        {
            return tag & ~VariadicRefFlag;
        }

        [[nodiscard]] std::string shortClassName(const std::string &name)
        {
            const auto pos = name.rfind("::");
            if (pos == std::string::npos)
                return name;
            return name.substr(pos + 2);
        }

        [[nodiscard]] std::string nativeExternCSymbolName(const std::string &name)
        {
            const auto pos = name.rfind("::");
            if (pos == std::string::npos)
                return name;
            return name.substr(pos + 2);
        }

        [[nodiscard]] std::string mangleMethodName(const std::string &className, const std::string &methodName)
        {
            return className + "." + methodName;
        }

        [[nodiscard]] std::string mangleMethodName(const std::string &className,
                                                   const std::string &methodName,
                                                   const std::vector<ast::Parameter> &parameters)
        {
            if (parameters.empty())
                return mangleMethodName(className, methodName);

            std::string signature = methodName;
            signature += "(";
            for (std::size_t i = 0; i < parameters.size(); ++i)
            {
                if (i != 0)
                    signature += ",";
                if (parameters[i].isVariadic)
                    signature += "...";
                else
                    signature += core::toString(parameters[i].type);
            }
            signature += ")";

            std::string sanitized;
            sanitized.reserve(signature.size());
            for (const char c : signature)
            {
                if (std::isalnum(static_cast<unsigned char>(c)) || c == '_')
                    sanitized.push_back(c);
                else
                    sanitized.push_back('_');
            }
            return className + "." + sanitized;
        }

        [[nodiscard]] std::string sanitizeRailAbiFragment(const std::string &value)
        {
            std::string out;
            out.reserve(value.size());
            for (const char c : value)
            {
                if (std::isalnum(static_cast<unsigned char>(c)) || c == '_')
                    out.push_back(c);
                else
                    out.push_back('_');
            }
            return out;
        }

        [[nodiscard]] std::string encodeRailAbiType(const core::TypeRef &type)
        {
            std::string out;
            switch (type.kind)
            {
            case core::BuiltinTypeKind::Void:
                out = "v";
                break;
            case core::BuiltinTypeKind::Bool:
                out = "b";
                break;
            case core::BuiltinTypeKind::Int:
                out = "i";
                break;
            case core::BuiltinTypeKind::Short:
                out = "h";
                break;
            case core::BuiltinTypeKind::Long:
                out = "l";
                break;
            case core::BuiltinTypeKind::UInt:
                out = "u";
                break;
            case core::BuiltinTypeKind::Double:
                out = "d";
                break;
            case core::BuiltinTypeKind::Float:
                out = "f";
                break;
            case core::BuiltinTypeKind::Char:
                out = "c";
                break;
            case core::BuiltinTypeKind::Byte:
                out = "y";
                break;
            case core::BuiltinTypeKind::String:
                out = "s";
                break;
            case core::BuiltinTypeKind::Class:
                out = "C" + std::to_string(type.name.size()) + "_" + sanitizeRailAbiFragment(type.name);
                break;
            case core::BuiltinTypeKind::TypeQuery:
                out = "t";
                break;
            case core::BuiltinTypeKind::Array:
            {
                core::TypeRef elem = type.arrayElementType();
                out = "A_" + encodeRailAbiType(elem) + "_" + (type.hasArraySize ? std::to_string(type.arraySize) : std::string("dyn"));
                break;
            }
            case core::BuiltinTypeKind::Map:
            {
                out = "M_" + encodeRailAbiType(type.mapKeyType()) + "_" + encodeRailAbiType(type.mapValueType());
                break;
            }
            case core::BuiltinTypeKind::Unknown:
                out = "x";
                break;
            }
            if (type.pointerDepth > 0)
                out = "P" + std::to_string(type.pointerDepth) + "_" + out;
            return out;
        }

        [[nodiscard]] std::string railAbiModuleName(const core::SourceLocation &location)
        {
            if (!location.file.empty())
            {
                const auto stem = std::filesystem::path(location.file).stem().string();
                if (!stem.empty())
                    return sanitizeRailAbiFragment(stem);
            }
            return "module";
        }

        [[nodiscard]] std::string mangleRailAbiFunctionName(const core::SourceLocation &location, const std::string &name, const std::vector<rail::ast::Parameter> &parameters, const core::TypeRef &returnType)
        {
            std::string out = "__rail_fn__" + railAbiModuleName(location) + "__" + sanitizeRailAbiFragment(name) + "__";
            if (parameters.empty())
                out += "0__";
            for (const auto &param : parameters)
            {
                if (param.isVariadic)
                    out += "var__";
                else
                    out += encodeRailAbiType(param.type) + "__";
            }
            out += "ret__" + encodeRailAbiType(returnType);
            return out;
        }

        [[nodiscard]] std::string mangleRailAbiGlobalName(const core::SourceLocation &location, const std::string &name, const core::TypeRef &type)
        {
            return "__rail_var__" + railAbiModuleName(location) + "__" + sanitizeRailAbiFragment(name) + "__" + encodeRailAbiType(type);
        }

        [[nodiscard]] inline std::string codegenFunctionKey(const std::string &name, const std::vector<rail::ast::Parameter> &parameters)
        {
            std::string out = name;
            out += "(";
            for (std::size_t i = 0; i < parameters.size(); ++i)
            {
                if (i != 0)
                    out += ",";
                if (parameters[i].isVariadic)
                    out += "...";
                else
                    out += core::toString(parameters[i].type);
            }
            out += ")";
            return out;
        }

        [[nodiscard]] std::string railAbiFunctionUnqualifiedKey(const std::string &name, const std::vector<rail::ast::Parameter> &parameters, const core::TypeRef &returnType)
        {
            std::string out = sanitizeRailAbiFragment(name) + "__";
            if (parameters.empty())
                out += "0__";
            for (const auto &param : parameters)
            {
                if (param.isVariadic)
                    out += "var__";
                else
                    out += encodeRailAbiType(param.type) + "__";
            }
            out += "ret__" + encodeRailAbiType(returnType);
            return out;
        }

        [[nodiscard]] std::string railAbiFunctionLogicalKey(const core::SourceLocation &location, const std::string &name, const std::vector<rail::ast::Parameter> &parameters, const core::TypeRef &returnType)
        {
            return railAbiModuleName(location) + "::__" + railAbiFunctionUnqualifiedKey(name, parameters, returnType);
        }

        [[nodiscard]] std::string railAbiGlobalUnqualifiedKey(const std::string &name, const core::TypeRef &type)
        {
            return sanitizeRailAbiFragment(name) + "__" + encodeRailAbiType(type);
        }

        [[nodiscard]] std::string railAbiGlobalLogicalKey(const core::SourceLocation &location, const std::string &name, const core::TypeRef &type)
        {
            return railAbiModuleName(location) + "::__" + railAbiGlobalUnqualifiedKey(name, type);
        }

        [[nodiscard]] std::optional<std::string> railAbiFunctionUnqualifiedKeyFromSymbol(const std::string &symbol)
        {
            constexpr std::string_view prefix = "__rail_fn__";
            if (!symbol.starts_with(prefix))
                return std::nullopt;
            const auto rest = symbol.substr(prefix.size());
            const auto moduleSep = rest.find("__");
            if (moduleSep == std::string::npos || moduleSep + 2 >= rest.size())
                return std::nullopt;
            return rest.substr(moduleSep + 2);
        }

        [[nodiscard]] std::optional<std::string> railAbiGlobalUnqualifiedKeyFromSymbol(const std::string &symbol)
        {
            constexpr std::string_view prefix = "__rail_var__";
            if (!symbol.starts_with(prefix))
                return std::nullopt;
            const auto rest = symbol.substr(prefix.size());
            const auto moduleSep = rest.find("__");
            if (moduleSep == std::string::npos || moduleSep + 2 >= rest.size())
                return std::nullopt;
            return rest.substr(moduleSep + 2);
        }

        [[nodiscard]] bool isSharedLibraryExtension(const std::filesystem::path &path)
        {
#if defined(_WIN32)
            return path.extension() == ".dll";
#elif defined(__APPLE__)
            const auto ext = path.extension().string();
            return ext == ".dylib" || ext == ".so";
#else
            return path.extension() == ".so";
#endif
        }

        [[nodiscard]] bool isStaticLinkInputExtension(const std::filesystem::path &path)
        {
            const auto ext = path.extension().string();
            return ext == ".o" || ext == ".a" || ext == ".obj" || ext == ".lib";
        }

        [[nodiscard]] bool isStaticArchiveLinkInputExtension(const std::filesystem::path &path)
        {
            const auto ext = path.extension().string();
            return ext == ".a" || ext == ".lib";
        }

        [[nodiscard]] std::string quoteShell(const std::string &value)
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

        [[nodiscard]] std::string normalizePathString(const std::string &value)
        {
            if (value.empty())
                return {};
            std::error_code ec;
            const auto normalized = std::filesystem::weakly_canonical(std::filesystem::path(value), ec);
            if (ec)
                return std::filesystem::absolute(std::filesystem::path(value), ec).string();
            return normalized.string();
        }

        struct StaticLinkInputInfo
        {
            std::filesystem::path path;
            std::unordered_set<std::string> definedSymbols;
            std::unordered_set<std::string> undefinedSymbols;
            std::vector<std::string> neededLibraries;
        };

        struct RailSupportLinkPlan
        {
            std::vector<std::filesystem::path> linkInputs;
            bool usesSharedRailLibs{false};
        };

        [[nodiscard]] std::string normalizeSharedLibraryLookupKey(const std::string &value)
        {
            if (value.empty())
                return {};
            return std::filesystem::path(value).filename().string();
        }

        [[nodiscard]] std::string canonicalRailSharedLibraryName(const std::string &value)
        {
            if (value.empty())
                return {};
            std::string name = std::filesystem::path(value).filename().string();
            if (name.rfind("lib", 0) != 0)
                name = "lib" + name;
            if (!isSharedLibraryExtension(std::filesystem::path(name)))
                name += ".so";
            return name;
        }

        [[nodiscard]] std::vector<std::string> scanDynamicNeededLibraries(const std::filesystem::path &path)
        {
            std::vector<std::string> needed;
            if (!isSharedLibraryExtension(path))
                return needed;

            const std::string command = "readelf -d " + quoteShell(path.string()) + " 2>/dev/null";
            std::FILE *pipe = popen(command.c_str(), "r");
            if (pipe == nullptr)
                return needed;

            char buffer[4096];
            while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr)
            {
                const std::string line(buffer);
                const auto marker = line.find("Shared library: [");
                if (marker == std::string::npos)
                    continue;
                const auto startPos = marker + std::string("Shared library: [").size();
                const auto endPos = line.find(']', startPos);
                if (endPos == std::string::npos || endPos <= startPos)
                    continue;
                const auto name = normalizeSharedLibraryLookupKey(line.substr(startPos, endPos - startPos));
                if (!name.empty())
                    needed.push_back(name);
            }

            pclose(pipe);
            std::sort(needed.begin(), needed.end());
            needed.erase(std::unique(needed.begin(), needed.end()), needed.end());
            return needed;
        }

        [[nodiscard]] StaticLinkInputInfo scanStaticLinkInput(const std::filesystem::path &path)
        {
            StaticLinkInputInfo info;
            info.path = path;
            info.neededLibraries = scanDynamicNeededLibraries(path);

            const bool shared = isSharedLibraryExtension(path);
            const std::string command = shared
                                            ? "(nm -D " + quoteShell(path.string()) + " 2>/dev/null; nm " + quoteShell(path.string()) + " 2>/dev/null)"
                                            : "nm " + quoteShell(path.string()) + " 2>/dev/null";
            std::FILE *pipe = popen(command.c_str(), "r");
            if (pipe == nullptr)
                return info;

            char buffer[4096];
            while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr)
            {
                std::string line(buffer);
                std::istringstream stream(line);
                std::vector<std::string> tokens;
                std::string token;
                while (stream >> token)
                    tokens.push_back(token);
                if (tokens.size() < 2)
                    continue;

                std::string typeToken;
                std::string symbolToken;
                if (tokens.size() >= 3)
                {
                    typeToken = tokens[tokens.size() - 2];
                    symbolToken = tokens.back();
                }
                else
                {
                    typeToken = tokens.front();
                    symbolToken = tokens.back();
                }

                if (typeToken.size() != 1)
                    continue;

                const char type = typeToken[0];
                if (type == 'U')
                {
                    info.undefinedSymbols.insert(symbolToken);
                    continue;
                }
                if (!std::isalpha(static_cast<unsigned char>(type)) && type != '?')
                    continue;
                info.definedSymbols.insert(symbolToken);
            }

            pclose(pipe);
            return info;
        }

        [[nodiscard]] std::filesystem::path railSharedSearchDir()
        {
            const char *home = std::getenv("HOME");
            if (home == nullptr || *home == '\0')
                return {};
            return std::filesystem::path(home) / ".rail" / "shared";
        }

        [[nodiscard]] std::filesystem::path equivalentRailSharedLibrary(const std::filesystem::path &staticPath)
        {
            const auto libDir = railSharedSearchDir();
            if (libDir.empty())
                return {};

            const auto sharedPath = libDir / (staticPath.stem().string() + ".so");
            std::error_code ec;
            if (std::filesystem::exists(sharedPath, ec) && std::filesystem::is_regular_file(sharedPath, ec))
                return std::filesystem::absolute(sharedPath);
            return {};
        }

        [[nodiscard]] std::filesystem::path railSmartLinkTempDir()
        {
            std::error_code ec;
            auto dir = std::filesystem::temp_directory_path(ec);
            if (ec || dir.empty())
                dir = "/tmp";
            dir /= "rail-smartlink";
            std::filesystem::create_directories(dir, ec);
            return dir;
        }

        [[nodiscard]] std::string hashSmartLinkSignature(const std::filesystem::path &path,
                                                         const std::unordered_set<std::string> &keepGlobalSymbols,
                                                         const std::unordered_set<std::string> &localizeSymbols)
        {
            std::vector<std::string> orderedKeep(keepGlobalSymbols.begin(), keepGlobalSymbols.end());
            std::vector<std::string> orderedLocalize(localizeSymbols.begin(), localizeSymbols.end());
            std::sort(orderedKeep.begin(), orderedKeep.end());
            std::sort(orderedLocalize.begin(), orderedLocalize.end());

            std::string signature = path.string();
            signature += "|K|";
            for (const auto &symbol : orderedKeep)
            {
                signature += symbol;
                signature.push_back('|');
            }
            signature += "|L|";
            for (const auto &symbol : orderedLocalize)
            {
                signature += symbol;
                signature.push_back('|');
            }

            std::ostringstream out;
            out << std::hex << std::hash<std::string>{}(signature);
            return out.str();
        }

        [[nodiscard]] std::filesystem::path createFilteredStaticLinkInput(const StaticLinkInputInfo &staticInfo,
                                                                          const std::unordered_set<std::string> &keepGlobalSymbols,
                                                                          const std::unordered_set<std::string> &localizeSymbols)
        {
            if (keepGlobalSymbols.empty())
                return {};

            const auto ext = staticInfo.path.extension().string();
            if (ext != ".o" && ext != ".obj")
                return staticInfo.path;

            const auto tempDir = railSmartLinkTempDir();
            const auto hash = hashSmartLinkSignature(staticInfo.path, keepGlobalSymbols, localizeSymbols);
            const auto filteredPath = tempDir / (staticInfo.path.stem().string() + "__smart_" + hash + ext);
            const auto keepFile = tempDir / (staticInfo.path.stem().string() + "__smart_" + hash + ".keep");
            const auto localizeFile = tempDir / (staticInfo.path.stem().string() + "__smart_" + hash + ".localize");

            std::error_code ec;
            if (std::filesystem::exists(filteredPath, ec) && std::filesystem::is_regular_file(filteredPath, ec))
                return filteredPath;

            std::vector<std::string> orderedKeep(keepGlobalSymbols.begin(), keepGlobalSymbols.end());
            std::sort(orderedKeep.begin(), orderedKeep.end());
            {
                std::ofstream keepOut(keepFile);
                if (!keepOut)
                    return staticInfo.path;
                for (const auto &symbol : orderedKeep)
                    keepOut << symbol << '\n';
            }

            const std::string retainCommand =
                std::string("ld -r --retain-symbols-file=") + quoteShell(keepFile.string()) +
                " -o " + quoteShell(filteredPath.string()) +
                " " + quoteShell(staticInfo.path.string());
            if (std::system(retainCommand.c_str()) != 0)
                return staticInfo.path;

            std::unordered_set<std::string> localizeCandidates;
            for (const auto &symbol : localizeSymbols)
            {
                if (staticInfo.definedSymbols.contains(symbol))
                    localizeCandidates.insert(symbol);
            }

            if (!localizeCandidates.empty())
            {
                std::vector<std::string> orderedLocalize(localizeCandidates.begin(), localizeCandidates.end());
                std::sort(orderedLocalize.begin(), orderedLocalize.end());
                {
                    std::ofstream localizeOut(localizeFile);
                    if (!localizeOut)
                        return filteredPath;
                    for (const auto &symbol : orderedLocalize)
                        localizeOut << symbol << '\n';
                }

                const std::string localizeCommand =
                    std::string("objcopy --localize-symbols=") + quoteShell(localizeFile.string()) +
                    " " + quoteShell(filteredPath.string());
                if (std::system(localizeCommand.c_str()) != 0)
                    return filteredPath;
            }

            return filteredPath;
        }

        [[nodiscard]] RailSupportLinkPlan discoverRailSupportLinkPlan(const std::unordered_set<std::string> &requiredSymbols, const std::vector<std::string> &forcedSharedRailLibraries)
        {
            RailSupportLinkPlan plan;
            if (requiredSymbols.empty() && forcedSharedRailLibraries.empty())
                return plan;

            const char *home = std::getenv("HOME");
            if (home == nullptr || *home == '\0')
                return plan;

            const auto staticDir = std::filesystem::path(home) / ".rail" / "static";
            std::error_code ec;
            if (!std::filesystem::exists(staticDir, ec) || !std::filesystem::is_directory(staticDir, ec))
                return plan;

            std::vector<StaticLinkInputInfo> staticCandidates;
            for (const auto &entry : std::filesystem::directory_iterator(staticDir, ec))
            {
                if (ec)
                    break;
                if (!entry.is_regular_file())
                    continue;
                if (!isStaticLinkInputExtension(entry.path()))
                    continue;
                staticCandidates.push_back(scanStaticLinkInput(std::filesystem::absolute(entry.path())));
            }

            std::sort(staticCandidates.begin(), staticCandidates.end(), [](const StaticLinkInputInfo &lhs, const StaticLinkInputInfo &rhs)
                      { return lhs.path < rhs.path; });

            std::unordered_map<std::string, StaticLinkInputInfo> sharedCatalog;
            const auto sharedDir = railSharedSearchDir();
            if (!sharedDir.empty())
            {
                for (const auto &entry : std::filesystem::directory_iterator(sharedDir, ec))
                {
                    if (ec)
                        break;
                    if (!entry.is_regular_file())
                        continue;
                    if (!isSharedLibraryExtension(entry.path()))
                        continue;

                    auto info = scanStaticLinkInput(std::filesystem::absolute(entry.path()));
                    const auto key = normalizeSharedLibraryLookupKey(info.path.filename().string());
                    if (!key.empty())
                        sharedCatalog.insert_or_assign(key, std::move(info));
                }
            }

            std::unordered_set<std::string> unresolved = requiredSymbols;
            std::unordered_set<std::string> provided;
            std::unordered_set<std::string> addedInputs;
            std::unordered_set<std::string> selectedStaticInputs;
            std::unordered_set<std::string> selectedSharedInputs;
            std::vector<std::string> pendingSharedDependencies;

            const auto addInput = [&](const std::filesystem::path &path)
            {
                std::error_code localEc;
                const auto normalized = std::filesystem::weakly_canonical(path, localEc).string();
                const auto key = localEc ? path.lexically_normal().string() : normalized;
                if (key.empty() || addedInputs.contains(key))
                    return false;
                addedInputs.insert(key);
                plan.linkInputs.push_back(path);
                return true;
            };

            const auto selectShared = [&](const StaticLinkInputInfo &sharedInfo)
            {
                const auto key = normalizeSharedLibraryLookupKey(sharedInfo.path.filename().string());
                if (key.empty() || selectedSharedInputs.contains(key))
                    return false;
                selectedSharedInputs.insert(key);
                const bool added = addInput(sharedInfo.path);
                plan.usesSharedRailLibs = true;
                pendingSharedDependencies.push_back(key);
                for (const auto &symbol : sharedInfo.definedSymbols)
                {
                    provided.insert(symbol);
                    unresolved.erase(symbol);
                }
                return added;
            };

            const auto selectFullStatic = [&](const StaticLinkInputInfo &staticInfo)
            {
                const auto key = normalizePathString(staticInfo.path.string());
                if (key.empty() || selectedStaticInputs.contains(key))
                    return false;
                selectedStaticInputs.insert(key);
                const bool added = addInput(staticInfo.path);
                for (const auto &symbol : staticInfo.definedSymbols)
                {
                    provided.insert(symbol);
                    unresolved.erase(symbol);
                }
                for (const auto &symbol : staticInfo.undefinedSymbols)
                {
                    if (!provided.contains(symbol))
                        unresolved.insert(symbol);
                }
                return added;
            };

            const auto selectPartialStatic = [&](const StaticLinkInputInfo &staticInfo, const StaticLinkInputInfo &sharedInfo)
            {
                const auto key = normalizePathString(staticInfo.path.string());
                if (key.empty() || selectedStaticInputs.contains(key))
                    return false;

                std::unordered_set<std::string> staticOnlySymbols;
                std::unordered_set<std::string> sharedCoveredSymbols;
                for (const auto &symbol : staticInfo.definedSymbols)
                {
                    if (sharedInfo.definedSymbols.contains(symbol))
                    {
                        sharedCoveredSymbols.insert(symbol);
                        continue;
                    }
                    staticOnlySymbols.insert(symbol);
                }

                if (staticOnlySymbols.empty())
                    return false;

                const auto filteredPath = createFilteredStaticLinkInput(staticInfo, staticOnlySymbols, sharedCoveredSymbols);
                selectedStaticInputs.insert(key);

                const bool usedOriginalInput = filteredPath.empty() || filteredPath == staticInfo.path;
                const bool added = addInput(usedOriginalInput ? staticInfo.path : filteredPath);

                if (usedOriginalInput)
                {
                    for (const auto &symbol : staticInfo.definedSymbols)
                    {
                        provided.insert(symbol);
                        unresolved.erase(symbol);
                    }
                }
                else
                {
                    for (const auto &symbol : staticOnlySymbols)
                    {
                        provided.insert(symbol);
                        unresolved.erase(symbol);
                    }
                }

                for (const auto &symbol : staticInfo.undefinedSymbols)
                {
                    if (!provided.contains(symbol))
                        unresolved.insert(symbol);
                }
                return added;
            };

            const auto resolveSharedDependencies = [&]()
            {
                bool changed = false;
                while (!pendingSharedDependencies.empty())
                {
                    const auto key = pendingSharedDependencies.back();
                    pendingSharedDependencies.pop_back();

                    const auto sharedIt = sharedCatalog.find(key);
                    if (sharedIt == sharedCatalog.end())
                        continue;
                    const auto &sharedInfo = sharedIt->second;

                    for (const auto &neededLibrary : sharedInfo.neededLibraries)
                    {
                        const auto depKey = normalizeSharedLibraryLookupKey(neededLibrary);
                        const auto depIt = sharedCatalog.find(depKey);
                        if (depIt == sharedCatalog.end())
                            continue;
                        changed = selectShared(depIt->second) || changed;
                    }

                    for (const auto &undefinedSymbol : sharedInfo.undefinedSymbols)
                    {
                        if (provided.contains(undefinedSymbol))
                            continue;
                        for (const auto &[depKey, depInfo] : sharedCatalog)
                        {
                            if (depKey == key)
                                continue;
                            if (!depInfo.definedSymbols.contains(undefinedSymbol))
                                continue;
                            changed = selectShared(depInfo) || changed;
                            break;
                        }
                    }
                }
                return changed;
            };

            std::unordered_set<std::string> forcedSharedLookup;
            forcedSharedLookup.reserve(forcedSharedRailLibraries.size());
            for (const auto &library : forcedSharedRailLibraries)
            {
                const auto canonicalName = canonicalRailSharedLibraryName(library);
                if (canonicalName.empty())
                    continue;
                const auto forcedIt = sharedCatalog.find(canonicalName);
                if (forcedIt == sharedCatalog.end())
                    core::throwDiagnostic(core::SourceLocation{}, "forced shared Rail library not found: " + canonicalName);
                forcedSharedLookup.insert(canonicalName);
                selectShared(forcedIt->second);
            }
            resolveSharedDependencies();

            bool changed = true;
            while (changed)
            {
                changed = false;

                for (const auto &candidate : staticCandidates)
                {
                    bool candidateNeeded = false;
                    for (const auto &symbol : candidate.definedSymbols)
                    {
                        if (unresolved.contains(symbol))
                        {
                            candidateNeeded = true;
                            break;
                        }
                    }
                    if (!candidateNeeded)
                        continue;

                    const auto sharedPath = equivalentRailSharedLibrary(candidate.path);
                    const auto sharedKey = normalizeSharedLibraryLookupKey(sharedPath.filename().string());
                    const auto sharedIt = sharedCatalog.find(sharedKey);
                    if (!sharedKey.empty() && sharedIt != sharedCatalog.end() && forcedSharedLookup.contains(sharedKey))
                    {
                        changed = selectShared(sharedIt->second) || changed;
                        changed = resolveSharedDependencies() || changed;

                        bool needsStaticFallback = false;
                        for (const auto &symbol : candidate.definedSymbols)
                        {
                            if (sharedIt->second.definedSymbols.contains(symbol))
                                continue;
                            if (!unresolved.contains(symbol))
                                continue;
                            needsStaticFallback = true;
                            break;
                        }

                        if (needsStaticFallback)
                            changed = selectPartialStatic(candidate, sharedIt->second) || changed;
                        continue;
                    }

                    changed = selectFullStatic(candidate) || changed;
                }

                changed = resolveSharedDependencies() || changed;
            }

            return plan;
        }

        [[nodiscard]] std::vector<std::filesystem::path> discoverRailRuntimeLibraries()
        {
            std::vector<std::filesystem::path> libraries;
            const char *home = std::getenv("HOME");
            if (home == nullptr || *home == '\0')
                return libraries;

            const auto libDir = std::filesystem::path(home) / ".rail" / "lib";
            std::error_code ec;
            if (!std::filesystem::exists(libDir, ec) || !std::filesystem::is_directory(libDir, ec))
                return libraries;

            for (const auto &entry : std::filesystem::directory_iterator(libDir, ec))
            {
                if (ec)
                    break;
                if (!entry.is_regular_file())
                    continue;
                if (isSharedLibraryExtension(entry.path()))
                    libraries.push_back(std::filesystem::absolute(entry.path()));
            }

            std::sort(libraries.begin(), libraries.end());
            return libraries;
        }

        [[nodiscard]] std::string railRuntimeSearchDir()
        {
            const char *home = std::getenv("HOME");
            if (home == nullptr || *home == '\0')
                return {};
            return (std::filesystem::path(home) / ".rail" / "lib").string();
        }

        [[nodiscard]] char firstPrintfSpecifier(const std::string &format)
        {
            for (std::size_t i = 0; i + 1 < format.size(); ++i)
            {
                if (format[i] != '%')
                    continue;
                if (format[i + 1] == '%')
                {
                    ++i;
                    continue;
                }
                std::size_t j = i + 1;
                while (j < format.size())
                {
                    const char c = format[j];
                    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
                        return c;
                    ++j;
                }
                break;
            }
            return '\0';
        }

        [[nodiscard]] core::TypeRef makeUIntType()
        {
            return core::TypeRef{
                core::BuiltinTypeKind::UInt,
                "",
                core::BuiltinTypeKind::Unknown,
                "",
                nullptr,
                nullptr,
                nullptr,
                false,
                0,
                0,
                false};
        }

        [[nodiscard]] core::TypeRef makeArrayElementType(const core::TypeRef &type)
        {
            if (!type.isArray())
                return core::TypeRef{};
            return type.arrayElementType();
        }

        [[nodiscard]] llvm::Constant *makeArrayConstantElement(llvm::LLVMContext &context, llvm::Module &module, llvm::Type *elementLLVMType, const ast::Expr &expr, const std::string &name)
        {
            if (const auto *literal = dynamic_cast<const ast::IntegerLiteralExpr *>(&expr))
                return llvm::ConstantInt::get(elementLLVMType, literal->value, !literal->forceUnsigned);
            if (const auto *literal = dynamic_cast<const ast::DoubleLiteralExpr *>(&expr))
                return llvm::ConstantFP::get(elementLLVMType, literal->value);
            if (const auto *literal = dynamic_cast<const ast::BoolLiteralExpr *>(&expr))
                return llvm::ConstantInt::get(elementLLVMType, literal->value ? 1 : 0, false);
            if (const auto *literal = dynamic_cast<const ast::CharLiteralExpr *>(&expr))
                return llvm::ConstantInt::get(elementLLVMType, literal->value, false);
            if (const auto *literal = dynamic_cast<const ast::StringLiteralExpr *>(&expr))
            {
                auto *stringConstant = llvm::ConstantDataArray::getString(context, escapeString(literal->value), true);
                auto *stringGlobal = new llvm::GlobalVariable(
                    module,
                    stringConstant->getType(),
                    true,
                    llvm::GlobalValue::PrivateLinkage,
                    stringConstant,
                    name + ".str");
                stringGlobal->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
                stringGlobal->setAlignment(llvm::Align(1));
                auto *zero = llvm::ConstantInt::get(llvm::Type::getInt32Ty(context), 0);
                return llvm::ConstantExpr::getInBoundsGetElementPtr(
                    stringConstant->getType(),
                    stringGlobal,
                    llvm::ArrayRef<llvm::Constant *>{zero, zero});
            }
            return nullptr;
        }
        [[nodiscard]] llvm::Value *emitTrapIf(llvm::IRBuilder<> &builder, llvm::Module &module, llvm::LLVMContext &context, llvm::Function *function, llvm::Value *condition)
        {
            auto *okBlock   = llvm::BasicBlock::Create(context, "array.bounds.ok",   function);
            auto *trapBlock = llvm::BasicBlock::Create(context, "array.bounds.trap", function);

            // OPTIMIZATION: annotate the conditional branch with branch-weight
            // metadata so the optimizer knows the trap (out-of-bounds) path is
            // cold.  Without weights both edges are treated as equally likely,
            // which prevents:
            //   - The CondBr from being lowered as a forward (predicted-not-taken)
            //     branch on x86, adding a misprediction penalty on every iteration.
            //   - The vectorizer from speculatively executing the load past the
            //     check (it will only do so when the check branch is clearly cold).
            //   - LICM from hoisting loads across the branch.
            //
            // Weight 1 (trap) vs. INT32_MAX (ok) communicates "almost never trap".
            llvm::MDBuilder mdBuilder(context);
            auto *branchWeights = mdBuilder.createBranchWeights(
                static_cast<uint32_t>(1u << 20), // ok  – very likely
                1u);                              // trap – very unlikely
            builder.CreateCondBr(condition, okBlock, trapBlock, branchWeights);

            builder.SetInsertPoint(trapBlock);
            // OPTIMIZATION: mark the trap basic block as cold so the code
            // layout pass places it far from the hot path (out-of-line).
            // This keeps the bounds-check branch forward and the hot blocks
            // contiguous in the instruction cache.
            trapBlock->setName("array.bounds.trap.cold");
            auto trap = llvm::Intrinsic::getOrInsertDeclaration(&module, llvm::Intrinsic::trap);
            auto *trapCall = builder.CreateCall(trap);
            trapCall->addFnAttr(llvm::Attribute::Cold);
            trapCall->addFnAttr(llvm::Attribute::NoReturn);
            builder.CreateUnreachable();

            builder.SetInsertPoint(okBlock);
            return nullptr;
        }

        [[nodiscard]] llvm::Value *emitBoolCond(llvm::IRBuilder<> &builder,
                                                llvm::LLVMContext &context,
                                                llvm::Value *value,
                                                const std::string &name)
        {
            if (value->getType()->isIntegerTy(1))
                return value;

            if (value->getType()->isIntegerTy())
            {
                return builder.CreateICmpNE(
                    value,
                    llvm::ConstantInt::get(value->getType(), 0),
                    name);
            }

            if (value->getType()->isPointerTy())
            {
                return builder.CreateICmpNE(
                    value,
                    llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(value->getType())),
                    name);
            }

            return value;
        }

    } // namespace

}
