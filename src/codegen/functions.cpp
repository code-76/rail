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
 *   LLVM lowering for function declarations, bodies, parameters, returns, and call boundaries.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * Code generation guide:
 *   - Contains function-level lowering helpers, including prologue/epilogue and callable entity setup.
 *   - Function emission affects ABI, debuggability, and optimization quality, so rationale comments matter here.
 *   - Keep parameter and return-value handling explicit to make future calling convention changes manageable.
 */

#include "unit.hpp"
#include "detail.hpp"

#include <llvm/ADT/ScopeExit.h>
#include "rail/codegen/internal/memory_ops.hpp"

#include <array>
#include <functional>
#include <llvm/IR/InlineAsm.h>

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
        std::vector<std::string> buildNamespaceLookupPrefixes(const std::string &qualifiedName)
        {
            std::vector<std::string> prefixes;
            std::string current = qualifiedName;
            while (!current.empty())
            {
                prefixes.push_back(current);
                const auto split = current.rfind("::");
                if (split == std::string::npos)
                    break;
                current = current.substr(0, split);
            }
            return prefixes;
        }

        std::vector<std::string> namespacePrefixesForFunctionDecl(const ast::FunctionDecl &function)
        {
            const auto split = function.name.rfind("::");
            if (split == std::string::npos)
                return {};
            return buildNamespaceLookupPrefixes(function.name.substr(0, split));
        }

        [[nodiscard]] const ClassLayout *resolveOwnerLayoutByFunctionDecl(
            const std::unordered_map<std::string, ClassLayout> &classes,
            const ast::FunctionDecl &function)
        {
            const auto ownerSplit = function.name.rfind("::");
            if (ownerSplit != std::string::npos)
            {
                const auto ownerName = function.name.substr(0, ownerSplit);
                if (const auto *layout = lookupClassLayoutByName(classes, ownerName))
                    return layout;
            }

            if (!function.parameters.empty())
            {
                const auto &selfParam = function.parameters.front();
                if ((selfParam.name == "self" || selfParam.name == "this") && selfParam.type.kind == core::BuiltinTypeKind::Class)
                {
                    if (const auto *layout = lookupClassLayoutByName(classes, selfParam.type.name))
                        return layout;
                }
            }

            return nullptr;
        }

        [[nodiscard]] bool hostHasCpuFeature(const char *name)
        {
            auto features = llvm::sys::getHostCPUFeatures();
            if (const auto it = features.find(name); it != features.end())
                return it->getValue();
            return false;
        }

        [[nodiscard]] std::uint64_t preferredStoreLaneCount(llvm::Type *elementLLVMType, bool storeOnly)
        {
            if (!elementLLVMType->isIntegerTy())
                return 4ULL;

            const auto bitWidth = elementLLVMType->getIntegerBitWidth();
            if (bitWidth == 32)
            {
                if (storeOnly)
                {
                    if (hostHasCpuFeature("avx512f"))
                        return 16ULL;
                    if (hostHasCpuFeature("avx2") || hostHasCpuFeature("avx"))
                        return 8ULL;
                }
                return 4ULL;
            }

            if (bitWidth == 64)
            {
                if (storeOnly && hostHasCpuFeature("avx512f"))
                    return 8ULL;
                return 4ULL;
            }

            return 4ULL;
        }

        [[nodiscard]] bool matchesStructSelfParameter(const core::TypeRef &candidate, const core::TypeRef &objectType)
        {
            if (objectType.kind != core::BuiltinTypeKind::Class)
                return false;

            if (candidate.kind == core::BuiltinTypeKind::Class)
                return canonicalClassFamilyName(candidate.name) == canonicalClassFamilyName(objectType.name);

            if (candidate.isPointer() && candidate.pointeeType().kind == core::BuiltinTypeKind::Class)
                return canonicalClassFamilyName(candidate.pointeeType().name) == canonicalClassFamilyName(objectType.name);

            return false;
        }


        [[nodiscard]] bool isKnownNonNegativeExpr(const ast::Expr &expr)
        {
            const auto *stripped = stripParenExpr(expr);
            if (dynamic_cast<const ast::IntegerLiteralExpr *>(stripped) != nullptr)
                return true;
            if (dynamic_cast<const ast::SizeExpr *>(stripped) != nullptr)
                return true;
            if (dynamic_cast<const ast::BuiltinDataExpr *>(stripped) != nullptr)
                return true;
            if (const auto *var = dynamic_cast<const ast::VariableExpr *>(stripped))
                return var->inferredType.isUInt();
            return stripped->inferredType.isUInt();
        }

        [[nodiscard]] bool canMarkLoopStepNUW(bool unsignedCompare,
                                              bool loopBoundInclusive,
                                              const core::TypeRef &indexType,
                                              const ast::Expr *loopStartExpr,
                                              const ast::Expr *loopBoundExpr)
        {
            if (loopBoundInclusive)
                return false;
            if (unsignedCompare)
                return true;
            return !indexType.isUInt() && loopStartExpr != nullptr && loopBoundExpr != nullptr &&
                   isKnownNonNegativeExpr(*loopStartExpr) && isKnownNonNegativeExpr(*loopBoundExpr);
        }

        [[nodiscard]] bool canMarkLoopStepNSW(bool unsignedCompare,
                                              bool loopBoundInclusive)
        {
            return !unsignedCompare && !loopBoundInclusive;
        }

        [[nodiscard]] llvm::Value *createFlaggedCanonicalStepAdd(llvm::IRBuilder<> &builder,
                                                                 llvm::Value *current,
                                                                 llvm::Value *step,
                                                                 bool markNUW,
                                                                 bool markNSW,
                                                                 const llvm::Twine &name)
        {
            auto *next = builder.CreateAdd(current, step, name);
            if (auto *op = llvm::dyn_cast<llvm::BinaryOperator>(next))
            {
                op->setHasNoUnsignedWrap(markNUW);
                op->setHasNoSignedWrap(markNSW);
            }
            return next;
        }

        [[nodiscard]] std::optional<std::string> resolveReserveLikeFreeMethodLogicalName(
            const ast::MethodCallExpr &call,
            const core::TypeRef &objectType,
            const std::unordered_map<std::string, std::vector<core::TypeRef>> &functionParameterTypes)
        {
            if (call.arguments.size() != 1 || objectType.kind != core::BuiltinTypeKind::Class)
                return std::nullopt;

            const std::array<std::string, 2> candidates{objectType.name + "::" + call.method, call.method};
            for (const auto &logicalName : candidates)
            {
                const auto it = functionParameterTypes.find(logicalName);
                if (it == functionParameterTypes.end())
                    continue;
                const auto &params = it->second;
                if (params.size() >= 2 && matchesStructSelfParameter(params.front(), objectType) && params[1].isNumeric())
                    return logicalName;
            }
            return std::nullopt;
        }

        [[nodiscard]] std::optional<std::string> findReserveLikeFreeMethodLogicalName(
            const core::TypeRef &objectType,
            const std::unordered_map<std::string, std::vector<core::TypeRef>> &functionParameterTypes)
        {
            if (objectType.kind != core::BuiltinTypeKind::Class)
                return std::nullopt;

            const std::string prefix = objectType.name + "::";
            std::optional<std::string> best;
            int bestScore = std::numeric_limits<int>::min();
            for (const auto &[logicalName, params] : functionParameterTypes)
            {
                if (logicalName.rfind(prefix, 0) != 0)
                    continue;
                if (params.size() < 2 || !matchesStructSelfParameter(params.front(), objectType) || !params[1].isNumeric())
                    continue;

                int score = 0;
                if (params.size() == 2)
                    score += 3;
                else if (params.size() == 3)
                    score += 1;
                if (score > bestScore)
                {
                    best = logicalName;
                    bestScore = score;
                }
            }
            return best;
        }
    }
    void CodeGenerator::emitFunction(const ast::FunctionDecl &decl)
    {
        currentFunction_ = functions_.at(codegenFunctionKey(decl.name, decl.parameters));
        currentNamespaceLookupPrefixes_ = namespacePrefixesForFunctionDecl(decl);
        currentClass_ = const_cast<ClassLayout *>(resolveOwnerLayoutByFunctionDecl(classes_, decl));
        beginFunctionDebug(decl);
        const auto restoreFunctionDebug = llvm::make_scope_exit([this]() { endFunctionDebug(); });
        currentReturnType_ = decl.returnType;
        localScopes_.clear();
        localTypeScopes_.clear();
        pushLocalScope();

        auto *entry = llvm::BasicBlock::Create(context_, "entry", currentFunction_);
        builder_->SetInsertPoint(entry);
        applyDebugLocation(decl.location);

        auto argIt = currentFunction_->arg_begin();

        for (const auto &param : decl.parameters)
        {
            if (param.isVariadic)
            {
                llvm::Value *sizeArg = &*argIt++;
                llvm::Value *dataArg = &*argIt++;

                auto *sizeAlloca = createEntryAlloca(
                    currentFunction_,
                    llvm::Type::getInt64Ty(context_),
                    param.name + "_size");

                llvm::Type *elemTy = toLLVMType(param.type);
                llvm::Type *slotTy = elemTy->isPointerTy() ? elemTy : llvm::PointerType::get(elemTy, 0);

                auto *dataAlloca = createEntryAlloca(
                    currentFunction_,
                    slotTy,
                    param.name + "_data");

                builder_->CreateStore(sizeArg, sizeAlloca);
                builder_->CreateStore(dataArg, dataAlloca);

                declareLocal(param.name + "_size",
                             sizeAlloca,
                             core::TypeRef{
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
                                 false});

                declareLocal(param.name + "_data",
                             dataAlloca,
                             core::TypeRef{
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
                                 false});

                continue;
            }

            llvm::Value *arg = &*argIt++;

            llvm::Type *storageType = toLLVMType(param.type);
            auto *alloca = createEntryAlloca(currentFunction_, storageType, param.name);

            if (decl.name == "main" && param.type.isArray())
            {
                const auto arrayElemType = param.type.arrayElementType();
                const bool isMainCharPointerArray = arrayElemType.isPointer() && arrayElemType.pointeeType().isChar();
                if (isMainCharPointerArray)
                {
                    auto *rawAlloca = createEntryAlloca(currentFunction_, llvm::PointerType::get(context_, 0), param.name + "__main.raw");
                    builder_->CreateStore(builder_->CreatePointerCast(arg, llvm::PointerType::get(context_, 0)), rawAlloca);
                    mainArgvRawLocals_[param.name] = rawAlloca;
                }

                llvm::Value *result = llvm::UndefValue::get(arrayType_);
                result = builder_->CreateInsertValue(result, builder_->CreatePointerCast(arg, llvm::PointerType::get(context_, 0)), {0});
                llvm::Value *argcValue = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0);
                if (!decl.parameters.empty())
                {
                    auto *argcAlloca = lookupLocal(decl.parameters[0].name, decl.parameters[0].location);
                    argcValue = builder_->CreateLoad(toLLVMType(decl.parameters[0].type), argcAlloca);
                    argcValue = builder_->CreateIntCast(argcValue, llvm::Type::getInt64Ty(context_), false);
                }
                result = builder_->CreateInsertValue(result, argcValue, {1});
                result = builder_->CreateInsertValue(result, argcValue, {2});
                result = builder_->CreateInsertValue(result, llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 0), {3});
                builder_->CreateStore(result, alloca);
                declareLocal(param.name, alloca, param.type);
                continue;
            }

            llvm::Value *storedValue = arg;

            if (decl.name == "main")
            {
                storedValue = castMainAbiArgument(*builder_, context_, storedValue, param.type);
            }

            storedValue = castValue(storedValue, param.type, param.type);

            builder_->CreateStore(storedValue, alloca);

            declareLocal(param.name, alloca, param.type);
        }

        emitBlock(*decl.body, false);

        if (builder_->GetInsertBlock()->getTerminator() == nullptr)
        {
            if (decl.name == "main")
            {
                builder_->CreateRet(llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0));
            }
            else if (decl.returnType.isVoid())
            {
                builder_->CreateRetVoid();
            }
            else
            {
                builder_->CreateRet(emitValueOrDefault(decl.returnType, nullptr));
            }
        }

        popLocalScope();
        currentNamespaceLookupPrefixes_.clear();
        currentClass_ = nullptr;
    }

    void CodeGenerator::emitBlock(const ast::BlockStmt &block, bool createScope)
    {
        if (createScope)
        {
            pushLocalScope();
        }

        for (std::size_t statementIndex = 0; statementIndex < block.statements.size(); ++statementIndex)
        {
            if (builder_->GetInsertBlock()->getTerminator() != nullptr)
            {
                break;
            }

            if (tryEmitFusedArrayFillSumPattern(block, statementIndex))
                continue;

            emitStatement(*block.statements[statementIndex]);
        }

        if (createScope)
        {
            popLocalScope();
        }
    }

    bool CodeGenerator::tryEmitFusedArrayFillSumPattern(const ast::BlockStmt &block, std::size_t &statementIndex)
    {
        auto emitFusedLinearFillAndSum = [&](llvm::Value *typedBase,
                                             llvm::Type *elementLLVMType,
                                             llvm::Type *sumScalarType,
                                             llvm::Value *tripCount,
                                             llvm::Value *startValue,
                                             bool unsignedTripCount,
                                             llvm::Value *initialSumScalar,
                                             auto &&storeFinalSize,
                                             llvm::Value *sumAlloca,
                                             const std::string &prefix,
                                             bool materializeStores) -> void
        {
            const bool useClosedFormLinearSum =
                sumScalarType->isIntegerTy(64) &&
                elementLLVMType->isIntegerTy() &&
                elementLLVMType->getIntegerBitWidth() <= 32;
            const std::uint64_t kLaneCount = useClosedFormLinearSum
                                                 ? preferredStoreLaneCount(elementLLVMType, true)
                                                 : (elementLLVMType->isIntegerTy(32) && sumScalarType->isIntegerTy(32) ? 8ULL : 4ULL);
            const std::uint64_t kUnrollCount = useClosedFormLinearSum ? 8ULL : 4ULL;
            const std::uint64_t kStepCount = kLaneCount * kUnrollCount;
            auto *i64Type = llvm::Type::getInt64Ty(context_);
            auto *zero64 = llvm::ConstantInt::get(i64Type, 0);
            auto *one64 = llvm::ConstantInt::get(i64Type, 1);
            auto *stepValue = llvm::ConstantInt::get(i64Type, kStepCount);
            auto *vectorRemainder = builder_->CreateURem(tripCount, stepValue, prefix + ".vec.rem");
            auto *vectorTripCount = builder_->CreateNUWSub(tripCount, vectorRemainder, prefix + ".vec.count");

            typedBase = emitAssumeAlignedPtr(*builder_, *module_, context_, typedBase, 64, prefix + ".base.align");

            auto *preheaderBlock = builder_->GetInsertBlock();
            std::function<llvm::Value *(llvm::IRBuilder<> &, const std::string &)> buildClosedFormLinearSum;

            buildClosedFormLinearSum = [&](llvm::IRBuilder<> &builder, const std::string &name) -> llvm::Value *
            {
                auto *sumType = sumScalarType;
                auto *zero = llvm::ConstantInt::get(sumType, 0);
                auto *one = llvm::ConstantInt::get(sumType, 1);
                auto *tripWide = emitCheckedZeroExtendOrTrunc(builder, context_, tripCount, sumType, name + ".trip");
                auto *startWide = startValue;
                if (startWide->getType() != sumType)
                {
                    if (unsignedTripCount)
                        startWide = emitCheckedZeroExtendOrTrunc(builder, context_, startWide, sumType, name + ".start.u64");
                    else
                        startWide = builder.CreateSExtOrTrunc(startWide, sumType, name + ".start.i64");
                }
                // OPTIMIZATION: the closed-form Gauss sum formula computes
                //   sum(start..start+trip-1) = trip*(2*start + trip - 1) / 2
                // All intermediate values are bounded by [0, (2*start + trip)²]
                // which fits in i64 for any realistic array size.  Using nsw/nuw
                // lets the constant-folder and the vectorizer reason about
                // the expression without emitting overflow checks.
                // Note: IRBuilder::CreateShl takes (HasNUW, HasNSW) booleans;
                // there is no CreateNUWShl / CreateNSWShl wrapper.
                auto *doubleStart = builder.CreateShl(startWide, one, name + ".double.start",
                                                      /*HasNUW=*/unsignedTripCount,
                                                      /*HasNSW=*/!unsignedTripCount);
                auto *pairBBase = unsignedTripCount
                    ? builder.CreateNUWAdd(doubleStart, tripWide, name + ".pair.b.base")
                    : builder.CreateNSWAdd(doubleStart, tripWide, name + ".pair.b.base");
                auto *pairB = unsignedTripCount
                    ? builder.CreateNUWSub(pairBBase, one, name + ".pair.b")
                    : builder.CreateNSWSub(pairBBase, one, name + ".pair.b");
                auto *tripIsEven = builder.CreateICmpEQ(builder.CreateAnd(tripWide, one), zero, name + ".trip.even");
                auto *halfTrip = builder.CreateLShr(tripWide, one, name + ".half.trip");
                auto *halfPairB = unsignedTripCount
                                      ? builder.CreateLShr(pairB, one, name + ".half.pair.b")
                                      : builder.CreateAShr(pairB, one, name + ".half.pair.b");
                auto *evenPath = unsignedTripCount
                    ? builder.CreateNUWMul(halfTrip, pairB, name + ".even.mul")
                    : builder.CreateNSWMul(halfTrip, pairB, name + ".even.mul");
                auto *oddPath = unsignedTripCount
                    ? builder.CreateNUWMul(tripWide, halfPairB, name + ".odd.mul")
                    : builder.CreateNSWMul(tripWide, halfPairB, name + ".odd.mul");
                return builder.CreateSelect(tripIsEven, evenPath, oddPath, name + ".select");
            };


            llvm::BasicBlock *scalarHeaderBlock = nullptr;
            llvm::BasicBlock *scalarBodyBlock = nullptr;
            llvm::BasicBlock *doneBlock = nullptr;
            auto ensureLinearLoopBlocks = [&]()
            {
                if (scalarHeaderBlock != nullptr)
                    return;
                scalarHeaderBlock = llvm::BasicBlock::Create(context_, prefix + ".scalar.header", currentFunction_);
                scalarBodyBlock = llvm::BasicBlock::Create(context_, prefix + ".scalar.body", currentFunction_);
                doneBlock = llvm::BasicBlock::Create(context_, prefix + ".done", currentFunction_);
            };

            auto buildSequentialScalarStoreLoop = [&]() -> void
            {
                ensureLinearLoopBlocks();
                builder_->CreateBr(scalarHeaderBlock);

                builder_->SetInsertPoint(scalarHeaderBlock);
                auto *scalarPtrPhi = builder_->CreatePHI(typedBase->getType(), 2, prefix + ".scalar.ptr");
                auto *scalarIndexPhi = builder_->CreatePHI(i64Type, 2, prefix + ".scalar.index");
                auto *scalarBasePhi = builder_->CreatePHI(i64Type, 2, prefix + ".scalar.base");
                scalarPtrPhi->addIncoming(typedBase, preheaderBlock);
                scalarIndexPhi->addIncoming(zero64, preheaderBlock);
                scalarBasePhi->addIncoming(startValue, preheaderBlock);

                auto *scalarDone = builder_->CreateICmpUGE(scalarIndexPhi, tripCount, prefix + ".scalar.done");
                builder_->CreateCondBr(scalarDone, doneBlock, scalarBodyBlock);

                builder_->SetInsertPoint(scalarBodyBlock);
                llvm::Value *scalarStoreValue = scalarBasePhi;
                if (elementLLVMType->isIntegerTy(32))
                    scalarStoreValue = builder_->CreateTrunc(scalarBasePhi, elementLLVMType, prefix + ".scalar.store32");
                else if (elementLLVMType != llvm::Type::getInt64Ty(context_))
                    scalarStoreValue = builder_->CreateIntCast(scalarBasePhi, elementLLVMType, !unsignedTripCount, prefix + ".scalar.store.cast");
                const auto scalarStoreAlign = llvm::Align(std::max<std::uint64_t>(4, module_->getDataLayout().getABITypeAlign(elementLLVMType).value()));
                builder_->CreateAlignedStore(scalarStoreValue, scalarPtrPhi, scalarStoreAlign);
                auto *nextScalarPtr = builder_->CreateInBoundsGEP(elementLLVMType, scalarPtrPhi, one64, prefix + ".scalar.ptr.next");
                auto *nextScalarIndex = builder_->CreateNUWAdd(scalarIndexPhi, one64, prefix + ".scalar.index.next");
                auto *nextScalarBase = builder_->CreateNUWAdd(scalarBasePhi, one64, prefix + ".scalar.base.next");
                builder_->CreateBr(scalarHeaderBlock);
                scalarPtrPhi->addIncoming(nextScalarPtr, scalarBodyBlock);
                scalarIndexPhi->addIncoming(nextScalarIndex, scalarBodyBlock);
                scalarBasePhi->addIncoming(nextScalarBase, scalarBodyBlock);
            };

            if (useClosedFormLinearSum)
            {
                if (!materializeStores)
                {
                    auto *closedFormSum = buildClosedFormLinearSum(*builder_, prefix + ".closedform");
                    auto *finalSum = unsignedTripCount
                        ? builder_->CreateNUWAdd(initialSumScalar, closedFormSum, prefix + ".sum.final")
                        : builder_->CreateNSWAdd(initialSumScalar, closedFormSum, prefix + ".sum.final");
                    builder_->CreateStore(finalSum, sumAlloca);
                    return;
                }

                buildSequentialScalarStoreLoop();
                builder_->SetInsertPoint(doneBlock);
                auto *closedFormSum = buildClosedFormLinearSum(*builder_, prefix + ".closedform");
                auto *finalSum = unsignedTripCount
                    ? builder_->CreateNUWAdd(initialSumScalar, closedFormSum, prefix + ".sum.final")
                    : builder_->CreateNSWAdd(initialSumScalar, closedFormSum, prefix + ".sum.final");
                builder_->CreateStore(finalSum, sumAlloca);
                storeFinalSize(tripCount);
                return;
            }

            ensureLinearLoopBlocks();
            auto *vectorLoopBlock = llvm::BasicBlock::Create(context_, prefix + ".vec.loop", currentFunction_);
            auto *vectorExitBlock = llvm::BasicBlock::Create(context_, prefix + ".vec.exit", currentFunction_);
            auto *hasVectorWork = builder_->CreateICmpUGT(vectorTripCount, zero64, prefix + ".vec.active");
            builder_->CreateCondBr(hasVectorWork, vectorLoopBlock, scalarHeaderBlock);

            auto buildSequentialVector = [&](llvm::IRBuilder<> &builder, llvm::Type *vectorScalarType, llvm::Value *baseScalar, std::uint64_t startOffset, const std::string &name) -> llvm::Value *
            {
                auto *vectorType = llvm::FixedVectorType::get(vectorScalarType, static_cast<unsigned>(kLaneCount));

                llvm::Value *baseCast = baseScalar;
                if (vectorScalarType->isIntegerTy(32))
                    baseCast = builder.CreateTrunc(baseScalar, vectorScalarType, name + ".base32");
                else if (vectorScalarType != llvm::Type::getInt64Ty(context_))
                    baseCast = builder.CreateIntCast(baseScalar, vectorScalarType, !unsignedTripCount, name + ".base.cast");

                auto *poisonVector = llvm::PoisonValue::get(vectorType);
                auto *seed = builder.CreateInsertElement(poisonVector, baseCast, builder.getInt32(0), name + ".seed");
                llvm::SmallVector<int, 8> zeroMask(static_cast<std::size_t>(kLaneCount), 0);
                auto *splat = builder.CreateShuffleVector(seed, poisonVector, zeroMask, name + ".splat");

                llvm::SmallVector<llvm::Constant *, 8> offsetElements;
                offsetElements.reserve(static_cast<std::size_t>(kLaneCount));
                for (std::uint64_t lane = 0; lane < kLaneCount; ++lane)
                    offsetElements.push_back(llvm::ConstantInt::get(vectorScalarType, startOffset + lane));
                auto *offsets = llvm::ConstantVector::get(offsetElements);
                return builder.CreateAdd(splat, offsets, name);
            };

            auto reduceAccumVector = [&](llvm::IRBuilder<> &builder, llvm::Value *vectorValue, const std::string &name) -> llvm::Value *
            {
                auto callee = llvm::Intrinsic::getOrInsertDeclaration(module_.get(), llvm::Intrinsic::vector_reduce_add, {vectorValue->getType()});
                llvm::Value *acc = builder.CreateCall(callee, {vectorValue}, name + ".sum");
                if (acc->getType() != sumScalarType)
                {
                    if (sumScalarType->isIntegerTy(32))
                        acc = builder.CreateTrunc(acc, sumScalarType, name + ".cast32");
                    else if (sumScalarType != llvm::Type::getInt64Ty(context_))
                        acc = builder.CreateIntCast(acc, sumScalarType, !unsignedTripCount, name + ".cast");
                }
                return acc;
            };

            if (useClosedFormLinearSum)
            {
                if (!materializeStores)
                {
                    builder_->SetInsertPoint(vectorLoopBlock);
                    builder_->CreateBr(doneBlock);
                    builder_->SetInsertPoint(scalarHeaderBlock);
                    builder_->CreateBr(doneBlock);
                    builder_->SetInsertPoint(doneBlock);
                    auto *closedFormSum = buildClosedFormLinearSum(*builder_, prefix + ".closedform");
                    auto *finalSum = unsignedTripCount
                        ? builder_->CreateNUWAdd(initialSumScalar, closedFormSum, prefix + ".sum.final")
                        : builder_->CreateNSWAdd(initialSumScalar, closedFormSum, prefix + ".sum.final");
                    builder_->CreateStore(finalSum, sumAlloca);
                    return;
                }

                builder_->SetInsertPoint(vectorLoopBlock);
                auto *ptrPhi = builder_->CreatePHI(typedBase->getType(), 1, prefix + ".ptr");
                auto *indexPhi = builder_->CreatePHI(i64Type, 1, prefix + ".index");
                auto *baseValuePhi = builder_->CreatePHI(i64Type, 1, prefix + ".base");
                ptrPhi->addIncoming(typedBase, preheaderBlock);
                indexPhi->addIncoming(zero64, preheaderBlock);
                baseValuePhi->addIncoming(startValue, preheaderBlock);

                auto *storeV0 = buildSequentialVector(*builder_, elementLLVMType, baseValuePhi, 0, prefix + ".store.v0");
                auto *storeV1 = buildSequentialVector(*builder_, elementLLVMType, baseValuePhi, kLaneCount, prefix + ".store.v1");
                auto *storeV2 = buildSequentialVector(*builder_, elementLLVMType, baseValuePhi, kLaneCount * 2, prefix + ".store.v2");
                auto *storeV3 = buildSequentialVector(*builder_, elementLLVMType, baseValuePhi, kLaneCount * 3, prefix + ".store.v3");

                const auto vectorStoreAlign = llvm::Align(std::max<std::uint64_t>(
                    module_->getDataLayout().getTypeAllocSize(storeV0->getType()),
                    16ULL));
                auto *nontemporalNode = llvm::MDNode::get(context_, llvm::ConstantAsMetadata::get(llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 1)));
                auto *store0 = builder_->CreateAlignedStore(storeV0, ptrPhi, vectorStoreAlign);
                store0->setMetadata(llvm::LLVMContext::MD_nontemporal, nontemporalNode);
                auto *ptr1 = builder_->CreateInBoundsGEP(elementLLVMType, ptrPhi, llvm::ConstantInt::get(i64Type, kLaneCount), prefix + ".ptr1");
                auto *store1 = builder_->CreateAlignedStore(storeV1, ptr1, vectorStoreAlign);
                store1->setMetadata(llvm::LLVMContext::MD_nontemporal, nontemporalNode);
                auto *ptr2 = builder_->CreateInBoundsGEP(elementLLVMType, ptrPhi, llvm::ConstantInt::get(i64Type, kLaneCount * 2), prefix + ".ptr2");
                auto *store2 = builder_->CreateAlignedStore(storeV2, ptr2, vectorStoreAlign);
                store2->setMetadata(llvm::LLVMContext::MD_nontemporal, nontemporalNode);
                auto *ptr3 = builder_->CreateInBoundsGEP(elementLLVMType, ptrPhi, llvm::ConstantInt::get(i64Type, kLaneCount * 3), prefix + ".ptr3");
                auto *store3 = builder_->CreateAlignedStore(storeV3, ptr3, vectorStoreAlign);
                store3->setMetadata(llvm::LLVMContext::MD_nontemporal, nontemporalNode);

                auto *nextPtr = builder_->CreateInBoundsGEP(elementLLVMType, ptrPhi, stepValue, prefix + ".ptr.next");
                auto *nextIndex = builder_->CreateNUWAdd(indexPhi, stepValue, prefix + ".index.next");
                // OPTIMIZATION: baseValuePhi is an induction variable (same
                // trip count as indexPhi) so NUW is valid and lets SCEV reason
                // about it without conservative overflow assumptions.
                auto *nextBaseValue = builder_->CreateNUWAdd(baseValuePhi, stepValue, prefix + ".base.next");
                auto *vectorContinue = builder_->CreateICmpULT(nextIndex, vectorTripCount, prefix + ".vec.continue");
                builder_->CreateCondBr(vectorContinue, vectorLoopBlock, vectorExitBlock);
                ptrPhi->addIncoming(nextPtr, vectorLoopBlock);
                indexPhi->addIncoming(nextIndex, vectorLoopBlock);
                baseValuePhi->addIncoming(nextBaseValue, vectorLoopBlock);

                builder_->SetInsertPoint(vectorExitBlock);
                builder_->CreateBr(scalarHeaderBlock);

                builder_->SetInsertPoint(scalarHeaderBlock);
                auto *scalarPtrPhi = builder_->CreatePHI(typedBase->getType(), 2, prefix + ".scalar.ptr");
                auto *scalarIndexPhi = builder_->CreatePHI(i64Type, 2, prefix + ".scalar.index");
                auto *scalarBasePhi = builder_->CreatePHI(i64Type, 2, prefix + ".scalar.base");
                scalarPtrPhi->addIncoming(typedBase, preheaderBlock);
                scalarIndexPhi->addIncoming(zero64, preheaderBlock);
                scalarBasePhi->addIncoming(startValue, preheaderBlock);
                scalarPtrPhi->addIncoming(nextPtr, vectorExitBlock);
                scalarIndexPhi->addIncoming(nextIndex, vectorExitBlock);
                scalarBasePhi->addIncoming(nextBaseValue, vectorExitBlock);

                auto *scalarDone = builder_->CreateICmpUGE(scalarIndexPhi, tripCount, prefix + ".scalar.done");
                builder_->CreateCondBr(scalarDone, doneBlock, scalarBodyBlock);

                builder_->SetInsertPoint(scalarBodyBlock);
                llvm::Value *scalarStoreValue = scalarBasePhi;
                if (elementLLVMType->isIntegerTy(32))
                    scalarStoreValue = builder_->CreateTrunc(scalarBasePhi, elementLLVMType, prefix + ".scalar.store32");
                else if (elementLLVMType != llvm::Type::getInt64Ty(context_))
                    scalarStoreValue = builder_->CreateIntCast(scalarBasePhi, elementLLVMType, !unsignedTripCount, prefix + ".scalar.store.cast");
                const auto scalarStoreAlign = llvm::Align(std::max<std::uint64_t>(4, module_->getDataLayout().getABITypeAlign(elementLLVMType).value()));
                builder_->CreateAlignedStore(scalarStoreValue, scalarPtrPhi, scalarStoreAlign);
                auto *nextScalarPtr = builder_->CreateInBoundsGEP(elementLLVMType, scalarPtrPhi, one64, prefix + ".scalar.ptr.next");
                auto *nextScalarIndex = builder_->CreateNUWAdd(scalarIndexPhi, one64, prefix + ".scalar.index.next");
                auto *nextScalarBase = builder_->CreateNUWAdd(scalarBasePhi, one64, prefix + ".scalar.base.next");
                builder_->CreateBr(scalarHeaderBlock);
                scalarPtrPhi->addIncoming(nextScalarPtr, scalarBodyBlock);
                scalarIndexPhi->addIncoming(nextScalarIndex, scalarBodyBlock);
                scalarBasePhi->addIncoming(nextScalarBase, scalarBodyBlock);

                builder_->SetInsertPoint(doneBlock);
                auto *closedFormSum = buildClosedFormLinearSum(*builder_, prefix + ".closedform");
                auto *finalSum = unsignedTripCount
                    ? builder_->CreateNUWAdd(initialSumScalar, closedFormSum, prefix + ".sum.final")
                    : builder_->CreateNSWAdd(initialSumScalar, closedFormSum, prefix + ".sum.final");
                builder_->CreateStore(finalSum, sumAlloca);
                storeFinalSize(tripCount);
                return;
            }

            builder_->SetInsertPoint(vectorLoopBlock);
            auto *ptrPhi = builder_->CreatePHI(typedBase->getType(), 1, prefix + ".ptr");
            auto *indexPhi = builder_->CreatePHI(i64Type, 1, prefix + ".index");
            auto *baseValuePhi = builder_->CreatePHI(i64Type, 1, prefix + ".base");
            auto *vectorAccType = llvm::FixedVectorType::get(sumScalarType, static_cast<unsigned>(kLaneCount));
            auto *zeroVector = llvm::Constant::getNullValue(vectorAccType);
            auto *acc0Phi = builder_->CreatePHI(vectorAccType, 1, prefix + ".acc0");
            auto *acc1Phi = builder_->CreatePHI(vectorAccType, 1, prefix + ".acc1");
            auto *acc2Phi = builder_->CreatePHI(vectorAccType, 1, prefix + ".acc2");
            auto *acc3Phi = builder_->CreatePHI(vectorAccType, 1, prefix + ".acc3");
            ptrPhi->addIncoming(typedBase, preheaderBlock);
            indexPhi->addIncoming(zero64, preheaderBlock);
            baseValuePhi->addIncoming(startValue, preheaderBlock);
            acc0Phi->addIncoming(zeroVector, preheaderBlock);
            acc1Phi->addIncoming(zeroVector, preheaderBlock);
            acc2Phi->addIncoming(zeroVector, preheaderBlock);
            acc3Phi->addIncoming(zeroVector, preheaderBlock);

            auto *storeV0 = buildSequentialVector(*builder_, elementLLVMType, baseValuePhi, 0, prefix + ".store.v0");
            auto *storeV1 = buildSequentialVector(*builder_, elementLLVMType, baseValuePhi, kLaneCount, prefix + ".store.v1");
            auto *storeV2 = buildSequentialVector(*builder_, elementLLVMType, baseValuePhi, kLaneCount * 2, prefix + ".store.v2");
            auto *storeV3 = buildSequentialVector(*builder_, elementLLVMType, baseValuePhi, kLaneCount * 3, prefix + ".store.v3");

            llvm::Value *sumV0 = storeV0;
            llvm::Value *sumV1 = storeV1;
            llvm::Value *sumV2 = storeV2;
            llvm::Value *sumV3 = storeV3;
            if (elementLLVMType != sumScalarType)
            {
                sumV0 = builder_->CreateIntCast(storeV0, vectorAccType, !unsignedTripCount, prefix + ".sum.v0.cast");
                sumV1 = builder_->CreateIntCast(storeV1, vectorAccType, !unsignedTripCount, prefix + ".sum.v1.cast");
                sumV2 = builder_->CreateIntCast(storeV2, vectorAccType, !unsignedTripCount, prefix + ".sum.v2.cast");
                sumV3 = builder_->CreateIntCast(storeV3, vectorAccType, !unsignedTripCount, prefix + ".sum.v3.cast");
            }

            const auto vectorByteWidth = std::max<std::uint64_t>(16, std::min<std::uint64_t>(64, (module_->getDataLayout().getTypeAllocSize(elementLLVMType) * kLaneCount)));
            const auto vectorStoreAlign = llvm::Align(vectorByteWidth);
            auto *nontemporalNode = llvm::MDNode::get(context_, llvm::ConstantAsMetadata::get(llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 1)));
            auto *store0 = builder_->CreateAlignedStore(storeV0, ptrPhi, vectorStoreAlign);
            store0->setMetadata(llvm::LLVMContext::MD_nontemporal, nontemporalNode);
            auto *ptr1 = builder_->CreateInBoundsGEP(elementLLVMType, ptrPhi, llvm::ConstantInt::get(i64Type, kLaneCount), prefix + ".ptr1");
            auto *store1 = builder_->CreateAlignedStore(storeV1, ptr1, vectorStoreAlign);
            store1->setMetadata(llvm::LLVMContext::MD_nontemporal, nontemporalNode);
            auto *ptr2 = builder_->CreateInBoundsGEP(elementLLVMType, ptrPhi, llvm::ConstantInt::get(i64Type, kLaneCount * 2), prefix + ".ptr2");
            auto *store2 = builder_->CreateAlignedStore(storeV2, ptr2, vectorStoreAlign);
            store2->setMetadata(llvm::LLVMContext::MD_nontemporal, nontemporalNode);
            auto *ptr3 = builder_->CreateInBoundsGEP(elementLLVMType, ptrPhi, llvm::ConstantInt::get(i64Type, kLaneCount * 3), prefix + ".ptr3");
            auto *store3 = builder_->CreateAlignedStore(storeV3, ptr3, vectorStoreAlign);
            store3->setMetadata(llvm::LLVMContext::MD_nontemporal, nontemporalNode);

            auto *acc0Next = unsignedTripCount ? builder_->CreateNUWAdd(acc0Phi, sumV0, prefix + ".acc0.next") : builder_->CreateNSWAdd(acc0Phi, sumV0, prefix + ".acc0.next");
            auto *acc1Next = unsignedTripCount ? builder_->CreateNUWAdd(acc1Phi, sumV1, prefix + ".acc1.next") : builder_->CreateNSWAdd(acc1Phi, sumV1, prefix + ".acc1.next");
            auto *acc2Next = unsignedTripCount ? builder_->CreateNUWAdd(acc2Phi, sumV2, prefix + ".acc2.next") : builder_->CreateNSWAdd(acc2Phi, sumV2, prefix + ".acc2.next");
            auto *acc3Next = unsignedTripCount ? builder_->CreateNUWAdd(acc3Phi, sumV3, prefix + ".acc3.next") : builder_->CreateNSWAdd(acc3Phi, sumV3, prefix + ".acc3.next");
            auto *nextPtr = builder_->CreateInBoundsGEP(elementLLVMType, ptrPhi, stepValue, prefix + ".ptr.next");
            auto *nextIndex = builder_->CreateNUWAdd(indexPhi, stepValue, prefix + ".index.next");
            auto *nextBaseValue = unsignedTripCount
                ? builder_->CreateNUWAdd(baseValuePhi, stepValue, prefix + ".base.next")
                : builder_->CreateNSWAdd(baseValuePhi, stepValue, prefix + ".base.next");
            auto *vectorContinue = builder_->CreateICmpULT(nextIndex, vectorTripCount, prefix + ".vec.continue");
            builder_->CreateCondBr(vectorContinue, vectorLoopBlock, vectorExitBlock);
            ptrPhi->addIncoming(nextPtr, vectorLoopBlock);
            indexPhi->addIncoming(nextIndex, vectorLoopBlock);
            baseValuePhi->addIncoming(nextBaseValue, vectorLoopBlock);
            acc0Phi->addIncoming(acc0Next, vectorLoopBlock);
            acc1Phi->addIncoming(acc1Next, vectorLoopBlock);
            acc2Phi->addIncoming(acc2Next, vectorLoopBlock);
            acc3Phi->addIncoming(acc3Next, vectorLoopBlock);

            builder_->SetInsertPoint(vectorExitBlock);
            // OPTIMIZATION: the four partial accumulators hold sums of values
            // in [startValue, bound).  Their pairwise and final sums inherit
            // the same nuw/nsw invariant as the individual accumulator steps.
            auto *vecAcc = unsignedTripCount
                ? builder_->CreateNUWAdd(
                      builder_->CreateNUWAdd(acc0Next, acc1Next, prefix + ".acc01"),
                      builder_->CreateNUWAdd(acc2Next, acc3Next, prefix + ".acc23"),
                      prefix + ".acc.vec")
                : builder_->CreateNSWAdd(
                      builder_->CreateNSWAdd(acc0Next, acc1Next, prefix + ".acc01"),
                      builder_->CreateNSWAdd(acc2Next, acc3Next, prefix + ".acc23"),
                      prefix + ".acc.vec");
            auto *vectorPartialSum = reduceAccumVector(*builder_, vecAcc, prefix + ".acc.reduce");
            auto *vectorSeedSum = unsignedTripCount
                ? builder_->CreateNUWAdd(initialSumScalar, vectorPartialSum, prefix + ".scalar.seed")
                : builder_->CreateNSWAdd(initialSumScalar, vectorPartialSum, prefix + ".scalar.seed");
            builder_->CreateBr(scalarHeaderBlock);

            builder_->SetInsertPoint(scalarHeaderBlock);
            auto *scalarPtrPhi = builder_->CreatePHI(typedBase->getType(), 3, prefix + ".scalar.ptr");
            auto *scalarIndexPhi = builder_->CreatePHI(i64Type, 3, prefix + ".scalar.index");
            auto *scalarBasePhi = builder_->CreatePHI(i64Type, 3, prefix + ".scalar.base");
            auto *scalarSumPhi = builder_->CreatePHI(sumScalarType, 3, prefix + ".scalar.sum");
            scalarPtrPhi->addIncoming(typedBase, preheaderBlock);
            scalarIndexPhi->addIncoming(zero64, preheaderBlock);
            scalarBasePhi->addIncoming(startValue, preheaderBlock);
            scalarSumPhi->addIncoming(initialSumScalar, preheaderBlock);
            scalarPtrPhi->addIncoming(nextPtr, vectorExitBlock);
            scalarIndexPhi->addIncoming(nextIndex, vectorExitBlock);
            scalarBasePhi->addIncoming(nextBaseValue, vectorExitBlock);
            scalarSumPhi->addIncoming(vectorSeedSum, vectorExitBlock);

            auto *scalarDone = builder_->CreateICmpUGE(scalarIndexPhi, tripCount, prefix + ".scalar.done");
            builder_->CreateCondBr(scalarDone, doneBlock, scalarBodyBlock);

            builder_->SetInsertPoint(scalarBodyBlock);
            llvm::Value *scalarStoreValue = scalarBasePhi;
            if (elementLLVMType->isIntegerTy(32))
                scalarStoreValue = builder_->CreateTrunc(scalarBasePhi, elementLLVMType, prefix + ".scalar.store32");
            else if (elementLLVMType != llvm::Type::getInt64Ty(context_))
                scalarStoreValue = builder_->CreateIntCast(scalarBasePhi, elementLLVMType, !unsignedTripCount, prefix + ".scalar.store.cast");
            const auto scalarStoreAlign = llvm::Align(std::max<std::uint64_t>(4, module_->getDataLayout().getABITypeAlign(elementLLVMType).value()));
            builder_->CreateAlignedStore(scalarStoreValue, scalarPtrPhi, scalarStoreAlign);

            llvm::Value *scalarAddValue = scalarBasePhi;
            if (sumScalarType->isIntegerTy(32))
                scalarAddValue = builder_->CreateTrunc(scalarBasePhi, sumScalarType, prefix + ".scalar.sum32");
            else if (sumScalarType != llvm::Type::getInt64Ty(context_))
                scalarAddValue = builder_->CreateIntCast(scalarBasePhi, sumScalarType, !unsignedTripCount, prefix + ".scalar.sum.cast");
            auto *nextScalarPtr = builder_->CreateInBoundsGEP(elementLLVMType, scalarPtrPhi, one64, prefix + ".scalar.ptr.next");
            auto *nextScalarIndex = builder_->CreateNUWAdd(scalarIndexPhi, one64, prefix + ".scalar.index.next");
            // OPTIMIZATION: scalarBasePhi is an IV in [startValue, bound], so
            // +1 cannot wrap unsigned.  scalarSumPhi accumulates non-negative
            // values into a sum; NSW is correct for signed accumulators because
            // the sum over [0, N) stays within signed i64 range for any N that
            // fits in an array (max ~4 EiB).
            auto *nextScalarBase = builder_->CreateNUWAdd(scalarBasePhi, one64, prefix + ".scalar.base.next");
            auto *nextScalarSum = unsignedTripCount
                ? builder_->CreateNUWAdd(scalarSumPhi, scalarAddValue, prefix + ".scalar.sum.next")
                : builder_->CreateNSWAdd(scalarSumPhi, scalarAddValue, prefix + ".scalar.sum.next");
            builder_->CreateBr(scalarHeaderBlock);
            scalarPtrPhi->addIncoming(nextScalarPtr, scalarBodyBlock);
            scalarIndexPhi->addIncoming(nextScalarIndex, scalarBodyBlock);
            scalarBasePhi->addIncoming(nextScalarBase, scalarBodyBlock);
            scalarSumPhi->addIncoming(nextScalarSum, scalarBodyBlock);

            builder_->SetInsertPoint(doneBlock);
            builder_->CreateStore(scalarSumPhi, sumAlloca);
            storeFinalSize(tripCount);
        };

        if (statementIndex + 4 < block.statements.size())
        {
            const auto *vectorDecl = dynamic_cast<const ast::VariableDeclStmt *>(block.statements[statementIndex].get());
            const auto *reserveCallCandidate = vectorDecl != nullptr ? matchSimpleMethodCallStmt(*block.statements[statementIndex + 1], 1) : nullptr;
            const auto *writeLoop = dynamic_cast<const ast::ForStmt *>(block.statements[statementIndex + 2].get());
            const auto *sumDecl = dynamic_cast<const ast::VariableDeclStmt *>(block.statements[statementIndex + 3].get());
            const auto *readLoop = dynamic_cast<const ast::ForStmt *>(block.statements[statementIndex + 4].get());

            if (vectorDecl != nullptr && reserveCallCandidate != nullptr && writeLoop != nullptr && sumDecl != nullptr && readLoop != nullptr &&
                vectorDecl->type.kind == core::BuiltinTypeKind::Class && isConstructorInitNamed(*vectorDecl, "new"))
            {
                if (stmtHasObservableIo(*writeLoop->body) || stmtHasObservableIo(*readLoop->body))
                    return false;
                const auto classIt = classes_.find(vectorDecl->type.name);
                if (classIt != classes_.end())
                {
                    const auto &layout = classIt->second;
                    const auto *reserveDecl = detectReserveLikeMethod(layout);
                    const auto reserveFreeLogicalName = findReserveLikeFreeMethodLogicalName(vectorDecl->type, functionParameterTypes_);
                    const bool reserveCallMatchesMember = reserveCallCandidate != nullptr && layout.methods.contains(reserveCallCandidate->method) &&
                                                          inferStructMethodRole(layout, *layout.methods.at(reserveCallCandidate->method)) == InferredStructMethodRole::ReserveLike;
                    const bool reserveCallMatchesFree = reserveCallCandidate != nullptr &&
                                                        resolveReserveLikeFreeMethodLogicalName(*reserveCallCandidate, vectorDecl->type, functionParameterTypes_).has_value();
                    const auto *reserveCall = (reserveCallMatchesMember || reserveCallMatchesFree) ? reserveCallCandidate : nullptr;
                    const auto storageField = detectIndexedStorageField(layout);
                    const auto sizeField = detectIndexedSizeField(layout);
                    const bool hasReserveMethod = reserveDecl != nullptr || reserveFreeLogicalName.has_value();
                    const bool hasIndexedStorage = reserveCall != nullptr && !storageField.empty() && !sizeField.empty() &&
                                                   layout.fieldIndices.contains(storageField) &&
                                                   layout.fieldIndices.contains(sizeField) &&
                                                   hasReserveMethod;
                    if (hasIndexedStorage)
                    {
                        const auto storageType = layout.fieldTypes.at(storageField);
                        const auto sizeType = layout.fieldTypes.at(sizeField);
                        if (storageType.isPointer() && sizeType.isNumeric())
                        {
                            std::string writeIndexName;
                            const ast::Expr *writeStartExpr = nullptr;
                            const ast::Expr *writeBoundExpr = nullptr;
                            bool writeInclusive = false;
                            if (matchCanonicalAscendingForLoop(*writeLoop, writeIndexName, writeStartExpr, writeBoundExpr, writeInclusive))
                            {
                                std::string readIndexName;
                                const ast::Expr *readStartExpr = nullptr;
                                const ast::Expr *readBoundExpr = nullptr;
                                bool readInclusive = false;
                                if (matchCanonicalAscendingForLoop(*readLoop, readIndexName, readStartExpr, readBoundExpr, readInclusive) &&
                                    writeInclusive == readInclusive && writeIndexName == readIndexName &&
                                    areEquivalentSimpleExprs(*writeStartExpr, *readStartExpr) &&
                                    areEquivalentSimpleExprs(*writeBoundExpr, *readBoundExpr))
                                {
                                    const auto *pushCallCandidate = matchSingleSimpleMethodCall(*writeLoop->body, 1);
                                    const auto *pushCall = pushCallCandidate != nullptr && inferStructMethodRoleFromCallSite(layout, *pushCallCandidate) == InferredStructMethodRole::AppendOne
                                                               ? pushCallCandidate
                                                               : nullptr;
                                    const auto *pushValueVar = pushCall != nullptr ? dynamic_cast<const ast::VariableExpr *>(stripParenExpr(*pushCall->arguments[0])) : nullptr;
                                    std::string accumulatorName;
                                    const ast::Expr *readArrayExpr = nullptr;
                                    std::string readBodyIndexName;
                                    const bool matchesReadback = matchSimpleAccumulatorArrayRead(*readLoop->body, accumulatorName, readArrayExpr, readBodyIndexName) &&
                                                                 accumulatorName == sumDecl->name &&
                                                                 readBodyIndexName == readIndexName;
                                    const bool matchesReadbackStorage =
                                        pushCall != nullptr && matchesReadback && readArrayExpr != nullptr &&
                                        matchesIndexedStorageAccessExpr(*readArrayExpr, *pushCall->object, layout);
                                    if (pushCall != nullptr && pushValueVar != nullptr && pushValueVar->name == writeIndexName && matchesReadbackStorage &&
                                        areEquivalentAddressableExprs(*pushCall->object, *reserveCall->object))
                                    {
                                        if (!sumDecl->initializer || !isZeroLiteralExpr(sumDecl->initializer.get()))
                                            return false;

                                        const auto sumStorageType = sumDecl->type.kind == core::BuiltinTypeKind::Unknown
                                                                        ? core::TypeRef{core::BuiltinTypeKind::UInt, ""}
                                                                        : sumDecl->type;
                                        auto elementType = storageType.pointeeType();
                                        auto *elementLLVMType = toLLVMType(elementType);
                                        auto *sumScalarType = toLLVMType(sumStorageType);
                                        if (!elementLLVMType->isIntegerTy() || !sumScalarType->isIntegerTy())
                                            return false;

                                        emitStatement(*vectorDecl);
                                        emitStatement(*block.statements[statementIndex + 1]);
                                        emitStatement(*sumDecl);

                                        auto *sumAlloca = lookupLocal(sumDecl->name, sumDecl->location);
                                        auto *objectPtr = emitObjectPointer(*pushCall->object);
                                        auto *sizePtr = builder_->CreateStructGEP(layout.type, objectPtr, static_cast<unsigned>(layout.fieldIndices.at(sizeField)), "fused.struct.size.ptr");
                                        auto *dataFieldPtr = builder_->CreateStructGEP(layout.type, objectPtr, static_cast<unsigned>(layout.fieldIndices.at(storageField)), "fused.struct.data.ptr");

                                        auto *currentSizeRaw = builder_->CreateLoad(toLLVMType(sizeType), sizePtr, "fused.struct.size.raw");
                                        auto *currentSize = builder_->CreateIntCast(currentSizeRaw, llvm::Type::getInt64Ty(context_), !sizeType.isUInt(), "fused.struct.size.i64");

                                        auto *startValue = builder_->CreateIntCast(
                                            emitExpr(*writeStartExpr),
                                            llvm::Type::getInt64Ty(context_),
                                            !writeStartExpr->inferredType.isUInt(),
                                            "fused.struct.start");
                                        auto *boundValue = builder_->CreateIntCast(
                                            emitExpr(*writeBoundExpr),
                                            llvm::Type::getInt64Ty(context_),
                                            !writeBoundExpr->inferredType.isUInt(),
                                            "fused.struct.bound");

                                        const bool unsignedTripCount = writeStartExpr->inferredType.isUInt() || writeBoundExpr->inferredType.isUInt();
                                        auto *zero64 = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0);
                                        auto *one64 = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1);
                                        llvm::Value *canIterate = nullptr;
                                        if (unsignedTripCount)
                                        {
                                            canIterate = writeInclusive
                                                             ? builder_->CreateICmpUGE(boundValue, startValue, "fused.struct.can.iterate")
                                                             : builder_->CreateICmpUGT(boundValue, startValue, "fused.struct.can.iterate");
                                        }
                                        else
                                        {
                                            canIterate = writeInclusive
                                                             ? builder_->CreateICmpSGE(boundValue, startValue, "fused.struct.can.iterate")
                                                             : builder_->CreateICmpSGT(boundValue, startValue, "fused.struct.can.iterate");
                                        }

                                        auto *rawTripCount = unsignedTripCount
                                            ? builder_->CreateNUWSub(boundValue, startValue, "fused.struct.trip.raw")
                                            : builder_->CreateNSWSub(boundValue, startValue, "fused.struct.trip.raw");
                                        if (writeInclusive)
                                            rawTripCount = unsignedTripCount
                                                ? builder_->CreateNUWAdd(rawTripCount, one64, "fused.struct.trip.raw.inc")
                                                : builder_->CreateNSWAdd(rawTripCount, one64, "fused.struct.trip.raw.inc");
                                        auto *tripCount = builder_->CreateSelect(canIterate, rawTripCount, zero64, "fused.struct.trip");
                                        // OPTIMIZATION: NUW: currentSize >= 0 and tripCount >= 0 so
                                        // their sum cannot wrap unsigned.
                                        auto *minCapacity = builder_->CreateNUWAdd(currentSize, tripCount, "fused.struct.min.cap");

                                        const core::TypeRef reserveArgSourceType = (unsignedTripCount || sizeType.isUInt())
                                                                                       ? core::TypeRef{core::BuiltinTypeKind::UInt, ""}
                                                                                       : core::TypeRef{core::BuiltinTypeKind::Long, ""};
                                        if (reserveDecl != nullptr && !reserveDecl->isStatic && reserveDecl->parameters.size() == 1)
                                        {
                                            auto *reserveCallee = functions_.at(mangleMethodName(vectorDecl->type.name, reserveDecl->name, reserveDecl->parameters));
                                            std::vector<llvm::Value *> reserveArgs;
                                            reserveArgs.push_back(objectPtr);
                                            reserveArgs.push_back(castValue(minCapacity, reserveArgSourceType, reserveDecl->parameters[0].type));
                                            builder_->CreateCall(reserveCallee, reserveArgs);
                                        }
                                        else if (reserveFreeLogicalName.has_value() && functions_.contains(*reserveFreeLogicalName) && functionParameterTypes_.contains(*reserveFreeLogicalName))
                                        {
                                            const auto &reserveParams = functionParameterTypes_.at(*reserveFreeLogicalName);
                                            if (reserveParams.size() >= 2)
                                            {
                                                std::vector<llvm::Value *> reserveArgs;
                                                reserveArgs.push_back(objectPtr);
                                                reserveArgs.push_back(castValue(minCapacity, reserveArgSourceType, reserveParams[1]));
                                                builder_->CreateCall(functions_.at(*reserveFreeLogicalName), reserveArgs);
                                            }
                                        }

                                        llvm::Value *rawBase = builder_->CreateLoad(toLLVMType(storageType), dataFieldPtr, "fused.struct.data.raw");
                                        rawBase = emitAssumeAlignedPtr(*builder_, *module_, context_, rawBase, 64, "fused.struct.data.assume");
                                        auto *typedBase = emitArrayTypedData(*builder_, rawBase, elementLLVMType);
                                        auto *startPtr = builder_->CreateInBoundsGEP(elementLLVMType, typedBase, currentSize, "fused.struct.start.ptr");
                                        auto *initialSumScalar = builder_->CreateLoad(sumScalarType, sumAlloca, sumDecl->name + ".fused.struct.init");
                                        const core::TypeRef sizeSourceType = sizeType.isUInt()
                                                                                 ? core::TypeRef{core::BuiltinTypeKind::UInt, ""}
                                                                                 : core::TypeRef{core::BuiltinTypeKind::Long, ""};
                                        const bool vectorDeadAfterRead = [&]() -> bool
                                        {
                                            for (std::size_t laterIndex = statementIndex + 5; laterIndex < block.statements.size(); ++laterIndex)
                                                if (stmtMentionsVariable(*block.statements[laterIndex], vectorDecl->name))
                                                    return false;
                                            return true;
                                        }();
                                        const bool allowStoreElision =
                                            vectorDeadAfterRead &&
                                            sumScalarType->isIntegerTy(64) &&
                                            elementLLVMType->isIntegerTy() &&
                                            elementLLVMType->getIntegerBitWidth() <= 32;

                                        emitFusedLinearFillAndSum(
                                            startPtr,
                                            elementLLVMType,
                                            sumScalarType,
                                            tripCount,
                                            startValue,
                                            unsignedTripCount,
                                            initialSumScalar,
                                            [&](llvm::Value *finalCount)
                                            {
                                                auto *finalSize = builder_->CreateNUWAdd(currentSize, finalCount, "fused.struct.size.final");
                                                auto *castedFinalSize = castValue(finalSize, sizeSourceType, sizeType);
                                                builder_->CreateStore(castedFinalSize, sizePtr);
                                            },
                                            sumAlloca,
                                            "fused.struct",
                                            !allowStoreElision);

                                        statementIndex += 4;
                                        return true;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        if (statementIndex + 3 >= block.statements.size())
            return false;

        const auto *arrayDecl = dynamic_cast<const ast::VariableDeclStmt *>(block.statements[statementIndex].get());
        const auto *writeLoop = dynamic_cast<const ast::ForStmt *>(block.statements[statementIndex + 1].get());
        const auto *sumDecl = dynamic_cast<const ast::VariableDeclStmt *>(block.statements[statementIndex + 2].get());
        const auto *readLoop = dynamic_cast<const ast::ForStmt *>(block.statements[statementIndex + 3].get());
        if (arrayDecl == nullptr || writeLoop == nullptr || sumDecl == nullptr || readLoop == nullptr)
            return false;

        if (!arrayDecl->type.isArray())
            return false;
        const auto *arrayInit = dynamic_cast<const ast::ArrayLiteralExpr *>(arrayDecl->initializer.get());
        if (arrayInit == nullptr || !arrayInit->elements.empty())
            return false;

        std::string writeIndexName;
        const ast::Expr *writeStartExpr = nullptr;
        const ast::Expr *writeBoundExpr = nullptr;
        bool writeInclusive = false;
        if (!matchCanonicalAscendingForLoop(*writeLoop, writeIndexName, writeStartExpr, writeBoundExpr, writeInclusive))
            return false;

        std::string readIndexName;
        const ast::Expr *readStartExpr = nullptr;
        const ast::Expr *readBoundExpr = nullptr;
        bool readInclusive = false;
        if (!matchCanonicalAscendingForLoop(*readLoop, readIndexName, readStartExpr, readBoundExpr, readInclusive))
            return false;

        if (writeInclusive != readInclusive || writeIndexName != readIndexName)
            return false;
        if (!areEquivalentSimpleExprs(*writeStartExpr, *readStartExpr) || !areEquivalentSimpleExprs(*writeBoundExpr, *readBoundExpr))
            return false;

        const auto *pushExpr = matchSingleSimpleAppendPush(*writeLoop->body);
        if (pushExpr == nullptr)
            return false;
        const auto *pushArrayVar = dynamic_cast<const ast::VariableExpr *>(stripParenExpr(*pushExpr->array));
        const auto *pushValueVar = dynamic_cast<const ast::VariableExpr *>(stripParenExpr(*pushExpr->value));
        if (pushArrayVar == nullptr || pushValueVar == nullptr)
            return false;
        if (pushArrayVar->name != arrayDecl->name || pushValueVar->name != writeIndexName)
            return false;

        if (!sumDecl->initializer || !isZeroLiteralExpr(sumDecl->initializer.get()))
            return false;
        const auto sumStorageType = sumDecl->type.kind == core::BuiltinTypeKind::Unknown
                                        ? core::TypeRef{core::BuiltinTypeKind::UInt, ""}
                                        : sumDecl->type;
        if (!sumStorageType.isNumeric())
            return false;

        std::string accumulatorName;
        const ast::Expr *readArrayExpr = nullptr;
        std::string readBodyIndexName;
        if (!matchSimpleAccumulatorArrayRead(*readLoop->body, accumulatorName, readArrayExpr, readBodyIndexName))
            return false;
        if (accumulatorName != sumDecl->name || readBodyIndexName != readIndexName)
            return false;
        if (!areEquivalentAddressableExprs(*pushExpr->array, *readArrayExpr))
            return false;

        const auto arrayType = arrayDecl->type;
        const auto elementType = arrayType.arrayElementType();
        auto *elementLLVMType = toLLVMType(elementType);
        auto *sumScalarType = toLLVMType(sumStorageType);
        if (!elementLLVMType->isIntegerTy() || !sumScalarType->isIntegerTy())
            return false;

        emitStatement(*arrayDecl);
        emitStatement(*sumDecl);

        auto *arrayAddress = lookupLocal(arrayDecl->name, arrayDecl->location);
        auto *sumAlloca = lookupLocal(sumDecl->name, sumDecl->location);

        auto *startValue = builder_->CreateIntCast(
            emitExpr(*writeStartExpr),
            llvm::Type::getInt64Ty(context_),
            !writeStartExpr->inferredType.isUInt(),
            "fused.start");
        auto *boundValue = builder_->CreateIntCast(
            emitExpr(*writeBoundExpr),
            llvm::Type::getInt64Ty(context_),
            !writeBoundExpr->inferredType.isUInt(),
            "fused.bound");

        const bool unsignedTripCount = writeStartExpr->inferredType.isUInt() || writeBoundExpr->inferredType.isUInt();
        auto *zero64 = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0);
        auto *one64 = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1);

        llvm::Value *canIterate = nullptr;
        if (unsignedTripCount)
        {
            canIterate = writeInclusive
                             ? builder_->CreateICmpUGE(boundValue, startValue, "fused.can.iterate")
                             : builder_->CreateICmpUGT(boundValue, startValue, "fused.can.iterate");
        }
        else
        {
            canIterate = writeInclusive
                             ? builder_->CreateICmpSGE(boundValue, startValue, "fused.can.iterate")
                             : builder_->CreateICmpSGT(boundValue, startValue, "fused.can.iterate");
        }

        // OPTIMIZATION: emit NUW (unsigned) or NSW (signed) on the trip-count
        // arithmetic.  The canIterate guard above proves that bound >= start,
        // so (bound - start) is non-negative and cannot wrap in either sense.
        // With these flags SCEV computes an exact trip count, which the
        // vectorizer uses to calculate the vector/scalar split without emitting
        // a runtime overflow check.
        auto *rawTripCount = unsignedTripCount
            ? builder_->CreateNUWSub(boundValue, startValue, "fused.trip.raw")
            : builder_->CreateNSWSub(boundValue, startValue, "fused.trip.raw");
        if (writeInclusive)
            rawTripCount = unsignedTripCount
                ? builder_->CreateNUWAdd(rawTripCount, one64, "fused.trip.raw.inc")
                : builder_->CreateNSWAdd(rawTripCount, one64, "fused.trip.raw.inc");
        auto *tripCount = builder_->CreateSelect(canIterate, rawTripCount, zero64, "fused.trip");

        auto *dataPtr = ensureMutableArrayStorage(arrayAddress, arrayType, tripCount);
        dataPtr = emitAssumeAlignedPtr(*builder_, *module_, context_, dataPtr, 64, "fused.data.assume");
        auto *typedBase = emitArrayTypedData(*builder_, dataPtr, elementLLVMType);
        auto *initialSumScalar = builder_->CreateLoad(sumScalarType, sumAlloca, sumDecl->name + ".fused.init");

        const std::uint64_t kLaneCount = elementLLVMType->isIntegerTy(32) && sumScalarType->isIntegerTy(32) ? 8ULL : 4ULL;
        constexpr std::uint64_t kUnrollCount = 4;
        const std::uint64_t kStepCount = kLaneCount * kUnrollCount;
        auto *stepValue = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), kStepCount);
        auto *vectorRemainder = builder_->CreateURem(tripCount, stepValue, "fused.vec.rem");
        auto *vectorTripCount = builder_->CreateNUWSub(tripCount, vectorRemainder, "fused.vec.count");
        auto *hasVectorWork = builder_->CreateICmpUGE(vectorTripCount, stepValue, "fused.has.vec");

        auto *preheaderBlock = builder_->GetInsertBlock();
        auto *vectorLoopBlock = llvm::BasicBlock::Create(context_, "fused.vec.loop", currentFunction_);
        auto *vectorExitBlock = llvm::BasicBlock::Create(context_, "fused.vec.exit", currentFunction_);
        auto *scalarHeaderBlock = llvm::BasicBlock::Create(context_, "fused.scalar.header", currentFunction_);
        auto *scalarBodyBlock = llvm::BasicBlock::Create(context_, "fused.scalar.body", currentFunction_);
        auto *doneBlock = llvm::BasicBlock::Create(context_, "fused.done", currentFunction_);
        builder_->CreateCondBr(hasVectorWork, vectorLoopBlock, scalarHeaderBlock);

        auto buildSequentialVector = [&](llvm::IRBuilder<> &builder, llvm::Type *vectorScalarType, llvm::Value *baseScalar, std::uint64_t startOffset, const std::string &name) -> llvm::Value *
        {
            auto *vectorType = llvm::FixedVectorType::get(vectorScalarType, static_cast<unsigned>(kLaneCount));

            llvm::Value *baseCast = baseScalar;
            if (vectorScalarType->isIntegerTy(32))
                baseCast = builder.CreateTrunc(baseScalar, vectorScalarType, name + ".base32");
            else if (vectorScalarType != llvm::Type::getInt64Ty(context_))
                baseCast = builder.CreateIntCast(baseScalar, vectorScalarType, !unsignedTripCount, name + ".base.cast");

            auto *poisonVector = llvm::PoisonValue::get(vectorType);
            auto *seed = builder.CreateInsertElement(poisonVector, baseCast, builder.getInt32(0), name + ".seed");
            llvm::SmallVector<int, 8> zeroMask(static_cast<std::size_t>(kLaneCount), 0);
            auto *splat = builder.CreateShuffleVector(seed, poisonVector, zeroMask, name + ".splat");

            llvm::SmallVector<llvm::Constant *, 8> offsetElements;
            offsetElements.reserve(static_cast<std::size_t>(kLaneCount));
            for (std::uint64_t lane = 0; lane < kLaneCount; ++lane)
                offsetElements.push_back(llvm::ConstantInt::get(vectorScalarType, startOffset + lane));
            auto *offsets = llvm::ConstantVector::get(offsetElements);
            return builder.CreateAdd(splat, offsets, name);
        };

        auto reduceAccumVector = [&](llvm::IRBuilder<> &builder, llvm::Value *vectorValue, const std::string &name) -> llvm::Value *
        {
            auto callee = llvm::Intrinsic::getOrInsertDeclaration(module_.get(), llvm::Intrinsic::vector_reduce_add, {vectorValue->getType()});
            return builder.CreateCall(callee, {vectorValue}, name + ".sum");
        };

        auto *accVectorType = llvm::FixedVectorType::get(sumScalarType, static_cast<unsigned>(kLaneCount));
        auto *accZeroVector = llvm::Constant::getNullValue(accVectorType);

        builder_->SetInsertPoint(vectorLoopBlock);
        auto *ptrPhi = builder_->CreatePHI(typedBase->getType(), 2, "fused.ptr");
        auto *indexPhi = builder_->CreatePHI(llvm::Type::getInt64Ty(context_), 2, "fused.index");
        auto *baseValuePhi = builder_->CreatePHI(llvm::Type::getInt64Ty(context_), 2, "fused.base");
        auto *acc0Phi = builder_->CreatePHI(accVectorType, 2, "fused.acc0");
        auto *acc1Phi = builder_->CreatePHI(accVectorType, 2, "fused.acc1");
        auto *acc2Phi = builder_->CreatePHI(accVectorType, 2, "fused.acc2");
        auto *acc3Phi = builder_->CreatePHI(accVectorType, 2, "fused.acc3");
        ptrPhi->addIncoming(typedBase, preheaderBlock);
        indexPhi->addIncoming(zero64, preheaderBlock);
        baseValuePhi->addIncoming(startValue, preheaderBlock);
        acc0Phi->addIncoming(accZeroVector, preheaderBlock);
        acc1Phi->addIncoming(accZeroVector, preheaderBlock);
        acc2Phi->addIncoming(accZeroVector, preheaderBlock);
        acc3Phi->addIncoming(accZeroVector, preheaderBlock);

        auto *storeV0 = buildSequentialVector(*builder_, elementLLVMType, baseValuePhi, 0, "fused.store.v0");
        auto *storeV1 = buildSequentialVector(*builder_, elementLLVMType, baseValuePhi, kLaneCount, "fused.store.v1");
        auto *storeV2 = buildSequentialVector(*builder_, elementLLVMType, baseValuePhi, kLaneCount * 2, "fused.store.v2");
        auto *storeV3 = buildSequentialVector(*builder_, elementLLVMType, baseValuePhi, kLaneCount * 3, "fused.store.v3");
        auto *sumV0 = buildSequentialVector(*builder_, sumScalarType, baseValuePhi, 0, "fused.sum.v0");
        auto *sumV1 = buildSequentialVector(*builder_, sumScalarType, baseValuePhi, kLaneCount, "fused.sum.v1");
        auto *sumV2 = buildSequentialVector(*builder_, sumScalarType, baseValuePhi, kLaneCount * 2, "fused.sum.v2");
        auto *sumV3 = buildSequentialVector(*builder_, sumScalarType, baseValuePhi, kLaneCount * 3, "fused.sum.v3");

        const auto vectorByteWidth = std::max<std::uint64_t>(16, std::min<std::uint64_t>(64, (module_->getDataLayout().getTypeAllocSize(elementLLVMType) * kLaneCount)));
        const auto vectorStoreAlign = llvm::Align(vectorByteWidth);
        auto *nontemporalNode = llvm::MDNode::get(context_, llvm::ConstantAsMetadata::get(llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 1)));
        auto *store0 = builder_->CreateAlignedStore(storeV0, ptrPhi, vectorStoreAlign);
        store0->setMetadata(llvm::LLVMContext::MD_nontemporal, nontemporalNode);
        auto *ptr1 = builder_->CreateInBoundsGEP(elementLLVMType, ptrPhi, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), kLaneCount), "fused.ptr1");
        auto *store1 = builder_->CreateAlignedStore(storeV1, ptr1, vectorStoreAlign);
        store1->setMetadata(llvm::LLVMContext::MD_nontemporal, nontemporalNode);
        auto *ptr2 = builder_->CreateInBoundsGEP(elementLLVMType, ptrPhi, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), kLaneCount * 2), "fused.ptr2");
        auto *store2 = builder_->CreateAlignedStore(storeV2, ptr2, vectorStoreAlign);
        store2->setMetadata(llvm::LLVMContext::MD_nontemporal, nontemporalNode);
        auto *ptr3 = builder_->CreateInBoundsGEP(elementLLVMType, ptrPhi, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), kLaneCount * 3), "fused.ptr3");
        auto *store3 = builder_->CreateAlignedStore(storeV3, ptr3, vectorStoreAlign);
        store3->setMetadata(llvm::LLVMContext::MD_nontemporal, nontemporalNode);

        auto *acc0Next = unsignedTripCount ? builder_->CreateNUWAdd(acc0Phi, sumV0, "fused.acc0.next") : builder_->CreateNSWAdd(acc0Phi, sumV0, "fused.acc0.next");
        auto *acc1Next = unsignedTripCount ? builder_->CreateNUWAdd(acc1Phi, sumV1, "fused.acc1.next") : builder_->CreateNSWAdd(acc1Phi, sumV1, "fused.acc1.next");
        auto *acc2Next = unsignedTripCount ? builder_->CreateNUWAdd(acc2Phi, sumV2, "fused.acc2.next") : builder_->CreateNSWAdd(acc2Phi, sumV2, "fused.acc2.next");
        auto *acc3Next = unsignedTripCount ? builder_->CreateNUWAdd(acc3Phi, sumV3, "fused.acc3.next") : builder_->CreateNSWAdd(acc3Phi, sumV3, "fused.acc3.next");
        auto *nextPtr = builder_->CreateInBoundsGEP(elementLLVMType, ptrPhi, stepValue, "fused.ptr.next");
        auto *nextIndex = builder_->CreateNUWAdd(indexPhi, stepValue, "fused.index.next");
        auto *nextBaseValue = builder_->CreateNUWAdd(baseValuePhi, stepValue, "fused.base.next");
        auto *vectorContinue = builder_->CreateICmpULT(nextIndex, vectorTripCount, "fused.vec.continue");
        builder_->CreateCondBr(vectorContinue, vectorLoopBlock, vectorExitBlock);
        ptrPhi->addIncoming(nextPtr, vectorLoopBlock);
        indexPhi->addIncoming(nextIndex, vectorLoopBlock);
        baseValuePhi->addIncoming(nextBaseValue, vectorLoopBlock);
        acc0Phi->addIncoming(acc0Next, vectorLoopBlock);
        acc1Phi->addIncoming(acc1Next, vectorLoopBlock);
        acc2Phi->addIncoming(acc2Next, vectorLoopBlock);
        acc3Phi->addIncoming(acc3Next, vectorLoopBlock);

        builder_->SetInsertPoint(vectorExitBlock);
        auto *vecAcc = unsignedTripCount
            ? builder_->CreateNUWAdd(
                  builder_->CreateNUWAdd(acc0Next, acc1Next, "fused.acc01"),
                  builder_->CreateNUWAdd(acc2Next, acc3Next, "fused.acc23"),
                  "fused.acc.vec")
            : builder_->CreateNSWAdd(
                  builder_->CreateNSWAdd(acc0Next, acc1Next, "fused.acc01"),
                  builder_->CreateNSWAdd(acc2Next, acc3Next, "fused.acc23"),
                  "fused.acc.vec");
        auto *vectorPartialSum = reduceAccumVector(*builder_, vecAcc, "fused.acc.reduce");
        auto *vectorSeedSum = unsignedTripCount
            ? builder_->CreateNUWAdd(initialSumScalar, vectorPartialSum, "fused.scalar.seed")
            : builder_->CreateNSWAdd(initialSumScalar, vectorPartialSum, "fused.scalar.seed");
        builder_->CreateBr(scalarHeaderBlock);

        builder_->SetInsertPoint(scalarHeaderBlock);
        auto *scalarPtrPhi = builder_->CreatePHI(typedBase->getType(), 3, "fused.scalar.ptr");
        auto *scalarIndexPhi = builder_->CreatePHI(llvm::Type::getInt64Ty(context_), 3, "fused.scalar.index");
        auto *scalarBasePhi = builder_->CreatePHI(llvm::Type::getInt64Ty(context_), 3, "fused.scalar.base");
        auto *scalarSumPhi = builder_->CreatePHI(sumScalarType, 3, "fused.scalar.sum");
        scalarPtrPhi->addIncoming(typedBase, preheaderBlock);
        scalarIndexPhi->addIncoming(zero64, preheaderBlock);
        scalarBasePhi->addIncoming(startValue, preheaderBlock);
        scalarSumPhi->addIncoming(initialSumScalar, preheaderBlock);
        scalarPtrPhi->addIncoming(nextPtr, vectorExitBlock);
        scalarIndexPhi->addIncoming(nextIndex, vectorExitBlock);
        scalarBasePhi->addIncoming(nextBaseValue, vectorExitBlock);
        scalarSumPhi->addIncoming(vectorSeedSum, vectorExitBlock);

        auto *scalarDone = builder_->CreateICmpUGE(scalarIndexPhi, tripCount, "fused.scalar.done");
        builder_->CreateCondBr(scalarDone, doneBlock, scalarBodyBlock);

        builder_->SetInsertPoint(scalarBodyBlock);
        llvm::Value *scalarStoreValue = scalarBasePhi;
        if (elementLLVMType->isIntegerTy(32))
            scalarStoreValue = builder_->CreateTrunc(scalarBasePhi, elementLLVMType, "fused.scalar.store32");
        else if (elementLLVMType != llvm::Type::getInt64Ty(context_))
            scalarStoreValue = builder_->CreateIntCast(scalarBasePhi, elementLLVMType, !unsignedTripCount, "fused.scalar.store.cast");
        const auto scalarStoreAlign = llvm::Align(std::max<std::uint64_t>(4, module_->getDataLayout().getABITypeAlign(elementLLVMType).value()));
        builder_->CreateAlignedStore(scalarStoreValue, scalarPtrPhi, scalarStoreAlign);

        llvm::Value *scalarAddValue = scalarBasePhi;
        if (sumScalarType->isIntegerTy(32))
            scalarAddValue = builder_->CreateTrunc(scalarBasePhi, sumScalarType, "fused.scalar.sum32");
        else if (sumScalarType != llvm::Type::getInt64Ty(context_))
            scalarAddValue = builder_->CreateIntCast(scalarBasePhi, sumScalarType, !unsignedTripCount, "fused.scalar.sum.cast");
        auto *nextScalarPtr = builder_->CreateInBoundsGEP(elementLLVMType, scalarPtrPhi, one64, "fused.scalar.ptr.next");
        auto *nextScalarIndex = builder_->CreateNUWAdd(scalarIndexPhi, one64, "fused.scalar.index.next");
        auto *nextScalarBase = builder_->CreateNUWAdd(scalarBasePhi, one64, "fused.scalar.base.next");
        auto *nextScalarSum = unsignedTripCount
            ? builder_->CreateNUWAdd(scalarSumPhi, scalarAddValue, "fused.scalar.sum.next")
            : builder_->CreateNSWAdd(scalarSumPhi, scalarAddValue, "fused.scalar.sum.next");
        builder_->CreateBr(scalarHeaderBlock);
        scalarPtrPhi->addIncoming(nextScalarPtr, scalarBodyBlock);
        scalarIndexPhi->addIncoming(nextScalarIndex, scalarBodyBlock);
        scalarBasePhi->addIncoming(nextScalarBase, scalarBodyBlock);
        scalarSumPhi->addIncoming(nextScalarSum, scalarBodyBlock);

        builder_->SetInsertPoint(doneBlock);
        builder_->CreateStore(scalarSumPhi, sumAlloca);
        storeArraySizeValue(arrayAddress, tripCount);

        statementIndex += 3;
        return true;
    }

    void CodeGenerator::emitStatement(const ast::Stmt &stmt)
    {
        const auto debugLocationGuard = llvm::make_scope_exit([this, previous = currentDebugLocation()]() { restoreDebugLocation(previous); });
        applyDebugLocation(stmt.location);

        auto emitContiguousBasePointerForTransfer = [&](const ast::Expr &baseExpr,
                                                        const core::TypeRef &baseType) -> llvm::Value *
        {
            if (baseType.isPointer())
                return emitExpr(baseExpr);
            if (baseType.isArray())
            {
                auto *arrayAddress = emitAddressOf(baseExpr);
                return emitArrayDataPointer(arrayAddress, baseType);
            }
            return nullptr;
        };

        auto tryEmitCanonicalIndexedCopyTransfer = [&](const ast::BlockStmt &body,
                                                       std::size_t bodyStatementCount,
                                                       const std::string &loopIndexName,
                                                       llvm::Value *startValue,
                                                       llvm::Value *boundValue,
                                                       bool loopBoundInclusive,
                                                       bool unsignedTripCount,
                                                       const std::string &prefix) -> bool
        {
            const auto copyMatch = matchSimpleIndexedCopyLoopPrefix(body, bodyStatementCount, loopIndexName);
            if (!copyMatch.has_value())
                return false;

            auto *zero64 = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0);
            auto *one64 = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1);

            llvm::Value *canIterate = nullptr;
            if (unsignedTripCount)
            {
                canIterate = loopBoundInclusive
                                 ? builder_->CreateICmpUGE(boundValue, startValue, prefix + ".can.iterate")
                                 : builder_->CreateICmpUGT(boundValue, startValue, prefix + ".can.iterate");
            }
            else
            {
                canIterate = loopBoundInclusive
                                 ? builder_->CreateICmpSGE(boundValue, startValue, prefix + ".can.iterate")
                                 : builder_->CreateICmpSGT(boundValue, startValue, prefix + ".can.iterate");
            }

            auto *rawTripCount = unsignedTripCount
                ? builder_->CreateNUWSub(boundValue, startValue, prefix + ".trip.raw")
                : builder_->CreateNSWSub(boundValue, startValue, prefix + ".trip.raw");
            if (loopBoundInclusive)
                rawTripCount = unsignedTripCount
                    ? builder_->CreateNUWAdd(rawTripCount, one64, prefix + ".trip.raw.inc")
                    : builder_->CreateNSWAdd(rawTripCount, one64, prefix + ".trip.raw.inc");
            auto *tripCount = builder_->CreateSelect(canIterate, rawTripCount, zero64, prefix + ".trip");

            auto *destinationBase = emitContiguousBasePointerForTransfer(*copyMatch->destinationBase, copyMatch->destinationType);
            auto *sourceBase = emitContiguousBasePointerForTransfer(*copyMatch->sourceBase, copyMatch->sourceType);
            if (destinationBase == nullptr || sourceBase == nullptr)
                return false;

            auto *elementLLVMType = toLLVMType(copyMatch->elementType);
            auto *typedDestinationBase = emitArrayTypedData(*builder_, destinationBase, elementLLVMType);
            auto *typedSourceBase = emitArrayTypedData(*builder_, sourceBase, elementLLVMType);
            auto *destinationStartPtr = builder_->CreateInBoundsGEP(elementLLVMType, typedDestinationBase, startValue, prefix + ".dst.start");
            auto *sourceStartPtr = builder_->CreateInBoundsGEP(elementLLVMType, typedSourceBase, startValue, prefix + ".src.start");
            const auto elementSize = static_cast<std::uint64_t>(module_->getDataLayout().getTypeAllocSize(elementLLVMType));
            auto *copyBytes = builder_->CreateMul(tripCount,
                                                  llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), elementSize),
                                                  prefix + ".bytes");
            auto *shouldCopy = builder_->CreateICmpNE(copyBytes, zero64, prefix + ".active");
            auto *copyBlock = llvm::BasicBlock::Create(context_, prefix + ".memmove", currentFunction_);
            auto *doneBlock = llvm::BasicBlock::Create(context_, prefix + ".done", currentFunction_);
            builder_->CreateCondBr(shouldCopy, copyBlock, doneBlock);

            builder_->SetInsertPoint(copyBlock);
            auto dstFacts = internal::derivePointerFactsFromValue(module_->getDataLayout(), destinationStartPtr, elementLLVMType);
            auto srcFacts = internal::derivePointerFactsFromValue(module_->getDataLayout(), sourceStartPtr, elementLLVMType);
            dstFacts = internal::strengthenTransferFacts(module_->getDataLayout(),
                                                         dstFacts,
                                                         elementLLVMType,
                                                         dstFacts.internal || dstFacts.owned,
                                                         16,
                                                         64);
            srcFacts = internal::strengthenTransferFacts(module_->getDataLayout(),
                                                         srcFacts,
                                                         elementLLVMType,
                                                         srcFacts.internal || srcFacts.owned,
                                                         16,
                                                         64);
            if (!dstFacts.align)
                dstFacts.align = internal::abiAlignmentForType(module_->getDataLayout(), elementLLVMType);
            if (!srcFacts.align)
                srcFacts.align = internal::abiAlignmentForType(module_->getDataLayout(), elementLLVMType);
            internal::emitByteTransfer(*builder_,
                                       *module_,
                                       context_,
                                       destinationStartPtr,
                                       dstFacts,
                                       sourceStartPtr,
                                       srcFacts,
                                       copyBytes,
                                       internal::ByteTransferSemantics::MayOverlap,
                                       prefix);
            builder_->CreateBr(doneBlock);

            builder_->SetInsertPoint(doneBlock);
            return true;
        };

        auto emitCanonicalWrapperLoop = [&](const ast::BlockStmt &body,
                                            std::size_t bodyStatementCount,
                                            const std::string &loopIndexName,
                                            const ast::Expr &loopBoundExpr,
                                            bool loopBoundInclusive,
                                            bool checkConditionBeforeBody) -> bool
        {
            auto *canonicalIndexAlloca = lookupLocal(loopIndexName, stmt.location);
            if (canonicalIndexAlloca == nullptr)
                return false;

            const auto canonicalIndexType = lookupLocalType(loopIndexName, stmt.location);
            const bool bodyWritesIndex = [&]() -> bool
            {
                for (std::size_t i = 0; i < bodyStatementCount; ++i)
                    if (stmtMayWriteOrTakeAddressOfVariable(*body.statements[i], loopIndexName))
                        return true;
                return false;
            }();

            const bool bodyWritesBound = [&]() -> bool
            {
                const auto *boundVar = dynamic_cast<const ast::VariableExpr *>(stripParenExpr(loopBoundExpr));
                if (boundVar == nullptr)
                    return false;
                for (std::size_t i = 0; i < bodyStatementCount; ++i)
                    if (stmtMayWriteOrTakeAddressOfVariable(*body.statements[i], boundVar->name))
                        return true;
                return false;
            }();

            const bool useSSAIndexFastPath = checkConditionBeforeBody && !bodyWritesIndex;
            const bool canonicalUnsignedCompare = canonicalIndexType.isUInt() || loopBoundExpr.inferredType.isUInt();
            const bool canonicalStepNUW = canMarkLoopStepNUW(canonicalUnsignedCompare, loopBoundInclusive, canonicalIndexType, nullptr, &loopBoundExpr);
            const bool canonicalStepNSW = canMarkLoopStepNSW(canonicalUnsignedCompare, loopBoundInclusive);
            auto *loopPreheaderBlock = builder_->GetInsertBlock();

            auto *canonicalInitialValue = builder_->CreateLoad(toLLVMType(canonicalIndexType), canonicalIndexAlloca, loopIndexName + ".init");
            llvm::Value *canonicalCachedBound = nullptr;
            if (dynamic_cast<const ast::IntegerLiteralExpr *>(&loopBoundExpr) != nullptr ||
                (dynamic_cast<const ast::VariableExpr *>(stripParenExpr(loopBoundExpr)) != nullptr && !bodyWritesBound))
            {
                canonicalCachedBound = castValue(emitExpr(loopBoundExpr), loopBoundExpr.inferredType, canonicalIndexType);
            }

            llvm::PHINode *canonicalIndexPhi = nullptr;
            llvm::Value *canonicalCurrentIndexValue = nullptr;

            if (checkConditionBeforeBody)
            {
                auto *copyStartValue = builder_->CreateIntCast(canonicalInitialValue,
                                                               llvm::Type::getInt64Ty(context_),
                                                               !canonicalIndexType.isUInt(),
                                                               loopIndexName + ".copy.start");
                auto *copyBoundSource = canonicalCachedBound != nullptr
                                            ? canonicalCachedBound
                                            : castValue(emitExpr(loopBoundExpr), loopBoundExpr.inferredType, canonicalIndexType);
                auto *copyBoundValue = builder_->CreateIntCast(copyBoundSource,
                                                               llvm::Type::getInt64Ty(context_),
                                                               !canonicalUnsignedCompare,
                                                               loopIndexName + ".copy.bound");
                if (tryEmitCanonicalIndexedCopyTransfer(body,
                                                        bodyStatementCount,
                                                        loopIndexName,
                                                        copyStartValue,
                                                        copyBoundValue,
                                                        loopBoundInclusive,
                                                        canonicalUnsignedCompare,
                                                        "while.copy"))
                    return true;
            }

            auto *conditionBlock = llvm::BasicBlock::Create(context_, checkConditionBeforeBody ? "while.cond" : "do.cond", currentFunction_);
            auto *bodyBlock = llvm::BasicBlock::Create(context_, checkConditionBeforeBody ? "while.body" : "do.body", currentFunction_);
            auto *stepBlock = llvm::BasicBlock::Create(context_, checkConditionBeforeBody ? "while.step" : "do.step", currentFunction_);
            auto *endBlock = llvm::BasicBlock::Create(context_, checkConditionBeforeBody ? "while.end" : "do.end", currentFunction_);

            if (checkConditionBeforeBody)
                builder_->CreateBr(conditionBlock);
            else
                builder_->CreateBr(bodyBlock);

            builder_->SetInsertPoint(conditionBlock);
            if (useSSAIndexFastPath)
            {
                canonicalIndexPhi = builder_->CreatePHI(toLLVMType(canonicalIndexType), 2, loopIndexName + ".iv");
                canonicalIndexPhi->addIncoming(canonicalInitialValue, loopPreheaderBlock);
                canonicalCurrentIndexValue = canonicalIndexPhi;
            }
            else
            {
                canonicalCurrentIndexValue = builder_->CreateLoad(toLLVMType(canonicalIndexType), canonicalIndexAlloca, loopIndexName + ".iv");
            }

            auto *boundValue = canonicalCachedBound != nullptr
                                   ? canonicalCachedBound
                                   : castValue(emitExpr(loopBoundExpr), loopBoundExpr.inferredType, canonicalIndexType);
            llvm::Value *condition = nullptr;
            if (canonicalUnsignedCompare)
                condition = loopBoundInclusive
                                ? builder_->CreateICmpULE(canonicalCurrentIndexValue, boundValue, "wrapper.cond.bool")
                                : builder_->CreateICmpULT(canonicalCurrentIndexValue, boundValue, "wrapper.cond.bool");
            else
                condition = loopBoundInclusive
                                ? builder_->CreateICmpSLE(canonicalCurrentIndexValue, boundValue, "wrapper.cond.bool")
                                : builder_->CreateICmpSLT(canonicalCurrentIndexValue, boundValue, "wrapper.cond.bool");
            builder_->CreateCondBr(condition, bodyBlock, endBlock);

            breakTargets_.push_back(endBlock);
            continueTargets_.push_back(checkConditionBeforeBody ? conditionBlock : conditionBlock);

            builder_->SetInsertPoint(bodyBlock);
            if (useSSAIndexFastPath && canonicalCurrentIndexValue != nullptr)
            {
                pushScalarValueScope();
                setScalarValueOverride(loopIndexName, canonicalCurrentIndexValue);
            }
            pushLocalScope();
            for (std::size_t statementIndex = 0; statementIndex < bodyStatementCount; ++statementIndex)
            {
                if (builder_->GetInsertBlock()->getTerminator() != nullptr)
                    break;
                emitStatement(*body.statements[statementIndex]);
            }
            popLocalScope();
            if (useSSAIndexFastPath && canonicalCurrentIndexValue != nullptr)
                popScalarValueScope();
            if (builder_->GetInsertBlock()->getTerminator() == nullptr)
                builder_->CreateBr(stepBlock);

            builder_->SetInsertPoint(stepBlock);
            llvm::Value *canonicalNextIndexValue = nullptr;
            auto *oneValue = llvm::ConstantInt::get(toLLVMType(canonicalIndexType), 1);
            // OPTIMIZATION: emit nuw (unsigned) or nsw (signed) flag on the
            // induction-variable increment so LLVM IndVarSimplify, LICM and the
            // vectorizer can reason that the counter never wraps.  Without these
            // flags LLVM must conservatively assume overflow is possible, which
            // blocks a family of strength-reduction and widening transforms.
            if (useSSAIndexFastPath && canonicalCurrentIndexValue != nullptr)
            {
                canonicalNextIndexValue = createFlaggedCanonicalStepAdd(*builder_,
                                                                        canonicalCurrentIndexValue,
                                                                        oneValue,
                                                                        canonicalStepNUW,
                                                                        canonicalStepNSW,
                                                                        loopIndexName + ".step.next");
            }
            else
            {
                auto *indexValue = builder_->CreateLoad(toLLVMType(canonicalIndexType), canonicalIndexAlloca, loopIndexName + ".step.load");
                canonicalNextIndexValue = createFlaggedCanonicalStepAdd(*builder_,
                                                                        indexValue,
                                                                        oneValue,
                                                                        canonicalStepNUW,
                                                                        canonicalStepNSW,
                                                                        loopIndexName + ".step.next");
                builder_->CreateStore(canonicalNextIndexValue, canonicalIndexAlloca);
            }
            auto *backedge = builder_->CreateBr(conditionBlock);
            if (useSSAIndexFastPath && canonicalIndexPhi != nullptr && canonicalNextIndexValue != nullptr)
                canonicalIndexPhi->addIncoming(canonicalNextIndexValue, stepBlock);
            attachCanonicalLoopMetadata(context_, backedge);

            continueTargets_.pop_back();
            breakTargets_.pop_back();
            builder_->SetInsertPoint(endBlock);
            return true;
        };

        if (const auto *block = dynamic_cast<const ast::BlockStmt *>(&stmt))
        {
            emitBlock(*block);
            return;
        }
        if (const auto *switchStmt = dynamic_cast<const ast::SwitchStmt *>(&stmt))
        {
            auto *switchEndBlock = llvm::BasicBlock::Create(context_, "switch.end", currentFunction_);
            breakTargets_.push_back(switchEndBlock);
            emitStatement(*switchStmt->lowered);
            if (builder_->GetInsertBlock() != nullptr && builder_->GetInsertBlock()->getTerminator() == nullptr)
                builder_->CreateBr(switchEndBlock);
            breakTargets_.pop_back();
            builder_->SetInsertPoint(switchEndBlock);
            return;
        }
        if (const auto *groupStmt = dynamic_cast<const ast::DeclGroupStmt *>(&stmt))
        {
            for (const auto &sub : groupStmt->statements)
                emitStatement(*sub);
            return;
        }
        if (const auto *matchStmt = dynamic_cast<const ast::MatchStmt *>(&stmt))
        {
            emitStatement(*matchStmt->lowered);
            return;
        }
        if (dynamic_cast<const ast::LocalFunctionDeclStmt *>(&stmt) != nullptr)
        {
            return;
        }
        if (dynamic_cast<const ast::LocalTypeDeclStmt *>(&stmt) != nullptr)
        {
            return;
        }

        if (const auto *variable = dynamic_cast<const ast::VariableDeclStmt *>(&stmt))
        {
            const auto storageType = (variable->type.kind == core::BuiltinTypeKind::Unknown && !variable->type.isPointer())
                                         ? core::TypeRef{core::BuiltinTypeKind::UInt, ""}
                                         : variable->type;
            auto *alloca = createEntryAlloca(currentFunction_, toLLVMType(storageType), variable->name);

            auto emitDynamicArrayDefaultValue = [&](const core::TypeRef &arrayType, const ast::Expr &extentExpr) -> llvm::Value *
            {
                const auto countType = extentExpr.inferredType;
                auto *rawCount = emitExpr(extentExpr);
                auto *i64Type = llvm::Type::getInt64Ty(context_);
                llvm::Value *count64 = nullptr;
                if (countType.isInt() || countType.isLong() || countType.isByte())
                {
                    auto *signedCount = builder_->CreateIntCast(rawCount, i64Type, true);
                    auto *isNegative = builder_->CreateICmpSLT(signedCount, llvm::ConstantInt::get(i64Type, 0));
                    count64 = builder_->CreateSelect(isNegative,
                                                     llvm::ConstantInt::get(i64Type, 0),
                                                     signedCount,
                                                     variable->name + ".array.count");
                }
                else
                {
                    count64 = builder_->CreateIntCast(rawCount, i64Type, false);
                }

                auto elementType = makeArrayElementType(arrayType);
                auto *elementLLVMType = toLLVMType(elementType);
                const auto elementSize = static_cast<std::uint64_t>(module_->getDataLayout().getTypeAllocSize(elementLLVMType));
                auto *ptrType = llvm::PointerType::get(context_, 0);
                auto *nullData = llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrType));
                auto *zero64 = llvm::ConstantInt::get(i64Type, 0);
                auto *ownedValue = llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 1);

                auto *entryBlock = builder_->GetInsertBlock();
                auto *hasElements = builder_->CreateICmpNE(count64, zero64, variable->name + ".array.has_elements");
                auto *allocBlock = llvm::BasicBlock::Create(context_, variable->name + ".array.alloc", currentFunction_);
                auto *contBlock = llvm::BasicBlock::Create(context_, variable->name + ".array.cont", currentFunction_);
                builder_->CreateCondBr(hasElements, allocBlock, contBlock);

                builder_->SetInsertPoint(allocBlock);
                auto *bytes = builder_->CreateMul(count64, llvm::ConstantInt::get(i64Type, elementSize), variable->name + ".array.bytes");
                auto *allocated = emitAlignedAlloc(bytes, variable->name + ".array.default");
                const auto arrayAlign = llvm::Align(std::max<std::uint64_t>(1, std::min<std::uint64_t>(64, module_->getDataLayout().getABITypeAlign(elementLLVMType).value())));
                builder_->CreateMemSet(allocated, llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 0), bytes, arrayAlign);
                auto *allocatedCast = builder_->CreatePointerCast(allocated, ptrType);
                builder_->CreateBr(contBlock);
                auto *allocEndBlock = builder_->GetInsertBlock();

                builder_->SetInsertPoint(contBlock);
                auto *dataPhi = builder_->CreatePHI(ptrType, 2, variable->name + ".array.data");
                dataPhi->addIncoming(nullData, entryBlock);
                dataPhi->addIncoming(allocatedCast, allocEndBlock);

                llvm::Value *result = llvm::UndefValue::get(arrayType_);
                result = builder_->CreateInsertValue(result, dataPhi, {0});
                result = builder_->CreateInsertValue(result, count64, {1});
                result = builder_->CreateInsertValue(result, count64, {2});
                result = builder_->CreateInsertValue(result, ownedValue, {3});
                return result;
            };

            if (variable->initializer)
            {
                llvm::Value *value = nullptr;
                if (storageType.isArray())
                {
                    value = emitValueOrDefault(storageType, variable->initializer.get());
                    if (value == nullptr)
                        core::throwDiagnostic(variable->location, "array variables require either a fixed-size array type or an array literal initializer");
                }
                else if (storageType.isMap())
                {
                    const auto *mapLiteral = dynamic_cast<const ast::MapLiteralExpr *>(variable->initializer.get());
                    if (mapLiteral == nullptr)
                        core::throwDiagnostic(variable->location, "map variables currently require a map literal initializer");
                    value = emitMapLiteralValue(*mapLiteral, storageType);
                }
                else if (storageType.kind == core::BuiltinTypeKind::Class)
                {
                    if (const auto *groupLiteral = dynamic_cast<const ast::ArrayLiteralExpr *>(variable->initializer.get()))
                    {
                        value = emitGroupLiteralValue(*groupLiteral, storageType);
                    }
                    else
                    {
                        value = emitExpr(*variable->initializer);
                        value = castValue(value, variable->initializer->inferredType, storageType);
                    }
                }
                else
                {
                    value = emitExpr(*variable->initializer);
                    value = castValue(value, variable->initializer->inferredType, storageType);
                }
                builder_->CreateStore(value, alloca);
                if (variable->type.kind == core::BuiltinTypeKind::Unknown)
                {
                    if (const auto *indexExpr = dynamic_cast<const ast::IndexExpr *>(variable->initializer.get()))
                    {
                        if (const auto *var = dynamic_cast<const ast::VariableExpr *>(indexExpr->object.get()))
                        {
                            if (std::any_of(localTypeScopes_.rbegin(), localTypeScopes_.rend(), [&](const auto &scope)
                                            { return scope.contains(var->name + "_size") && scope.contains(var->name + "_data"); }))
                            {
                                auto *tagAlloca = createEntryAlloca(currentFunction_, llvm::Type::getInt64Ty(context_), variable->name + "__tag");
                                auto *baseAlloca = lookupLocal(var->name + "_data", variable->location);
                                auto *base = builder_->CreateLoad(llvm::PointerType::get(context_, 0), baseAlloca, var->name + ".data.tagcopybase");
                                llvm::Value *index = emitExpr(*indexExpr->index);
                                index = builder_->CreateIntCast(index, llvm::Type::getInt64Ty(context_), false);
                                auto *tagIndex = builder_->CreateMul(index, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 2));
                                auto *ptr = builder_->CreateGEP(llvm::Type::getInt64Ty(context_), base, tagIndex);
                                auto *tagValue = builder_->CreateLoad(llvm::Type::getInt64Ty(context_), ptr, var->name + ".tag.copy");
                                builder_->CreateStore(tagValue, tagAlloca);
                                declareLocal(variable->name + "__tag", tagAlloca, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
                                declareLocal(variable->name, alloca, variable->type);
                                return;
                            }
                        }
                    }
                }
            }
            else
            {
                if (storageType.isArray())
                {
                    llvm::Value *defaultValue = nullptr;
                    if (variable->arrayExtentExpr)
                        defaultValue = emitDynamicArrayDefaultValue(storageType, *variable->arrayExtentExpr);
                    else
                        defaultValue = emitValueOrDefault(storageType, nullptr);
                    builder_->CreateStore(defaultValue, alloca);
                }
                else if (storageType.kind == core::BuiltinTypeKind::Class)
                {
                    builder_->CreateStore(llvm::Constant::getNullValue(toLLVMType(storageType)), alloca);
                    emitInitializeClassObject(alloca, storageType);
                }
                else
                {
                    builder_->CreateStore(llvm::Constant::getNullValue(toLLVMType(storageType)), alloca);
                }
            }

            declareLocal(variable->name, alloca, variable->type);

            if (variable->type.kind == core::BuiltinTypeKind::Unknown && !variable->type.isPointer() && variable->initializer)
            {
                auto *tagAlloca = createEntryAlloca(currentFunction_, llvm::Type::getInt64Ty(context_), variable->name + "__tag");
                llvm::Value *tagValue = emitRuntimeVariadicTag(*variable->initializer);
                builder_->CreateStore(tagValue, tagAlloca);
                declareLocal(variable->name + "__tag", tagAlloca, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
            }
            return;
        }

        if (const auto *assignment = dynamic_cast<const ast::AssignmentStmt *>(&stmt))
        {
            for (auto it = localScopes_.rbegin(); it != localScopes_.rend(); ++it)
            {
                if (const auto found = it->find(assignment->name); found != it->end())
                {
                    auto *alloca = found->second;
                    const auto targetType = lookupLocalType(assignment->name, assignment->location);
                    if (targetType.isMap())
                    {
                        if (const auto *entry = dynamic_cast<const ast::MapEntryLiteralExpr *>(assignment->value.get()))
                        {
                            auto keyType = targetType.mapKeyType();
                            auto valueType = targetType.mapValueType();
                            auto *keyValue = emitExpr(*entry->key);
                            keyValue = castValue(keyValue, entry->key->inferredType, keyType);
                            llvm::Value *keyTag = nullptr;
                            if (keyType.kind == core::BuiltinTypeKind::Unknown)
                                keyTag = emitRuntimeVariadicTag(*entry->key);
                            else
                                keyTag = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), variadicTagForType(keyType));
                            if (entry->value)
                            {
                                auto *mappedValue = emitExpr(*entry->value);
                                mappedValue = castValue(mappedValue, entry->value->inferredType, valueType);
                                emitMapInsertOrAssign(alloca, targetType, keyValue, keyTag, mappedValue);
                            }
                            else
                            {
                                emitMapEraseKey(alloca, targetType, keyValue, keyTag);
                            }
                            return;
                        }
                    }

                    llvm::Value *value = emitExpr(*assignment->value);
                    value = castValue(value, assignment->value->inferredType, targetType);
                    builder_->CreateStore(value, alloca);
                    if (targetType.kind == core::BuiltinTypeKind::Unknown && !targetType.isPointer())
                    {
                        auto *tagAlloca = lookupLocal(assignment->name + "__tag", assignment->location);
                        if (const auto *indexExpr = dynamic_cast<const ast::IndexExpr *>(assignment->value.get()))
                        {
                            if (const auto *var = dynamic_cast<const ast::VariableExpr *>(indexExpr->object.get()))
                            {
                                if (std::any_of(localTypeScopes_.rbegin(), localTypeScopes_.rend(), [&](const auto &scope)
                                                { return scope.contains(var->name + "_size") && scope.contains(var->name + "_data"); }))
                                {
                                    auto *baseAlloca = lookupLocal(var->name + "_data", assignment->location);
                                    auto *base = builder_->CreateLoad(llvm::PointerType::get(context_, 0), baseAlloca, var->name + ".data.tagcopybase");
                                    llvm::Value *index = emitExpr(*indexExpr->index);
                                    index = builder_->CreateIntCast(index, llvm::Type::getInt64Ty(context_), false);
                                    auto *tagIndex = builder_->CreateMul(index, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 2));
                                    auto *ptr = builder_->CreateGEP(llvm::Type::getInt64Ty(context_), base, tagIndex);
                                    auto *tagValue = builder_->CreateLoad(llvm::Type::getInt64Ty(context_), ptr, var->name + ".tag.copy");
                                    builder_->CreateStore(tagValue, tagAlloca);
                                    return;
                                }
                            }
                        }
                        builder_->CreateStore(emitRuntimeVariadicTag(*assignment->value), tagAlloca);
                    }
                    return;
                }
            }
            if (const auto found = globals_.find(assignment->name); found != globals_.end())
            {
                const auto &targetType = globalTypes_.at(assignment->name);
                if (targetType.isMap())
                {
                    if (const auto *entry = dynamic_cast<const ast::MapEntryLiteralExpr *>(assignment->value.get()))
                    {
                        auto keyType = targetType.mapKeyType();
                        auto valueType = targetType.mapValueType();
                        auto *keyValue = emitExpr(*entry->key);
                        keyValue = castValue(keyValue, entry->key->inferredType, keyType);
                        llvm::Value *keyTag = nullptr;
                        if (keyType.kind == core::BuiltinTypeKind::Unknown)
                            keyTag = emitRuntimeVariadicTag(*entry->key);
                        else
                            keyTag = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), variadicTagForType(keyType));
                        if (entry->value)
                        {
                            auto *mappedValue = emitExpr(*entry->value);
                            mappedValue = castValue(mappedValue, entry->value->inferredType, valueType);
                            emitMapInsertOrAssign(found->second, targetType, keyValue, keyTag, mappedValue);
                        }
                        else
                        {
                            emitMapEraseKey(found->second, targetType, keyValue, keyTag);
                        }
                        return;
                    }
                }
                llvm::Value *value = emitExpr(*assignment->value);
                value = castValue(value, assignment->value->inferredType, targetType);
                builder_->CreateStore(value, found->second);
                return;
            }
            core::throwDiagnostic(assignment->location, "unknown variable: " + assignment->name);
        }

        if (const auto *assignment = dynamic_cast<const ast::MemberAssignmentStmt *>(&stmt))
        {
            auto objectType = assignment->object->inferredType;
            if (objectType.kind != core::BuiltinTypeKind::Class || objectType.name.empty() || !objectType.genericArguments.empty())
                objectType = resolveObjectClassType(*assignment->object);
            const auto &layout = requireClassLayoutByName(classes_, objectType.name, assignment->location, "member assignment");
            const auto targetTypeIt = layout.fieldTypes.find(assignment->member);
            if (targetTypeIt == layout.fieldTypes.end())
                core::throwDiagnostic(assignment->location, "unknown field in codegen member assignment: " + assignment->member);
            const auto &targetType = targetTypeIt->second;
            if (targetType.isMap())
            {
                llvm::Value *memberPtr = nullptr;
                if (const auto staticField = layout.staticFields.find(assignment->member); staticField != layout.staticFields.end())
                {
                    usedExternCSymbols_.insert(staticField->second->getName().str());
                    memberPtr = staticField->second;
                }
                else
                {
                    auto *fieldPtr = emitObjectPointer(*assignment->object);
                    const auto fieldIndexIt = layout.fieldIndices.find(assignment->member);
                    if (fieldIndexIt == layout.fieldIndices.end())
                        core::throwDiagnostic(assignment->location, "unknown field index in codegen member assignment: " + assignment->member);
                    memberPtr = builder_->CreateStructGEP(layout.type, fieldPtr, static_cast<unsigned>(fieldIndexIt->second), assignment->member + ".ptr");
                }
                if (const auto *entry = dynamic_cast<const ast::MapEntryLiteralExpr *>(assignment->value.get()))
                {
                    auto keyType = targetType.mapKeyType();
                    auto valueType = targetType.mapValueType();
                    auto *keyValue = emitExpr(*entry->key);
                    keyValue = castValue(keyValue, entry->key->inferredType, keyType);
                    llvm::Value *keyTag = nullptr;
                    if (keyType.kind == core::BuiltinTypeKind::Unknown)
                        keyTag = emitRuntimeVariadicTag(*entry->key);
                    else
                        keyTag = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), variadicTagForType(keyType));
                    if (entry->value)
                    {
                        auto *mappedValue = emitExpr(*entry->value);
                        mappedValue = castValue(mappedValue, entry->value->inferredType, valueType);
                        emitMapInsertOrAssign(memberPtr, targetType, keyValue, keyTag, mappedValue);
                    }
                    else
                    {
                        emitMapEraseKey(memberPtr, targetType, keyValue, keyTag);
                    }
                    return;
                }
            }
            auto *value = emitExpr(*assignment->value);
            value = castValue(value, assignment->value->inferredType, targetType);
            if (const auto staticField = layout.staticFields.find(assignment->member); staticField != layout.staticFields.end())
            {
                usedExternCSymbols_.insert(staticField->second->getName().str());
                builder_->CreateStore(value, staticField->second);
                return;
            }
            auto *fieldPtr = emitObjectPointer(*assignment->object);
            const auto fieldIndexIt = layout.fieldIndices.find(assignment->member);
            if (fieldIndexIt == layout.fieldIndices.end())
                core::throwDiagnostic(assignment->location, "unknown field index in codegen member assignment: " + assignment->member);
            auto *memberPtr = builder_->CreateStructGEP(layout.type, fieldPtr, static_cast<unsigned>(fieldIndexIt->second), assignment->member + ".ptr");
            builder_->CreateStore(value, memberPtr);
            return;
        }

        if (const auto *derefAssign = dynamic_cast<const ast::DerefAssignmentStmt *>(&stmt))
        {
            llvm::Value *pointerValue = emitExpr(*derefAssign->pointer);
            llvm::Value *value = emitExpr(*derefAssign->value);
            llvm::Type *storeType = toLLVMType(derefAssign->value->inferredType);
            if (derefAssign->pointer->inferredType.isPointer())
            {
                const auto pointeeType = derefAssign->pointer->inferredType.pointeeType();
                if (pointeeType.kind != core::BuiltinTypeKind::Unknown)
                {
                    storeType = toLLVMType(pointeeType);
                    value = castValue(value, derefAssign->value->inferredType, pointeeType);
                }
            }
            if (pointerValue->getType()->isIntegerTy())
            {
                pointerValue = builder_->CreateIntToPtr(pointerValue, llvm::PointerType::get(context_, 0), "deref.assign.ptr");
            }
            else if (pointerValue->getType()->isPointerTy() && pointerValue->getType() != llvm::PointerType::get(context_, 0))
            {
                pointerValue = builder_->CreatePointerCast(pointerValue, llvm::PointerType::get(context_, 0), "deref.assign.cast");
            }
            builder_->CreateStore(value, pointerValue);
            return;
        }
        if (const auto *ret = dynamic_cast<const ast::ReturnStmt *>(&stmt))
        {
            if (ret->value)
            {
                llvm::Value *value = emitExpr(*ret->value);
                value = castValue(value, ret->value->inferredType, currentReturnType_);
                if (currentFunction_->getName() == "main")
                {
                    value = builder_->CreateIntCast(value, llvm::Type::getInt32Ty(context_), true, "main.ret.cast");
                }

                llvm::Type *returnLLVMType = currentFunction_->getReturnType();
                if (value->getType() != returnLLVMType)
                {
                    if (value->getType()->isIntegerTy() && returnLLVMType->isIntegerTy())
                    {
                        value = builder_->CreateIntCast(value, returnLLVMType, !currentReturnType_.isUInt(), "ret.cast");
                    }
                    else if (value->getType()->isPointerTy() && returnLLVMType->isPointerTy())
                    {
                        value = builder_->CreatePointerCast(value, returnLLVMType, "ret.ptr.cast");
                    }
                    else if (value->getType()->isPointerTy() && returnLLVMType->isIntegerTy())
                    {
                        value = builder_->CreatePtrToInt(value, returnLLVMType, "ret.ptrtoint");
                    }
                    else if (value->getType()->isIntegerTy() && returnLLVMType->isPointerTy())
                    {
                        value = builder_->CreateIntToPtr(value, returnLLVMType, "ret.inttoptr");
                    }
                }

                builder_->CreateRet(value);
            }
            else if (currentFunction_->getName() == "main")
            {
                builder_->CreateRet(llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0));
            }
            else if (currentReturnType_.isVoid())
            {
                builder_->CreateRetVoid();
            }
            else
            {
                llvm::Value *value = emitValueOrDefault(currentReturnType_, nullptr);
                llvm::Type *returnLLVMType = currentFunction_->getReturnType();
                if (value->getType() != returnLLVMType)
                {
                    if (value->getType()->isIntegerTy() && returnLLVMType->isIntegerTy())
                    {
                        value = builder_->CreateIntCast(value, returnLLVMType, !currentReturnType_.isUInt(), "ret.default.cast");
                    }
                    else if (value->getType()->isPointerTy() && returnLLVMType->isPointerTy())
                    {
                        value = builder_->CreatePointerCast(value, returnLLVMType, "ret.default.ptr.cast");
                    }
                }
                builder_->CreateRet(value);
            }
            return;
        }

        if (const auto *ifStmt = dynamic_cast<const ast::IfStmt *>(&stmt))
        {
            llvm::Value *condition = emitConditionBool(emitExpr(*ifStmt->condition), "if.cond.bool");
            auto *thenBlock = llvm::BasicBlock::Create(context_, "if.then", currentFunction_);
            auto *mergeBlock = llvm::BasicBlock::Create(context_, "if.end", currentFunction_);
            llvm::BasicBlock *elseBlock = mergeBlock;

            if (ifStmt->elseBranch != nullptr)
            {
                elseBlock = llvm::BasicBlock::Create(context_, "if.else", currentFunction_);
            }

            builder_->CreateCondBr(condition, thenBlock, elseBlock);

            bool needsMerge = false;

            builder_->SetInsertPoint(thenBlock);
            emitBlock(*ifStmt->thenBlock);
            if (builder_->GetInsertBlock()->getTerminator() == nullptr)
            {
                builder_->CreateBr(mergeBlock);
                needsMerge = true;
            }

            if (ifStmt->elseBranch != nullptr)
            {
                builder_->SetInsertPoint(elseBlock);
                emitStatement(*ifStmt->elseBranch);
                if (builder_->GetInsertBlock()->getTerminator() == nullptr)
                {
                    builder_->CreateBr(mergeBlock);
                    needsMerge = true;
                }
            }
            else
            {
                needsMerge = true;
            }

            builder_->SetInsertPoint(mergeBlock);
            return;
        }

        if (const auto *whileStmt = dynamic_cast<const ast::WhileStmt *>(&stmt))
        {
            CanonicalWrapperLoopMatch canonicalMatch;
            if (matchCanonicalAscendingWhileLoop(*whileStmt, canonicalMatch) &&
                emitCanonicalWrapperLoop(*whileStmt->body,
                                         canonicalMatch.bodyStatementCount,
                                         canonicalMatch.indexName,
                                         *canonicalMatch.boundExpr,
                                         canonicalMatch.inclusive,
                                         true))
            {
                return;
            }

            auto *conditionBlock = llvm::BasicBlock::Create(context_, "while.cond", currentFunction_);
            auto *bodyBlock = llvm::BasicBlock::Create(context_, "while.body", currentFunction_);
            auto *endBlock = llvm::BasicBlock::Create(context_, "while.end", currentFunction_);

            builder_->CreateBr(conditionBlock);

            builder_->SetInsertPoint(conditionBlock);
            llvm::Value *condition = emitConditionBool(emitExpr(*whileStmt->condition), "while.cond.bool");
            builder_->CreateCondBr(condition, bodyBlock, endBlock);

            breakTargets_.push_back(endBlock);
            continueTargets_.push_back(conditionBlock);

            builder_->SetInsertPoint(bodyBlock);
            emitBlock(*whileStmt->body);
            if (builder_->GetInsertBlock()->getTerminator() == nullptr)
            {
                builder_->CreateBr(conditionBlock);
            }

            continueTargets_.pop_back();
            breakTargets_.pop_back();

            builder_->SetInsertPoint(endBlock);
            return;
        }

        if (const auto *doWhileStmt = dynamic_cast<const ast::DoWhileStmt *>(&stmt))
        {
            CanonicalWrapperLoopMatch canonicalMatch;
            if (matchCanonicalAscendingDoWhileLoop(*doWhileStmt, canonicalMatch) &&
                emitCanonicalWrapperLoop(*doWhileStmt->body,
                                         canonicalMatch.bodyStatementCount,
                                         canonicalMatch.indexName,
                                         *canonicalMatch.boundExpr,
                                         canonicalMatch.inclusive,
                                         false))
            {
                return;
            }

            auto *bodyBlock = llvm::BasicBlock::Create(context_, "do.body", currentFunction_);
            auto *conditionBlock = llvm::BasicBlock::Create(context_, "do.cond", currentFunction_);
            auto *endBlock = llvm::BasicBlock::Create(context_, "do.end", currentFunction_);

            builder_->CreateBr(bodyBlock);

            breakTargets_.push_back(endBlock);
            continueTargets_.push_back(conditionBlock);

            builder_->SetInsertPoint(bodyBlock);
            emitBlock(*doWhileStmt->body);
            if (builder_->GetInsertBlock()->getTerminator() == nullptr)
            {
                builder_->CreateBr(conditionBlock);
            }

            builder_->SetInsertPoint(conditionBlock);
            llvm::Value *condition = emitConditionBool(emitExpr(*doWhileStmt->condition), "do.cond.bool");
            builder_->CreateCondBr(condition, bodyBlock, endBlock);

            continueTargets_.pop_back();
            breakTargets_.pop_back();

            builder_->SetInsertPoint(endBlock);
            return;
        }

        if (const auto *forStmt = dynamic_cast<const ast::ForStmt *>(&stmt))
        {
            pushLocalScope();
            if (forStmt->initializer != nullptr)
            {
                emitStatement(*forStmt->initializer);
            }

            std::optional<LoopArrayReadCache> activeReadCache;
            std::optional<LoopArrayPushCache> activePushCache;

            std::string loopIndexName;
            const ast::Expr *loopStartExpr = nullptr;
            const ast::Expr *loopBoundExpr = nullptr;
            bool loopBoundInclusive = false;
            const bool hasCanonicalLoopShape = matchCanonicalAscendingForLoop(
                *forStmt,
                loopIndexName,
                loopStartExpr,
                loopBoundExpr,
                loopBoundInclusive);

            if (hasCanonicalLoopShape)
            {
                auto *startValue = builder_->CreateIntCast(
                    emitExpr(*loopStartExpr),
                    llvm::Type::getInt64Ty(context_),
                    !loopStartExpr->inferredType.isUInt(),
                    "for.copy.start");
                auto *boundValue = builder_->CreateIntCast(
                    emitExpr(*loopBoundExpr),
                    llvm::Type::getInt64Ty(context_),
                    !loopBoundExpr->inferredType.isUInt(),
                    "for.copy.bound");

                const bool unsignedTripCount = loopStartExpr->inferredType.isUInt() || loopBoundExpr->inferredType.isUInt();
                if (tryEmitCanonicalIndexedCopyTransfer(*forStmt->body,
                                                        forStmt->body->statements.size(),
                                                        loopIndexName,
                                                        startValue,
                                                        boundValue,
                                                        loopBoundInclusive,
                                                        unsignedTripCount,
                                                        "for.copy"))
                {
                    popLocalScope();
                    return;
                }
            }

            bool useDirectCanonicalLoop = false;
            bool useSSAIndexFastPath = false;
            llvm::AllocaInst *canonicalIndexAlloca = nullptr;
            core::TypeRef canonicalIndexType;
            llvm::Value *canonicalCachedBound = nullptr;
            llvm::Value *canonicalInitialValue = nullptr;
            bool canonicalUnsignedCompare = false;
            bool canonicalStepNUW = false;
            bool canonicalStepNSW = false;

            if (hasCanonicalLoopShape)
            {
                if (const auto *sizedArrayExpr = unwrapArraySizeExpr(*loopBoundExpr))
                {
                    bool enableReadCache = false;
                    if (const auto *arrayVar = dynamic_cast<const ast::VariableExpr *>(sizedArrayExpr))
                    {
                        enableReadCache = !stmtMayWriteOrTakeAddressOfVariable(*forStmt->body, arrayVar->name);
                    }
                    else if (forStmt->body->statements.size() == 1)
                    {
                        if (const auto *assign = dynamic_cast<const ast::AssignmentStmt *>(forStmt->body->statements.front().get()))
                            enableReadCache = true;
                    }

                    if (enableReadCache)
                    {
                        LoopArrayReadCache readCache;
                        readCache.indexName = loopIndexName;
                        readCache.arrayExpr = sizedArrayExpr;
                        readCache.arrayType = sizedArrayExpr->inferredType;
                        auto *arrayAddress = emitAddressOf(*sizedArrayExpr);
                        readCache.cachedSize = emitArraySizeValue(arrayAddress);
                        readCache.cachedData = emitArrayDataPointer(arrayAddress, readCache.arrayType);
                        loopReadCaches_.push_back(readCache);
                        activeReadCache = readCache;
                    }
                }
                else
                {
                    std::string accumulatorName;
                    const ast::Expr *readArrayExpr = nullptr;
                    std::string readBodyIndexName;
                    if (matchSimpleAccumulatorArrayRead(*forStmt->body, accumulatorName, readArrayExpr, readBodyIndexName) &&
                        readBodyIndexName == loopIndexName &&
                        readArrayExpr != nullptr)
                    {
                        if (const auto storageAccess = matchIndexedStorageAccessExpr(*readArrayExpr, classes_))
                        {
                            const auto &layout = *storageAccess->layout;
                            const auto &storageType = storageAccess->storageType;
                            LoopArrayReadCache readCache;
                            readCache.indexName = loopIndexName;
                            readCache.arrayExpr = storageAccess->storageExpr;
                            readCache.arrayType = storageType;
                            auto *objectPtr = emitObjectPointer(*storageAccess->objectExpr);
                            const auto fieldIndex = layout.fieldIndices.at(storageAccess->storageField);
                            auto *fieldPtr = builder_->CreateStructGEP(layout.type,
                                                                       objectPtr,
                                                                       static_cast<unsigned>(fieldIndex),
                                                                       storageAccess->storageField + ".loop.cache.ptr");
                            if (storageType.isArray())
                            {
                                readCache.cachedSize = emitArraySizeValue(fieldPtr);
                                readCache.cachedData = emitArrayDataPointer(fieldPtr, storageType);
                                readCache.cachedData = emitAssumeAlignedPtr(*builder_, *module_, context_, readCache.cachedData, 64, storageAccess->storageField + ".loop.cache.data.assume");
                            }
                            else
                            {
                                if (!storageAccess->sizeField.empty() && layout.fieldIndices.contains(storageAccess->sizeField))
                                {
                                    auto *sizePtr = builder_->CreateStructGEP(layout.type,
                                                                              objectPtr,
                                                                              static_cast<unsigned>(layout.fieldIndices.at(storageAccess->sizeField)),
                                                                              storageAccess->sizeField + ".loop.cache.ptr");
                                    auto *loadedSize = builder_->CreateLoad(toLLVMType(storageAccess->sizeType), sizePtr, storageAccess->sizeField + ".loop.cache.load");
                                    readCache.cachedSize = builder_->CreateIntCast(loadedSize,
                                                                                   llvm::Type::getInt64Ty(context_),
                                                                                   !storageAccess->sizeType.isUInt(),
                                                                                   storageAccess->sizeField + ".loop.cache.i64");
                                }
                                readCache.cachedData = builder_->CreateLoad(toLLVMType(storageType), fieldPtr, storageAccess->storageField + ".loop.cache.load");
                                readCache.cachedData = emitAssumeAlignedPtr(*builder_, *module_, context_, readCache.cachedData, 64, storageAccess->storageField + ".loop.cache.data.assume");
                            }
                            loopReadCaches_.push_back(readCache);
                            activeReadCache = readCache;
                        }
                    }
                }

                if (const auto *simplePush = matchSingleSimpleAppendPush(*forStmt->body))
                {
                    const auto arrayType = simplePush->array->inferredType;
                    auto *arrayAddress = emitAddressOf(*simplePush->array);
                    auto *currentSize = emitArraySizeValue(arrayAddress);

                    auto *startValue = builder_->CreateIntCast(
                        emitExpr(*loopStartExpr),
                        llvm::Type::getInt64Ty(context_),
                        !loopStartExpr->inferredType.isUInt(),
                        "for.push.start");
                    auto *boundValue = builder_->CreateIntCast(
                        emitExpr(*loopBoundExpr),
                        llvm::Type::getInt64Ty(context_),
                        !loopBoundExpr->inferredType.isUInt(),
                        "for.push.bound");

                    const bool unsignedTripCount = loopStartExpr->inferredType.isUInt() || loopBoundExpr->inferredType.isUInt();
                    auto *zero64 = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0);
                    auto *one64 = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1);

                    llvm::Value *canIterate = nullptr;
                    if (unsignedTripCount)
                    {
                        canIterate = loopBoundInclusive
                                         ? builder_->CreateICmpUGE(boundValue, startValue, "for.push.can.iterate")
                                         : builder_->CreateICmpUGT(boundValue, startValue, "for.push.can.iterate");
                    }
                    else
                    {
                        canIterate = loopBoundInclusive
                                         ? builder_->CreateICmpSGE(boundValue, startValue, "for.push.can.iterate")
                                         : builder_->CreateICmpSGT(boundValue, startValue, "for.push.can.iterate");
                    }

                    auto *rawTripCount = unsignedTripCount
                        ? builder_->CreateNUWSub(boundValue, startValue, "for.push.trip.raw")
                        : builder_->CreateNSWSub(boundValue, startValue, "for.push.trip.raw");
                    if (loopBoundInclusive)
                        rawTripCount = unsignedTripCount
                            ? builder_->CreateNUWAdd(rawTripCount, one64, "for.push.trip.raw.inc")
                            : builder_->CreateNSWAdd(rawTripCount, one64, "for.push.trip.raw.inc");
                    auto *tripCount = builder_->CreateSelect(canIterate, rawTripCount, zero64, "for.push.trip");

                    auto *minCapacity = builder_->CreateNUWAdd(currentSize, tripCount, "for.push.min.cap");
                    auto *ensuredData = ensureMutableArrayStorage(arrayAddress, arrayType, minCapacity);
                    auto elementType = makeArrayElementType(arrayType);
                    auto *elementLLVMType = toLLVMType(elementType);
                    auto *typedBase = emitArrayTypedData(*builder_, ensuredData, elementLLVMType);
                    auto *startPtr = builder_->CreateInBoundsGEP(elementLLVMType, typedBase, currentSize, "for.push.start.ptr");

                    auto *sizeCursor = createEntryAlloca(currentFunction_, llvm::Type::getInt64Ty(context_), "__rail.push.size.cursor");
                    builder_->CreateStore(currentSize, sizeCursor);
                    auto *ptrCursor = createEntryAlloca(currentFunction_, llvm::PointerType::get(context_, 0), "__rail.push.ptr.cursor");
                    builder_->CreateStore(startPtr, ptrCursor);

                    LoopArrayPushCache pushCache;
                    pushCache.arrayExpr = simplePush->array.get();
                    pushCache.arrayAddress = arrayAddress;
                    pushCache.arrayType = arrayType;
                    pushCache.cachedData = ensuredData;
                    pushCache.sizeCursor = sizeCursor;
                    pushCache.ptrCursor = ptrCursor;
                    pushCache.finalSizeValue = minCapacity;
                    pushCache.skipPerPushSizeTracking = true;
                    loopPushCaches_.push_back(pushCache);
                    activePushCache = pushCache;
                }
                else if (const auto *simpleStructPushCandidate = matchSingleSimpleMethodCall(*forStmt->body, 1))
                {
                    const auto objectType = simpleStructPushCandidate->object->inferredType;
                    const auto classIt = classes_.find(objectType.name);
                    if (classIt != classes_.end())
                    {
                        const auto &layout = classIt->second;
                        const auto *simpleStructPush = inferStructMethodRoleFromCallSite(layout, *simpleStructPushCandidate) == InferredStructMethodRole::AppendOne
                                                           ? simpleStructPushCandidate
                                                           : nullptr;
                        const auto *reserveDecl = detectReserveLikeMethod(layout);
                        const auto reserveFreeLogicalName = findReserveLikeFreeMethodLogicalName(objectType, functionParameterTypes_);
                        const auto storageField = detectIndexedStorageField(layout);
                        const auto sizeField = detectIndexedSizeField(layout);
                        if (simpleStructPush != nullptr && !storageField.empty() && !sizeField.empty() &&
                            layout.fieldIndices.contains(sizeField) &&
                            layout.fieldIndices.contains(storageField) &&
                            (reserveDecl != nullptr || reserveFreeLogicalName.has_value()))
                        {
                            const auto &storageType = layout.fieldTypes.at(storageField);
                            if (storageType.isPointer())
                            {
                                auto *objectPtr = emitObjectPointer(*simpleStructPush->object);
                                auto *sizePtr = builder_->CreateStructGEP(layout.type, objectPtr, static_cast<unsigned>(layout.fieldIndices.at(sizeField)), "struct.push.size.ptr");
                                llvm::Value *currentSize = builder_->CreateLoad(toLLVMType(layout.fieldTypes.at(sizeField)), sizePtr, "struct.push.size.load");
                                currentSize = builder_->CreateIntCast(currentSize, llvm::Type::getInt64Ty(context_), !layout.fieldTypes.at(sizeField).isUInt(), "struct.push.size.i64");

                                auto *startValue = builder_->CreateIntCast(
                                    emitExpr(*loopStartExpr),
                                    llvm::Type::getInt64Ty(context_),
                                    !loopStartExpr->inferredType.isUInt(),
                                    "for.struct.push.start");
                                auto *boundValue = builder_->CreateIntCast(
                                    emitExpr(*loopBoundExpr),
                                    llvm::Type::getInt64Ty(context_),
                                    !loopBoundExpr->inferredType.isUInt(),
                                    "for.struct.push.bound");

                                const bool unsignedTripCount = loopStartExpr->inferredType.isUInt() || loopBoundExpr->inferredType.isUInt();
                                auto *zero64 = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0);
                                auto *one64 = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1);
                                llvm::Value *canIterate = nullptr;
                                if (unsignedTripCount)
                                {
                                    canIterate = loopBoundInclusive
                                                     ? builder_->CreateICmpUGE(boundValue, startValue, "for.struct.push.can.iterate")
                                                     : builder_->CreateICmpUGT(boundValue, startValue, "for.struct.push.can.iterate");
                                }
                                else
                                {
                                    canIterate = loopBoundInclusive
                                                     ? builder_->CreateICmpSGE(boundValue, startValue, "for.struct.push.can.iterate")
                                                     : builder_->CreateICmpSGT(boundValue, startValue, "for.struct.push.can.iterate");
                                }
                                auto *rawTripCount = unsignedTripCount
                                    ? builder_->CreateNUWSub(boundValue, startValue, "for.struct.push.trip.raw")
                                    : builder_->CreateNSWSub(boundValue, startValue, "for.struct.push.trip.raw");
                                if (loopBoundInclusive)
                                    rawTripCount = unsignedTripCount
                                        ? builder_->CreateNUWAdd(rawTripCount, one64, "for.struct.push.trip.raw.inc")
                                        : builder_->CreateNSWAdd(rawTripCount, one64, "for.struct.push.trip.raw.inc");
                                auto *tripCount = builder_->CreateSelect(canIterate, rawTripCount, zero64, "for.struct.push.trip");
                                auto *minCapacity = builder_->CreateNUWAdd(currentSize, tripCount, "for.struct.push.min.cap");

                                const core::TypeRef minCapacityType = (unsignedTripCount || layout.fieldTypes.at(sizeField).isUInt())
                                                                          ? core::TypeRef{core::BuiltinTypeKind::UInt, ""}
                                                                          : core::TypeRef{core::BuiltinTypeKind::Long, ""};
                                if (reserveDecl != nullptr && !reserveDecl->isStatic && reserveDecl->parameters.size() == 1)
                                {
                                    auto *reserveCallee = functions_.at(mangleMethodName(objectType.name, reserveDecl->name, reserveDecl->parameters));
                                    std::vector<llvm::Value *> reserveArgs;
                                    reserveArgs.push_back(objectPtr);
                                    reserveArgs.push_back(castValue(minCapacity, minCapacityType, reserveDecl->parameters[0].type));
                                    builder_->CreateCall(reserveCallee, reserveArgs);
                                }
                                else if (reserveFreeLogicalName.has_value() && functions_.contains(*reserveFreeLogicalName) && functionParameterTypes_.contains(*reserveFreeLogicalName))
                                {
                                    const auto &reserveParams = functionParameterTypes_.at(*reserveFreeLogicalName);
                                    if (reserveParams.size() >= 2)
                                    {
                                        std::vector<llvm::Value *> reserveArgs;
                                        reserveArgs.push_back(objectPtr);
                                        reserveArgs.push_back(castValue(minCapacity, minCapacityType, reserveParams[1]));
                                        builder_->CreateCall(functions_.at(*reserveFreeLogicalName), reserveArgs);
                                    }
                                }

                                auto *dataPtr = builder_->CreateStructGEP(layout.type, objectPtr, static_cast<unsigned>(layout.fieldIndices.at(storageField)), "struct.push.data.ptr");
                                llvm::Value *ensuredData = builder_->CreateLoad(toLLVMType(storageType), dataPtr, "struct.push.data.load");
                                auto *sizeCursor = createEntryAlloca(currentFunction_, llvm::Type::getInt64Ty(context_), "__rail.struct.push.size.cursor");
                                builder_->CreateStore(currentSize, sizeCursor);
                                auto elementType = storageType.pointeeType();
                                llvm::Type *elementLLVMType = toLLVMType(elementType);
                                ensuredData = emitAssumeAlignedPtr(*builder_, *module_, context_, ensuredData, 64, "struct.push.data.assume");
                                auto *typedBase = emitArrayTypedData(*builder_, ensuredData, elementLLVMType);
                                auto *startPtr = builder_->CreateInBoundsGEP(elementLLVMType, typedBase, currentSize, "struct.push.start.ptr");
                                auto *ptrCursor = createEntryAlloca(currentFunction_, llvm::PointerType::get(context_, 0), "__rail.struct.push.ptr.cursor");
                                builder_->CreateStore(startPtr, ptrCursor);

                                LoopArrayPushCache pushCache;
                                pushCache.arrayExpr = simpleStructPush->object.get();
                                pushCache.sizeAddress = sizePtr;
                                pushCache.arrayType = storageType;
                                pushCache.sizeType = layout.fieldTypes.at(sizeField);
                                pushCache.cachedData = ensuredData;
                                pushCache.sizeCursor = sizeCursor;
                                pushCache.ptrCursor = ptrCursor;
                                pushCache.finalSizeValue = minCapacity;
                                pushCache.skipPerPushSizeTracking = true;
                                loopPushCaches_.push_back(pushCache);
                                activePushCache = pushCache;
                            }
                        }
                    }
                }
            }

            if (hasCanonicalLoopShape)
            {
                canonicalIndexAlloca = lookupLocal(loopIndexName, forStmt->location);
                canonicalIndexType = lookupLocalType(loopIndexName, forStmt->location);
                canonicalUnsignedCompare = canonicalIndexType.isUInt() || loopStartExpr->inferredType.isUInt() || loopBoundExpr->inferredType.isUInt();
                canonicalStepNUW = canMarkLoopStepNUW(canonicalUnsignedCompare, loopBoundInclusive, canonicalIndexType, loopStartExpr, loopBoundExpr);
                canonicalStepNSW = canMarkLoopStepNSW(canonicalUnsignedCompare, loopBoundInclusive);
                useDirectCanonicalLoop = canonicalIndexAlloca != nullptr;

                if (useDirectCanonicalLoop)
                {
                    canonicalInitialValue = builder_->CreateLoad(toLLVMType(canonicalIndexType), canonicalIndexAlloca, loopIndexName + ".init");
                    useSSAIndexFastPath = !stmtMayWriteOrTakeAddressOfVariable(*forStmt->body, loopIndexName);

                    if (dynamic_cast<const ast::IntegerLiteralExpr *>(loopBoundExpr) != nullptr)
                    {
                        canonicalCachedBound = castValue(emitExpr(*loopBoundExpr), loopBoundExpr->inferredType, canonicalIndexType);
                    }
                    else if (const auto *boundVar = dynamic_cast<const ast::VariableExpr *>(loopBoundExpr))
                    {
                        if (boundVar->name.rfind("__rail_for_in_end_", 0) == 0 || !stmtMayWriteOrTakeAddressOfVariable(*forStmt->body, boundVar->name))
                            canonicalCachedBound = castValue(emitExpr(*loopBoundExpr), loopBoundExpr->inferredType, canonicalIndexType);
                    }
                }
            }

            auto *loopPreheaderBlock = builder_->GetInsertBlock();
            auto *conditionBlock = llvm::BasicBlock::Create(context_, "for.cond", currentFunction_);
            auto *bodyBlock = llvm::BasicBlock::Create(context_, "for.body", currentFunction_);
            auto *stepBlock = llvm::BasicBlock::Create(context_, "for.step", currentFunction_);
            auto *endBlock = llvm::BasicBlock::Create(context_, "for.end", currentFunction_);

            builder_->CreateBr(conditionBlock);

            builder_->SetInsertPoint(conditionBlock);
            llvm::Value *condition = nullptr;
            llvm::PHINode *canonicalIndexPhi = nullptr;
            llvm::Value *canonicalCurrentIndexValue = nullptr;
            if (useDirectCanonicalLoop)
            {
                if (useSSAIndexFastPath)
                {
                    canonicalIndexPhi = builder_->CreatePHI(toLLVMType(canonicalIndexType), 2, loopIndexName + ".iv");
                    canonicalIndexPhi->addIncoming(canonicalInitialValue, loopPreheaderBlock);
                    canonicalCurrentIndexValue = canonicalIndexPhi;
                }
                else
                {
                    canonicalCurrentIndexValue = builder_->CreateLoad(toLLVMType(canonicalIndexType), canonicalIndexAlloca, loopIndexName + ".iv");
                }

                auto *boundValue = canonicalCachedBound != nullptr
                                       ? canonicalCachedBound
                                       : castValue(emitExpr(*loopBoundExpr), loopBoundExpr->inferredType, canonicalIndexType);
                if (canonicalUnsignedCompare)
                    condition = loopBoundInclusive
                                    ? builder_->CreateICmpULE(canonicalCurrentIndexValue, boundValue, "for.cond.bool")
                                    : builder_->CreateICmpULT(canonicalCurrentIndexValue, boundValue, "for.cond.bool");
                else
                    condition = loopBoundInclusive
                                    ? builder_->CreateICmpSLE(canonicalCurrentIndexValue, boundValue, "for.cond.bool")
                                    : builder_->CreateICmpSLT(canonicalCurrentIndexValue, boundValue, "for.cond.bool");
            }
            else if (forStmt->condition != nullptr)
                condition = emitConditionBool(emitExpr(*forStmt->condition), "for.cond.bool");
            else
                condition = llvm::ConstantInt::getTrue(context_);
            builder_->CreateCondBr(condition, bodyBlock, endBlock);

            breakTargets_.push_back(endBlock);
            continueTargets_.push_back(stepBlock);

            builder_->SetInsertPoint(bodyBlock);
            if (useSSAIndexFastPath && canonicalCurrentIndexValue != nullptr)
            {
                pushScalarValueScope();
                setScalarValueOverride(loopIndexName, canonicalCurrentIndexValue);
            }
            emitBlock(*forStmt->body, false);
            if (useSSAIndexFastPath && canonicalCurrentIndexValue != nullptr)
                popScalarValueScope();
            if (builder_->GetInsertBlock()->getTerminator() == nullptr)
            {
                builder_->CreateBr(stepBlock);
            }

            builder_->SetInsertPoint(stepBlock);
            llvm::Value *canonicalNextIndexValue = nullptr;
            if (useDirectCanonicalLoop)
            {
                auto *oneValue = llvm::ConstantInt::get(toLLVMType(canonicalIndexType), 1);
                if (useSSAIndexFastPath && canonicalCurrentIndexValue != nullptr)
                {
                    canonicalNextIndexValue = createFlaggedCanonicalStepAdd(*builder_,
                                                                            canonicalCurrentIndexValue,
                                                                            oneValue,
                                                                            canonicalStepNUW,
                                                                            canonicalStepNSW,
                                                                            loopIndexName + ".step.next");
                }
                else
                {
                    auto *indexValue = builder_->CreateLoad(toLLVMType(canonicalIndexType), canonicalIndexAlloca, loopIndexName + ".step.load");
                    canonicalNextIndexValue = createFlaggedCanonicalStepAdd(*builder_,
                                                                            indexValue,
                                                                            oneValue,
                                                                            canonicalStepNUW,
                                                                            canonicalStepNSW,
                                                                            loopIndexName + ".step.next");
                    builder_->CreateStore(canonicalNextIndexValue, canonicalIndexAlloca);
                }
            }
            else if (forStmt->increment != nullptr)
            {
                emitStatement(*forStmt->increment);
            }
            if (builder_->GetInsertBlock()->getTerminator() == nullptr)
            {
                auto *backedge = builder_->CreateBr(conditionBlock);
                if (useSSAIndexFastPath && canonicalIndexPhi != nullptr && canonicalNextIndexValue != nullptr)
                    canonicalIndexPhi->addIncoming(canonicalNextIndexValue, stepBlock);
                attachCanonicalLoopMetadata(context_, backedge);
            }

            continueTargets_.pop_back();
            breakTargets_.pop_back();

            builder_->SetInsertPoint(endBlock);
            if (activePushCache)
            {
                llvm::Value *finalSize = activePushCache->finalSizeValue;
                if (finalSize == nullptr)
                {
                    finalSize = builder_->CreateLoad(
                        llvm::Type::getInt64Ty(context_),
                        activePushCache->sizeCursor,
                        "__rail.push.size.final");
                }
                if (activePushCache->sizeAddress != nullptr)
                {
                    auto *typedFinalSize = castValue(finalSize,
                                                     core::TypeRef{core::BuiltinTypeKind::Long, ""},
                                                     activePushCache->sizeType.kind == core::BuiltinTypeKind::Unknown ? core::TypeRef{core::BuiltinTypeKind::Long, ""} : activePushCache->sizeType);
                    builder_->CreateStore(typedFinalSize, activePushCache->sizeAddress);
                }
                else
                {
                    storeArraySizeValue(activePushCache->arrayAddress, finalSize);
                }
                loopPushCaches_.pop_back();
            }
            if (activeReadCache)
                loopReadCaches_.pop_back();
            popLocalScope();
            return;
        }

        if (dynamic_cast<const ast::BreakStmt *>(&stmt) != nullptr)
        {
            if (breakTargets_.empty())
                core::throwDiagnostic(stmt.location, "'break' is only allowed inside loops");
            builder_->CreateBr(breakTargets_.back());
            return;
        }
        if (dynamic_cast<const ast::ContinueStmt *>(&stmt) != nullptr)
        {
            if (!continueTargets_.empty())
            {
                builder_->CreateBr(continueTargets_.back());
                return;
            }
            if (!breakTargets_.empty())
            {
                builder_->CreateBr(breakTargets_.back());
                return;
            }
            core::throwDiagnostic(stmt.location, "'continue' is only allowed inside loops or switch statements");
        }
        if (const auto *asmStmt = dynamic_cast<const ast::AsmStmt *>(&stmt))
        {
            std::string asmText;
            for (std::size_t i = 0; i < asmStmt->lines.size(); ++i)
            {
                if (i != 0)
                    asmText += "\n";
                asmText += asmStmt->lines[i];
            }

            std::vector<llvm::Type *> inputTypes;
            std::vector<llvm::Value *> inputValues;
            inputTypes.reserve(asmStmt->inputs.size());
            inputValues.reserve(asmStmt->inputs.size());
            for (const auto &input : asmStmt->inputs)
            {
                llvm::Value *value = emitExpr(*input.value);
                inputTypes.push_back(value->getType());
                inputValues.push_back(value);
            }

            std::vector<llvm::Type *> outputTypes;
            std::vector<llvm::AllocaInst *> outputAllocas;
            outputTypes.reserve(asmStmt->outputs.size());
            outputAllocas.reserve(asmStmt->outputs.size());
            for (const auto &output : asmStmt->outputs)
            {
                outputTypes.push_back(toLLVMType(output.inferredType));
                outputAllocas.push_back(lookupLocal(output.targetName, output.location));
            }

            std::string constraints;
            bool firstConstraint = true;
            auto appendConstraint = [&](const std::string &constraint)
            {
                if (!firstConstraint)
                    constraints += ",";
                constraints += constraint;
                firstConstraint = false;
            };
            for (const auto &output : asmStmt->outputs)
                appendConstraint(output.constraint);
            for (const auto &input : asmStmt->inputs)
                appendConstraint(input.constraint);
            for (const auto &clobber : asmStmt->clobbers)
            {
                std::string normalized = clobber;
                if (!normalized.empty() && normalized.front() != '~')
                {
                    if (!normalized.empty() && normalized.front() == '{')
                        normalized = "~" + normalized;
                    else
                        normalized = "~{" + normalized + "}";
                }
                appendConstraint(normalized);
            }

            llvm::Type *returnType = llvm::Type::getVoidTy(context_);
            if (outputTypes.size() == 1)
                returnType = outputTypes.front();
            else if (!outputTypes.empty())
                returnType = llvm::StructType::get(context_, outputTypes);

            auto *asmType = llvm::FunctionType::get(returnType, inputTypes, false);
            const bool hasSideEffects = asmStmt->isVolatile || !asmStmt->clobbers.empty() || asmStmt->outputs.empty();
            auto *inlineAsm = llvm::InlineAsm::get(asmType, asmText, constraints, hasSideEffects, false);
            llvm::Value *result = builder_->CreateCall(inlineAsm, inputValues);

            if (asmStmt->outputs.size() == 1)
            {
                builder_->CreateStore(result, outputAllocas.front());
            }
            else if (!asmStmt->outputs.empty())
            {
                for (std::size_t i = 0; i < asmStmt->outputs.size(); ++i)
                {
                    auto *item = builder_->CreateExtractValue(result, {static_cast<unsigned>(i)}, asmStmt->outputs[i].targetName + ".asm.out");
                    builder_->CreateStore(item, outputAllocas[i]);
                }
            }
            return;
        }
        if (const auto *exprStmt = dynamic_cast<const ast::ExprStmt *>(&stmt))
        {
            (void)emitExpr(*exprStmt->expr);
            return;
        }

        core::throwDiagnostic(stmt.location, "unsupported statement during LLVM emission");
    }

}
