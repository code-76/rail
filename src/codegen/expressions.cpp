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
 *   IR emission for expressions, operators, calls, address calculations, and value/category handling.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * Code generation guide:
 *   - Handles the expression-level lowering path used in most hot compilation scenarios.
 *   - Comments here prioritize correctness around addresses, temporaries, calls, and aggregate access because those are easy places for regressions.
 *   - When optimizing, prefer preserving obvious control flow over clever but opaque IR-builder tricks.
 */

#include "unit.hpp"
#include "detail.hpp"

#include <llvm/IR/InlineAsm.h>

#include <llvm/ADT/ScopeExit.h>
#include "rail/codegen/internal/memory_ops.hpp"

#include <cctype>
#include <cstdint>
#include <optional>
#include <llvm/IR/MDBuilder.h>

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
    llvm::Value *CodeGenerator::emitExpr(const ast::Expr &expr)
    {
        const auto debugLocationGuard = llvm::make_scope_exit([this, previous = currentDebugLocation()]() { restoreDebugLocation(previous); });
        applyDebugLocation(expr.location);

        if (const auto *literal = dynamic_cast<const ast::IntegerLiteralExpr *>(&expr))
        {
            if (literal->forceUnsigned)
                return llvm::ConstantInt::get(toLLVMType(expr.inferredType), literal->value, false);
            return llvm::ConstantInt::get(toLLVMType(expr.inferredType), literal->value, true);
        }
        if (const auto *array = dynamic_cast<const ast::ArrayLiteralExpr *>(&expr))
        {
            return emitArrayLiteralValue(*array, expr.inferredType);
        }
        if (dynamic_cast<const ast::NullLiteralExpr *>(&expr) != nullptr)
        {
            return llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0, false);
        }
        if (const auto *ctor = dynamic_cast<const ast::ConstructorCallExpr *>(&expr))
            return emitConstructorValue(*ctor);
        if (const auto *parenExpr = dynamic_cast<const ast::ParenExpr *>(&expr))
        {
            if (parenExpr->preferVariadicCount)
            {
                if (const auto *var = dynamic_cast<const ast::VariableExpr *>(parenExpr->operand.get()))
                {
                    for (auto it = localTypeScopes_.rbegin(); it != localTypeScopes_.rend(); ++it)
                    {
                        if (it->contains(var->name + "_size") && it->contains(var->name + "_data"))
                        {
                            auto *sizeAlloca = lookupLocal(var->name + "_size", expr.location);
                            return builder_->CreateLoad(sizeAlloca->getAllocatedType(), sizeAlloca, var->name + ".paren.size");
                        }
                    }
                }
            }
            return emitExpr(*parenExpr->operand);
        }
        if (const auto *cast = dynamic_cast<const ast::CastExpr *>(&expr))
        {
            const auto fromType = cast->operand->inferredType;
            const auto toType = cast->targetType;

            if (fromType.isClass())
            {
                const auto &sourceLayout = requireClassLayoutByName(classes_, fromType.name, expr.location, "cast source");
                auto value = emitExpr(*cast->operand);
                if (sourceLayout.fieldOrder.size() == 1)
                {
                    const auto &fieldName = sourceLayout.fieldOrder[0];
                    const auto &fieldType = sourceLayout.fieldTypes.at(fieldName);
                    auto *fieldValue = builder_->CreateExtractValue(value, {0}, fieldName + ".cast.extract");
                    if (toType.isClass())
                    {
                        const auto &targetLayout = requireClassLayoutByName(classes_, toType.name, expr.location, "cast target");
                        if (targetLayout.fieldOrder.size() == 1)
                        {
                            const auto &targetFieldName = targetLayout.fieldOrder[0];
                            const auto &targetFieldType = targetLayout.fieldTypes.at(targetFieldName);
                            auto *castedField = castValue(fieldValue, fieldType, targetFieldType);
                            llvm::Value *result = llvm::UndefValue::get(targetLayout.type);
                            result = builder_->CreateInsertValue(result, castedField, {0}, toType.name + ".cast.pack");
                            return result;
                        }
                    }
                    return castValue(fieldValue, fieldType, toType);
                }
            }

            if (toType.isClass())
            {
                const auto &targetLayout = requireClassLayoutByName(classes_, toType.name, expr.location, "cast target");
                if (targetLayout.fieldOrder.size() == 1)
                {
                    const auto &targetFieldName = targetLayout.fieldOrder[0];
                    const auto &targetFieldType = targetLayout.fieldTypes.at(targetFieldName);
                    auto *value = emitExpr(*cast->operand);
                    auto *castedField = castValue(value, fromType, targetFieldType);
                    llvm::Value *result = llvm::UndefValue::get(targetLayout.type);
                    result = builder_->CreateInsertValue(result, castedField, {0}, toType.name + ".cast.pack");
                    return result;
                }
            }

            auto *value = emitExpr(*cast->operand);
            return castValue(value, fromType, toType);
        }
        if (const auto *builtin = dynamic_cast<const ast::BuiltinDataExpr *>(&expr))
        {
            auto emitArrayAddress = [&](const ast::Expr &value, const std::string &tmpName) -> llvm::Value *
            {
                if (dynamic_cast<const ast::VariableExpr *>(&value) != nullptr ||
                    dynamic_cast<const ast::MemberExpr *>(&value) != nullptr)
                {
                    return emitAddressOf(value);
                }

                auto *tmp = createEntryAlloca(currentFunction_, arrayType_, tmpName);
                builder_->CreateStore(emitExpr(value), tmp);
                return tmp;
            };

            if (builtin->name == "sizeof")
                core::throwDiagnostic(expr.location, "invalid sizeof syntax, expected @sizeOF(...)");

            if (builtin->name == "sizeOF")
            {
                if (builtin->typeArgument.has_value())
                {
                    const auto &sizeType = *builtin->typeArgument;
                    const auto allocSize = static_cast<std::uint64_t>(
                        module_->getDataLayout().getTypeAllocSize(toLLVMType(sizeType)));

                    return llvm::ConstantInt::get(
                        llvm::Type::getInt64Ty(context_),
                        allocSize);
                }

                if (builtin->arguments.size() != 1)
                    core::throwDiagnostic(expr.location, "@sizeOF(...) expects exactly 1 argument");

                const auto *arg = builtin->arguments[0].get();
                const auto argType = arg->inferredType;

                if (argType.kind == core::BuiltinTypeKind::Unknown &&
                    dynamic_cast<const ast::NullLiteralExpr *>(arg) != nullptr)
                {
                    core::throwDiagnostic(expr.location, "@sizeOF(null) is not valid");
                }

                if (argType.isArray())
                {
                    const auto elementType = makeArrayElementType(argType);
                    const auto elementBytes = static_cast<std::uint64_t>(
                        module_->getDataLayout().getTypeAllocSize(toLLVMType(elementType)));

                    llvm::Value *countValue = nullptr;
                    if (argType.hasArraySize)
                    {
                        countValue = llvm::ConstantInt::get(
                            llvm::Type::getInt64Ty(context_),
                            static_cast<std::uint64_t>(argType.arraySize));
                    }
                    else
                    {
                        auto *arrayAddress = emitArrayAddress(*arg, "builtin.sizeof.tmp");
                        countValue = emitArraySizeValue(arrayAddress);
                    }

                    return builder_->CreateMul(
                        countValue,
                        llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), elementBytes),
                        "sizeof.array");
                }

                const auto allocSize = static_cast<std::uint64_t>(
                    module_->getDataLayout().getTypeAllocSize(toLLVMType(argType)));

                return llvm::ConstantInt::get(
                    llvm::Type::getInt64Ty(context_),
                    allocSize);
            }

            if (builtin->name == "size")
            {
                if (builtin->arguments.size() != 1)
                    core::throwDiagnostic(expr.location, "#size(...) expects exactly 1 argument");

                const auto *arg = builtin->arguments[0].get();
                const auto argType = arg->inferredType;

                if (argType.isArray())
                {
                    if (!argType.hasArraySize)
                    {
                        if (const auto *readCache = lookupActiveReadCache(*arg))
                            return readCache->cachedSize;
                    }

                    auto *arrayAddress = emitArrayAddress(*arg, "builtin.size.tmp");
                    if (argType.hasArraySize)
                        return emitArrayCapacityValue(arrayAddress);
                    return emitArraySizeValue(arrayAddress);
                }

                if (const auto *var = dynamic_cast<const ast::VariableExpr *>(arg))
                {
                    auto *sizeAlloca = lookupLocal(var->name + "_size", expr.location);
                    return builder_->CreateLoad(sizeAlloca->getAllocatedType(), sizeAlloca, var->name + ".builtin.size");
                }

                core::throwDiagnostic(expr.location, "#size(...) requires an array or variadic value");
            }

            if (builtin->name == "type")
                core::throwDiagnostic(expr.location, "#type(...) is only valid in type positions");

            core::throwDiagnostic(expr.location, "unknown builtin data expression: #" + builtin->name);
        }
        if (const auto *sizeExpr = dynamic_cast<const ast::SizeExpr *>(&expr))
        {
            if (sizeExpr->object->inferredType.isArray())
            {
                if (const auto *readCache = lookupActiveReadCache(*sizeExpr->object))
                    return readCache->cachedSize;
                return emitArraySizeValue(emitAddressOf(*sizeExpr->object));
            }
            if (const auto *var = dynamic_cast<const ast::VariableExpr *>(sizeExpr->object.get()))
            {
                auto *sizeAlloca = lookupLocal(var->name + "_size", expr.location);
                return builder_->CreateLoad(sizeAlloca->getAllocatedType(), sizeAlloca, var->name + ".size");
            }
        }
        if (const auto *indexExpr = dynamic_cast<const ast::IndexExpr *>(&expr))
        {
            if (indexExpr->object->inferredType.isClass())
            {
                auto objectType = indexExpr->object->inferredType;
                if (objectType.kind != core::BuiltinTypeKind::Class || objectType.name.empty() || !objectType.genericArguments.empty())
                    objectType = resolveObjectClassType(*indexExpr->object);
                const auto &layout = requireClassLayoutByName(classes_, objectType.name, indexExpr->location, "index access");
                const auto storageField = detectIndexedStorageField(layout);
                if (!storageField.empty())
                {
                    auto *objectPtr = emitObjectPointer(*indexExpr->object);
                    const auto fieldIndex = layout.fieldIndices.at(storageField);
                    auto *fieldPtr = builder_->CreateStructGEP(layout.type, objectPtr, static_cast<unsigned>(fieldIndex), storageField + ".index.ptr");
                    const auto storageType = layout.fieldTypes.at(storageField);
                    if (storageType.isMap())
                    {
                        auto keyType = storageType.mapKeyType();
                        auto *keyValue = emitExpr(*indexExpr->index);
                        keyValue = castValue(keyValue, indexExpr->index->inferredType, keyType);
                        llvm::Value *keyTag = nullptr;
                        if (keyType.kind == core::BuiltinTypeKind::Unknown)
                            keyTag = emitRuntimeVariadicTag(*indexExpr->index);
                        else
                            keyTag = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), variadicTagForType(keyType));
                        auto *loaded = emitMapLookupValue(fieldPtr, storageType, keyValue, keyTag, expr.location);
                        return castValue(loaded, storageType.mapValueType(), expr.inferredType);
                    }
                    if (storageType.isArray())
                    {
                        const LoopArrayReadCache *readCache = nullptr;
                        if (const auto *indexVar = dynamic_cast<const ast::VariableExpr *>(indexExpr->index.get()))
                            readCache = lookupActiveReadCache(*indexExpr->object, &indexVar->name);
                        auto *currentSize = readCache != nullptr && readCache->cachedSize != nullptr
                                                ? readCache->cachedSize
                                                : emitArraySizeValue(fieldPtr);
                        auto *dataPtr = readCache != nullptr && readCache->cachedData != nullptr
                                            ? readCache->cachedData
                                            : emitArrayDataPointer(fieldPtr, storageType);
                        auto *indexValue = emitExpr(*indexExpr->index);
                        indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);
                        auto *indexInRange = builder_->CreateICmpULT(indexValue, currentSize);
                        (void)emitTrapIf(*builder_, *module_, context_, currentFunction_, indexInRange);
                        auto elementType = makeArrayElementType(storageType);
                        auto *elementLLVMType = toLLVMType(elementType);
                        auto *typedPtr = emitArrayTypedData(*builder_, dataPtr, elementLLVMType);
                        auto *elementPtr = builder_->CreateInBoundsGEP(elementLLVMType, typedPtr, indexValue, "struct.array.idx.ptr");
                        const auto elementAlign = llvm::Align(std::max<std::uint64_t>(1, std::min<std::uint64_t>(64, module_->getDataLayout().getABITypeAlign(elementLLVMType).value())));
                        return builder_->CreateAlignedLoad(elementLLVMType, elementPtr, elementAlign, "struct.array.idx");
                    }
                    if (storageType.isPointer())
                    {
                        const LoopArrayReadCache *readCache = nullptr;
                        if (const auto *indexVar = dynamic_cast<const ast::VariableExpr *>(indexExpr->index.get()))
                            readCache = lookupActiveReadCache(*indexExpr->object, &indexVar->name);
                        auto elementType = storageType.pointeeType();
                        auto *basePtr = readCache != nullptr && readCache->cachedData != nullptr
                                            ? readCache->cachedData
                                            : builder_->CreateLoad(toLLVMType(storageType), fieldPtr, storageField + ".load");
                        auto *indexValue = emitExpr(*indexExpr->index);
                        indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);
                        auto *elementLLVMType = toLLVMType(elementType);
                        auto *typedBase = emitArrayTypedData(*builder_, basePtr, elementLLVMType);
                        auto *elementPtr = builder_->CreateInBoundsGEP(elementLLVMType, typedBase, indexValue, "struct.ptr.idx.ptr");
                        const auto elementAlign = llvm::Align(std::max<std::uint64_t>(1, std::min<std::uint64_t>(64, module_->getDataLayout().getABITypeAlign(elementLLVMType).value())));
                        return builder_->CreateAlignedLoad(elementLLVMType, elementPtr, elementAlign, "struct.ptr.idx");
                    }
                }
            }
            if (indexExpr->object->inferredType.isMap())
            {
                const auto mapType = indexExpr->object->inferredType;
                auto *mapAddress = emitAddressOf(*indexExpr->object);
                auto *keyValue = emitExpr(*indexExpr->index);
                auto keyType = mapType.mapKeyType();
                keyValue = castValue(keyValue, indexExpr->index->inferredType, keyType);
                llvm::Value *keyTag = nullptr;
                if (keyType.kind == core::BuiltinTypeKind::Unknown)
                    keyTag = emitRuntimeVariadicTag(*indexExpr->index);
                else
                    keyTag = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), variadicTagForType(keyType));
                auto *loaded = emitMapLookupValue(mapAddress, mapType, keyValue, keyTag, expr.location);
                return castValue(loaded, mapType.mapValueType(), expr.inferredType);
            }
            if (indexExpr->object->inferredType.isArray())
            {
                if (const auto *objectVar = dynamic_cast<const ast::VariableExpr *>(indexExpr->object.get()))
                {
                    if (const auto rawIt = mainArgvRawLocals_.find(objectVar->name); rawIt != mainArgvRawLocals_.end())
                    {
                        auto *base = builder_->CreateLoad(llvm::PointerType::get(context_, 0), rawIt->second, objectVar->name + ".argv.raw");
                        auto *indexValue = emitExpr(*indexExpr->index);
                        indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);
                        auto *elemPtr = builder_->CreateGEP(llvm::PointerType::get(context_, 0), base, indexValue, "main.argv.idx.ptr");
                        return builder_->CreateAlignedLoad(llvm::PointerType::get(context_, 0), elemPtr, llvm::Align(8), "main.argv.idx");
                    }
                }

                const LoopArrayReadCache *readCache = nullptr;
                if (const auto *indexVar = dynamic_cast<const ast::VariableExpr *>(indexExpr->index.get()))
                    readCache = lookupActiveReadCache(*indexExpr->object, &indexVar->name);

                llvm::Value *currentSize = nullptr;
                llvm::Value *dataPtr = nullptr;
                if (readCache != nullptr)
                {
                    currentSize = readCache->cachedSize;
                    dataPtr = readCache->cachedData;
                }
                else
                {
                    auto *arrayAddress = emitAddressOf(*indexExpr->object);
                    currentSize = emitArraySizeValue(arrayAddress);
                    dataPtr = emitArrayDataPointer(arrayAddress, indexExpr->object->inferredType);
                }

                auto *indexValue = emitExpr(*indexExpr->index);
                indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);

                if (readCache == nullptr)
                {
                    auto *indexInRange = builder_->CreateICmpULT(indexValue, currentSize);
                    (void)emitTrapIf(*builder_, *module_, context_, currentFunction_, indexInRange);
                }

                auto elementType = makeArrayElementType(indexExpr->object->inferredType);
                auto *elementLLVMType = toLLVMType(elementType);
                auto *typedPtr = emitArrayTypedData(*builder_, dataPtr, elementLLVMType);
                auto *elementPtr = builder_->CreateInBoundsGEP(elementLLVMType, typedPtr, indexValue, "array.idx.ptr");
                const auto elementAlign = llvm::Align(std::max<std::uint64_t>(1, std::min<std::uint64_t>(64, module_->getDataLayout().getABITypeAlign(elementLLVMType).value())));
                return builder_->CreateAlignedLoad(elementLLVMType, elementPtr, elementAlign, "array.idx");
            }
            if (indexExpr->object->inferredType.isPointer())
            {
                auto pointerType = indexExpr->object->inferredType;
                auto elementType = pointerType.pointeeType();
                auto *basePtr = emitExpr(*indexExpr->object);
                auto *indexValue = emitExpr(*indexExpr->index);
                indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);
                auto *elementLLVMType = toLLVMType(elementType);
                auto *typedBase = emitArrayTypedData(*builder_, basePtr, elementLLVMType);
                auto *elementPtr = builder_->CreateInBoundsGEP(elementLLVMType, typedBase, indexValue, "ptr.idx.ptr");
                const auto elementAlign = llvm::Align(std::max<std::uint64_t>(1, std::min<std::uint64_t>(64, module_->getDataLayout().getABITypeAlign(elementLLVMType).value())));
                return builder_->CreateAlignedLoad(elementLLVMType, elementPtr, elementAlign, "ptr.idx");
            }
            if (const auto *var = dynamic_cast<const ast::VariableExpr *>(indexExpr->object.get()))
            {
                auto *baseAlloca = lookupLocal(var->name + "_data", expr.location);
                auto *base = builder_->CreateLoad(llvm::PointerType::get(context_, 0), baseAlloca, var->name + ".data");
                llvm::Value *index = emitExpr(*indexExpr->index);
                index = builder_->CreateIntCast(index, llvm::Type::getInt64Ty(context_), false);
                auto *payloadIndex = builder_->CreateAdd(builder_->CreateMul(index, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 2)), llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1));
                auto *ptr = builder_->CreateGEP(llvm::Type::getInt64Ty(context_), base, payloadIndex);
                auto *raw = builder_->CreateLoad(llvm::Type::getInt64Ty(context_), ptr);
                if (expr.inferredType.kind != core::BuiltinTypeKind::Unknown)
                    return castValue(raw, core::TypeRef{core::BuiltinTypeKind::UInt, ""}, expr.inferredType);
                return raw;
            }
        }
        if (const auto *push = dynamic_cast<const ast::ArrayPushExpr *>(&expr))
        {
            const auto arrayType = push->array->inferredType;
            auto elementType = makeArrayElementType(arrayType);
            auto *elementLLVMType = toLLVMType(elementType);

            if (push->index == nullptr)
            {
                if (const auto *pushCache = lookupActivePushCache(*push->array))
                {
                    llvm::Value *currentSize = nullptr;
                    if (!pushCache->skipPerPushSizeTracking)
                    {
                        currentSize = builder_->CreateLoad(
                            llvm::Type::getInt64Ty(context_),
                            pushCache->sizeCursor,
                            "array.push.cached.size");
                    }
                    llvm::Value *cursor = nullptr;
                    llvm::AllocaInst *cursorAlloca = nullptr;
                    if (pushCache->ptrCursor != nullptr)
                    {
                        cursorAlloca = pushCache->ptrCursor;
                        cursor = builder_->CreateLoad(llvm::PointerType::get(context_, 0), cursorAlloca, "array.push.cached.cursor");
                    }
                    else
                    {
                        auto *dataCursorAlloca = lookupLocal("__rail.push.data.cursor", expr.location);
                        cursorAlloca = dataCursorAlloca;
                        auto *cursorRaw = builder_->CreateLoad(llvm::PointerType::get(context_, 0), dataCursorAlloca, "array.push.cached.cursor");
                        cursor = emitArrayTypedData(*builder_, cursorRaw, elementLLVMType);
                    }
                    auto *value = emitExpr(*push->value);
                    value = castValue(value, push->value->inferredType, elementType);
                    const auto slotAlign = llvm::Align(std::max<std::uint64_t>(1, std::min<std::uint64_t>(64, module_->getDataLayout().getABITypeAlign(elementLLVMType).value())));
                    builder_->CreateAlignedStore(value, cursor, slotAlign);
                    auto *nextCursor = builder_->CreateInBoundsGEP(elementLLVMType, cursor, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1), "array.push.cached.cursor.next");
                    builder_->CreateStore(nextCursor, cursorAlloca);
                    if (!pushCache->skipPerPushSizeTracking)
                    {
                        auto *nextSize = builder_->CreateNUWAdd(
                            currentSize,
                            llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1),
                            "array.push.cached.size.next");
                        builder_->CreateStore(nextSize, pushCache->sizeCursor);
                    }
                    return llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 0);
                }
            }

            auto *arrayAddress = emitAddressOf(*push->array);
            auto *currentSize = emitArraySizeValue(arrayAddress);
            auto *currentCapacity = emitArrayCapacityValue(arrayAddress);
            auto *currentData = emitArrayDataPointer(arrayAddress, arrayType);
            auto *currentOwned = emitArrayOwnedValue(arrayAddress);

            // append puro = hot path
            if (push->index == nullptr)
            {
                auto *hasEnough = builder_->CreateICmpUGT(currentCapacity, currentSize);
                auto *fastPath = builder_->CreateAnd(currentOwned, hasEnough);

                auto *fastBlock = llvm::BasicBlock::Create(context_, "array.push.fast", currentFunction_);
                auto *slowBlock = llvm::BasicBlock::Create(context_, "array.push.slow", currentFunction_);
                auto *doneBlock = llvm::BasicBlock::Create(context_, "array.push.done", currentFunction_);

                // OPTIMIZATION: annotate the fast/slow branch so LLVM knows the
                // slow path (realloc) is cold.  After reserve() the fast path is
                // taken on every iteration; without weights both edges are treated
                // as equally probable which:
                //   - prevents the block layout pass from keeping fastBlock
                //     fall-through (adds a taken-branch penalty per push)
                //   - prevents the vectorizer from treating the push body as a
                //     simple sequential store (it sees a cold branch and backs off)
                //   - inflates the inlining cost estimate of the push site
                llvm::MDBuilder mdBuilder(context_);
                auto *pushBranchWeights = mdBuilder.createBranchWeights(
                    static_cast<uint32_t>(1u << 20), // fast – almost always
                    1u);                              // slow – almost never
                builder_->CreateCondBr(fastPath, fastBlock, slowBlock, pushBranchWeights);

                builder_->SetInsertPoint(fastBlock);
                auto fastBaseFacts = internal::makeAlignedAllocationFacts(64);
                fastBaseFacts.nonNull = true;
                internal::emitPointerAlignmentAssume(*builder_, *module_, context_, currentData, fastBaseFacts);
                internal::emitPointerNonNullAssume(*builder_, *module_, context_, currentData, fastBaseFacts);
                auto *typedFastData = emitArrayTypedData(*builder_, currentData, elementLLVMType);
                auto *fastSlot = builder_->CreateInBoundsGEP(elementLLVMType, typedFastData, currentSize, "array.push.slot");
                auto *fastValue = emitExpr(*push->value);
                fastValue = castValue(fastValue, push->value->inferredType, elementType);
                const auto fastSlotAlign = llvm::Align(std::max<std::uint64_t>(1, std::min<std::uint64_t>(64, module_->getDataLayout().getABITypeAlign(elementLLVMType).value())));
                builder_->CreateAlignedStore(fastValue, fastSlot, fastSlotAlign);
                storeArraySizeValue(
                    arrayAddress,
                    // OPTIMIZATION: nuw because array size is always non-negative
                    // and we just checked capacity > size, so adding 1 cannot wrap.
                    builder_->CreateNUWAdd(currentSize, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1)));
                builder_->CreateBr(doneBlock);

                builder_->SetInsertPoint(slowBlock);
                auto *minCapacity = builder_->CreateAdd(
                    currentSize,
                    llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1));
                auto *dataPtr = ensureMutableArrayStorage(arrayAddress, arrayType, minCapacity);
                auto *typedSlowData = emitArrayTypedData(*builder_, dataPtr, elementLLVMType);
                auto elementTypeRef = elementType;
                auto *slowSlot = builder_->CreateInBoundsGEP(elementLLVMType, typedSlowData, currentSize, "array.push.slot");
                auto *slowValue = emitExpr(*push->value);
                slowValue = castValue(slowValue, push->value->inferredType, elementType);
                const auto slowSlotAlign = llvm::Align(std::max<std::uint64_t>(1, std::min<std::uint64_t>(64, module_->getDataLayout().getABITypeAlign(elementLLVMType).value())));
                builder_->CreateAlignedStore(slowValue, slowSlot, slowSlotAlign);
                storeArraySizeValue(
                    arrayAddress,
                    builder_->CreateNUWAdd(currentSize, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1)));
                builder_->CreateBr(doneBlock);

                builder_->SetInsertPoint(doneBlock);
                return llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 0);
            }

            // caminho geral: insert em índice arbitrário
            auto *indexValue = emitExpr(*push->index);
            indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);

            auto *indexInRange = builder_->CreateICmpULE(indexValue, currentSize);
            (void)emitTrapIf(*builder_, *module_, context_, currentFunction_, indexInRange);

            auto *minCapacity = builder_->CreateAdd(
                currentSize,
                llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1));
            auto *dataPtr = ensureMutableArrayStorage(arrayAddress, arrayType, minCapacity);
            auto elementTypeRef = elementType;
            auto *typedData = emitArrayTypedData(*builder_, dataPtr, elementLLVMType);

            auto *tailCount = builder_->CreateSub(currentSize, indexValue);
            auto *shouldMove = builder_->CreateICmpUGT(
                tailCount,
                llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0));

            auto *moveBlock = llvm::BasicBlock::Create(context_, "array.push.move", currentFunction_);
            auto *storeBlock = llvm::BasicBlock::Create(context_, "array.push.store", currentFunction_);

            builder_->CreateCondBr(shouldMove, moveBlock, storeBlock);

            builder_->SetInsertPoint(moveBlock);
            auto *src = builder_->CreateInBoundsGEP(elementLLVMType, typedData, indexValue);
            auto *dst = builder_->CreateInBoundsGEP(
                elementLLVMType,
                typedData,
                builder_->CreateAdd(indexValue, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1)));
            auto elementSize = module_->getDataLayout().getTypeAllocSize(elementLLVMType);
            auto *bytes = builder_->CreateMul(
                tailCount,
                llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), static_cast<std::uint64_t>(elementSize)));
            auto dstFacts = internal::derivePointerFactsFromValue(module_->getDataLayout(), dst, elementLLVMType);
            auto srcFacts = internal::derivePointerFactsFromValue(module_->getDataLayout(), src, elementLLVMType);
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
                                       dst,
                                       dstFacts,
                                       src,
                                       srcFacts,
                                       bytes,
                                       internal::ByteTransferSemantics::MayOverlap,
                                       "array.push.move");
            builder_->CreateBr(storeBlock);

            builder_->SetInsertPoint(storeBlock);
            auto *slot = builder_->CreateInBoundsGEP(elementLLVMType, typedData, indexValue);
            auto *value = emitExpr(*push->value);
            value = castValue(value, push->value->inferredType, elementType);
            builder_->CreateStore(value, slot);
            storeArraySizeValue(
                arrayAddress,
                builder_->CreateNUWAdd(currentSize, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1)));

            return llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 0);
        }
        if (const auto *insert = dynamic_cast<const ast::ArrayInsertExpr *>(&expr))
        {
            auto *arrayAddress = emitAddressOf(*insert->array);
            const auto arrayType = insert->array->inferredType;
            auto *currentSize = emitArraySizeValue(arrayAddress);

            auto *indexValue = emitExpr(*insert->index);
            indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);

            auto *indexInRange = builder_->CreateICmpULE(indexValue, currentSize);
            (void)emitTrapIf(*builder_, *module_, context_, currentFunction_, indexInRange);

            auto *minCapacity = builder_->CreateAdd(
                currentSize,
                llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1));
            auto *dataPtr = ensureMutableArrayStorage(arrayAddress, arrayType, minCapacity);

            auto elementType = makeArrayElementType(arrayType);
            auto *elementLLVMType = toLLVMType(elementType);
            auto elementTypeRef = elementType;
            auto *typedData = emitArrayTypedData(*builder_, dataPtr, elementLLVMType);

            auto *tailCount = builder_->CreateSub(currentSize, indexValue);
            auto *shouldMove = builder_->CreateICmpUGT(
                tailCount,
                llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0));

            auto *moveBlock = llvm::BasicBlock::Create(context_, "array.insert.move", currentFunction_);
            auto *storeBlock = llvm::BasicBlock::Create(context_, "array.insert.store", currentFunction_);
            builder_->CreateCondBr(shouldMove, moveBlock, storeBlock);

            builder_->SetInsertPoint(moveBlock);
            auto *src = builder_->CreateInBoundsGEP(elementLLVMType, typedData, indexValue);
            auto *dst = builder_->CreateInBoundsGEP(
                elementLLVMType,
                typedData,
                builder_->CreateAdd(indexValue, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1)));
            auto elementSize = module_->getDataLayout().getTypeAllocSize(elementLLVMType);
            auto *bytes = builder_->CreateMul(
                tailCount,
                llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), static_cast<std::uint64_t>(elementSize)));
            auto dstFacts = internal::derivePointerFactsFromValue(module_->getDataLayout(), dst, elementLLVMType);
            auto srcFacts = internal::derivePointerFactsFromValue(module_->getDataLayout(), src, elementLLVMType);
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
                                       dst,
                                       dstFacts,
                                       src,
                                       srcFacts,
                                       bytes,
                                       internal::ByteTransferSemantics::MayOverlap,
                                       "array.insert.move");
            builder_->CreateBr(storeBlock);

            builder_->SetInsertPoint(storeBlock);
            auto *slot = builder_->CreateInBoundsGEP(elementLLVMType, typedData, indexValue);
            auto *value = emitExpr(*insert->value);
            value = castValue(value, insert->value->inferredType, elementType);
            builder_->CreateStore(value, slot);

            storeArraySizeValue(
                arrayAddress,
                builder_->CreateNUWAdd(currentSize, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1)));
            return llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 0);
        }
        if (const auto *set = dynamic_cast<const ast::ArraySetExpr *>(&expr))
        {
            if (set->array->inferredType.isClass())
            {
                const auto objectType = resolveObjectClassType(*set->array);
                const auto &layout = requireClassLayoutByName(classes_, objectType.name, set->location, "indexed set");
                const auto storageField = detectIndexedStorageField(layout);
                if (!storageField.empty())
                {
                    auto *objectPtr = emitObjectPointer(*set->array);
                    const auto fieldIndex = layout.fieldIndices.at(storageField);
                    auto *fieldPtr = builder_->CreateStructGEP(layout.type, objectPtr, static_cast<unsigned>(fieldIndex), storageField + ".index.set.ptr");
                    const auto storageType = layout.fieldTypes.at(storageField);
                    if (storageType.isMap())
                    {
                        auto keyType = storageType.mapKeyType();
                        auto valueType = storageType.mapValueType();
                        auto *keyValue = emitExpr(*set->index);
                        keyValue = castValue(keyValue, set->index->inferredType, keyType);
                        llvm::Value *keyTag = nullptr;
                        if (keyType.kind == core::BuiltinTypeKind::Unknown)
                            keyTag = emitRuntimeVariadicTag(*set->index);
                        else
                            keyTag = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), variadicTagForType(keyType));
                        auto *mappedValue = emitExpr(*set->value);
                        mappedValue = castValue(mappedValue, set->value->inferredType, valueType);
                        emitMapInsertOrAssign(fieldPtr, storageType, keyValue, keyTag, mappedValue);
                        return llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 0);
                    }
                    if (storageType.isPointer())
                    {
                        const auto elementType = storageType.pointeeType();
                        auto *basePtr = builder_->CreateLoad(toLLVMType(storageType), fieldPtr, storageField + ".load");
                        auto *indexValue = emitExpr(*set->index);
                        indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);
                        auto *elementLLVMType = toLLVMType(elementType);
                        auto *typedBase = emitArrayTypedData(*builder_, basePtr, elementLLVMType);
                        auto *slot = builder_->CreateInBoundsGEP(elementLLVMType, typedBase, indexValue, "struct.ptr.set.ptr");
                        auto *value = emitExpr(*set->value);
                        value = castValue(value, set->value->inferredType, elementType);
                        builder_->CreateStore(value, slot);
                        return llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 0);
                    }
                    if (storageType.isArray())
                    {
                        auto *currentSize = emitArraySizeValue(fieldPtr);
                        auto *indexValue = emitExpr(*set->index);
                        indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);
                        auto *indexInRange = builder_->CreateICmpULT(indexValue, currentSize);
                        (void)emitTrapIf(*builder_, *module_, context_, currentFunction_, indexInRange);
                        auto *dataPtr = ensureMutableArrayStorage(fieldPtr, storageType, currentSize);
                        auto elementType = makeArrayElementType(storageType);
                        auto *elementLLVMType = toLLVMType(elementType);
                        auto *typedData = emitArrayTypedData(*builder_, dataPtr, elementLLVMType);
                        auto *slot = builder_->CreateInBoundsGEP(elementLLVMType, typedData, indexValue, "struct.array.set.ptr");
                        auto *value = emitExpr(*set->value);
                        value = castValue(value, set->value->inferredType, elementType);
                        builder_->CreateStore(value, slot);
                        return llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 0);
                    }
                }
            }
            if (set->array->inferredType.isMap())
            {
                auto *mapAddress = emitAddressOf(*set->array);
                const auto mapType = set->array->inferredType;
                auto keyType = mapType.mapKeyType();
                auto valueType = mapType.mapValueType();
                auto *keyValue = emitExpr(*set->index);
                keyValue = castValue(keyValue, set->index->inferredType, keyType);
                llvm::Value *keyTag = nullptr;
                if (keyType.kind == core::BuiltinTypeKind::Unknown)
                    keyTag = emitRuntimeVariadicTag(*set->index);
                else
                    keyTag = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), variadicTagForType(keyType));
                auto *mappedValue = emitExpr(*set->value);
                mappedValue = castValue(mappedValue, set->value->inferredType, valueType);
                emitMapInsertOrAssign(mapAddress, mapType, keyValue, keyTag, mappedValue);
                return llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 0);
            }
            if (set->array->inferredType.isPointer())
            {
                const auto pointerType = set->array->inferredType;
                const auto elementType = pointerType.pointeeType();
                auto *basePtr = emitExpr(*set->array);
                auto *indexValue = emitExpr(*set->index);
                indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);
                auto *elementLLVMType = toLLVMType(elementType);
                auto *typedBase = builder_->CreatePointerCast(basePtr, llvm::PointerType::get(context_, 0));
                auto *slot = builder_->CreateInBoundsGEP(elementLLVMType, typedBase, indexValue, "ptr.set.ptr");
                auto *value = emitExpr(*set->value);
                value = castValue(value, set->value->inferredType, elementType);
                builder_->CreateStore(value, slot);
                return llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 0);
            }

            auto *arrayAddress = emitAddressOf(*set->array);
            const auto arrayType = set->array->inferredType;
            auto *currentSize = emitArraySizeValue(arrayAddress);

            auto *indexValue = emitExpr(*set->index);
            indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);

            auto *indexInRange = builder_->CreateICmpULT(indexValue, currentSize);
            (void)emitTrapIf(*builder_, *module_, context_, currentFunction_, indexInRange);

            auto *dataPtr = ensureMutableArrayStorage(arrayAddress, arrayType, currentSize);

            auto elementType = makeArrayElementType(arrayType);
            auto *elementLLVMType = toLLVMType(elementType);
            auto elementTypeRef = elementType;
            auto *typedData = emitArrayTypedData(*builder_, dataPtr, elementLLVMType);

            auto *slot = builder_->CreateInBoundsGEP(elementLLVMType, typedData, indexValue);
            auto *value = emitExpr(*set->value);
            value = castValue(value, set->value->inferredType, elementType);
            builder_->CreateStore(value, slot);

            return llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 0);
        }
        if (const auto *rem = dynamic_cast<const ast::ArrayRemoveExpr *>(&expr))
        {
            auto *arrayAddress = emitAddressOf(*rem->array);
            const auto arrayType = rem->array->inferredType;
            auto *currentSize = emitArraySizeValue(arrayAddress);

            auto *indexValue = emitExpr(*rem->index);
            indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);

            auto *indexInRange = builder_->CreateICmpULT(indexValue, currentSize);
            (void)emitTrapIf(*builder_, *module_, context_, currentFunction_, indexInRange);

            auto *dataPtr = ensureMutableArrayStorage(arrayAddress, arrayType, currentSize);

            auto elementType = makeArrayElementType(arrayType);
            auto *elementLLVMType = toLLVMType(elementType);
            auto elementTypeRef = elementType;
            auto *typedData = emitArrayTypedData(*builder_, dataPtr, elementLLVMType);

            auto *afterCount = builder_->CreateSub(
                builder_->CreateSub(currentSize, indexValue),
                llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1));

            auto *shouldMove = builder_->CreateICmpUGT(
                afterCount,
                llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0));

            auto *moveBlock = llvm::BasicBlock::Create(context_, "array.rem.move", currentFunction_);
            auto *doneBlock = llvm::BasicBlock::Create(context_, "array.rem.done", currentFunction_);
            builder_->CreateCondBr(shouldMove, moveBlock, doneBlock);

            builder_->SetInsertPoint(moveBlock);
            auto *src = builder_->CreateGEP(
                elementLLVMType,
                typedData,
                builder_->CreateAdd(indexValue, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1)));
            auto *dst = builder_->CreateInBoundsGEP(elementLLVMType, typedData, indexValue);
            auto elementSize = module_->getDataLayout().getTypeAllocSize(elementLLVMType);
            auto *bytes = builder_->CreateMul(
                afterCount,
                llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), static_cast<std::uint64_t>(elementSize)));
            auto dstFacts = internal::derivePointerFactsFromValue(module_->getDataLayout(), dst, elementLLVMType);
            auto srcFacts = internal::derivePointerFactsFromValue(module_->getDataLayout(), src, elementLLVMType);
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
                                       dst,
                                       dstFacts,
                                       src,
                                       srcFacts,
                                       bytes,
                                       internal::ByteTransferSemantics::MayOverlap,
                                       "array.remove.move");
            builder_->CreateBr(doneBlock);

            builder_->SetInsertPoint(doneBlock);
            storeArraySizeValue(
                arrayAddress,
                builder_->CreateSub(currentSize, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1)));
            return llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 0);
        }
        if (const auto *mapLiteral = dynamic_cast<const ast::MapLiteralExpr *>(&expr))
        {
            return emitMapLiteralValue(*mapLiteral, expr.inferredType);
        }
        if (const auto *mapEntry = dynamic_cast<const ast::MapEntryLiteralExpr *>(&expr))
        {
            (void)mapEntry;
            core::throwDiagnostic(expr.location, "map entry literals must be used inside a map literal or Map operation");
        }
        if (const auto *pop = dynamic_cast<const ast::ArrayPopExpr *>(&expr))
        {
            auto *arrayAddress = emitAddressOf(*pop->array);
            const auto arrayType = pop->array->inferredType;
            auto *currentSize = emitArraySizeValue(arrayAddress);

            auto *hasElements = builder_->CreateICmpUGT(
                currentSize,
                llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0));

            (void)emitTrapIf(*builder_, *module_, context_, currentFunction_, hasElements);

            auto elementType = makeArrayElementType(arrayType);
            auto *elementLLVMType = toLLVMType(elementType);
            auto *dataPtr = emitArrayDataPointer(arrayAddress, arrayType);
            auto *typedData = builder_->CreatePointerCast(dataPtr, llvm::PointerType::get(context_, 0));

            auto *lastIndex = builder_->CreateSub(
                currentSize,
                llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1));

            auto *lastSlot = builder_->CreateGEP(elementLLVMType, typedData, lastIndex);
            builder_->CreateStore(llvm::Constant::getNullValue(elementLLVMType), lastSlot);

            storeArraySizeValue(
                arrayAddress,
                lastIndex);

            return llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 0);
        }
        if (const auto *v = dynamic_cast<const ast::VariadicSizeExpr *>(&expr))
        {
            auto *sizeAlloca = lookupLocal(v->name + "_size", expr.location);
            return builder_->CreateLoad(sizeAlloca->getAllocatedType(), sizeAlloca, v->name + ".size");
        }
        if (const auto *v = dynamic_cast<const ast::VariadicIndexExpr *>(&expr))
        {
            auto *baseAlloca = lookupLocal(v->name + "_data", expr.location);
            auto *base = builder_->CreateLoad(llvm::PointerType::get(context_, 0), baseAlloca, v->name + ".data");
            llvm::Value *index = emitExpr(*v->index);
            index = builder_->CreateIntCast(index, llvm::Type::getInt64Ty(context_), false);
            auto *payloadIndex = builder_->CreateAdd(builder_->CreateMul(index, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 2)), llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1));
            auto *ptr = builder_->CreateGEP(llvm::Type::getInt64Ty(context_), base, payloadIndex);
            auto *raw = builder_->CreateLoad(llvm::Type::getInt64Ty(context_), ptr);
            if (expr.inferredType.kind != core::BuiltinTypeKind::Unknown)
                return castValue(raw, core::TypeRef{core::BuiltinTypeKind::UInt, ""}, expr.inferredType);
            return raw;
        }
        if (const auto *literal = dynamic_cast<const ast::DoubleLiteralExpr *>(&expr))
            return llvm::ConstantFP::get(toLLVMType(expr.inferredType), literal->value);
        if (const auto *literal = dynamic_cast<const ast::BoolLiteralExpr *>(&expr))
            return llvm::ConstantInt::get(toLLVMType(expr.inferredType), literal->value ? 1 : 0, false);
        if (const auto *literal = dynamic_cast<const ast::CharLiteralExpr *>(&expr))
            return llvm::ConstantInt::get(toLLVMType(expr.inferredType), literal->value, false);
        if (const auto *literal = dynamic_cast<const ast::StringLiteralExpr *>(&expr))
        {
            auto *ptr = builder_->CreateGlobalStringPtr(escapeString(literal->value));
            return builder_->CreatePointerCast(ptr, llvm::PointerType::get(context_, 0), "str.lit.ptr");
        }
        if (const auto *interpolated = dynamic_cast<const ast::InterpolatedStringExpr *>(&expr))
            return emitInterpolatedStringValue(*interpolated);
        if (const auto *variable = dynamic_cast<const ast::VariableExpr *>(&expr))
        {
            if (llvm::Value *overrideValue = lookupScalarValueOverride(variable->name))
            {
                if (expr.inferredType.kind == core::BuiltinTypeKind::Unknown)
                    return overrideValue;
                const auto overrideType = lookupLocalType(variable->name, variable->location);
                return castValue(overrideValue, overrideType, expr.inferredType);
            }

            bool foundLocal = false;
            llvm::AllocaInst *alloca = nullptr;
            core::TypeRef storageType{};
            for (auto it = localScopes_.rbegin(); it != localScopes_.rend(); ++it)
            {
                if (const auto found = it->find(variable->name); found != it->end())
                {
                    alloca = found->second;
                    foundLocal = true;
                    break;
                }
            }
            if (foundLocal)
            {
                storageType = lookupLocalType(variable->name, variable->location);
                llvm::Value *loaded = builder_->CreateLoad(alloca->getAllocatedType(), alloca, variable->name + ".load");
                if (storageType.isClass() && !storageType.structRef && alloca->getAllocatedType()->isPointerTy())
                    loaded = builder_->CreateLoad(toLLVMType(storageType), loaded, variable->name + ".objload");
                if (expr.inferredType.kind != core::BuiltinTypeKind::Unknown && storageType != expr.inferredType)
                    return castValue(loaded, storageType, expr.inferredType);
                if (storageType.kind == core::BuiltinTypeKind::Unknown && expr.inferredType.kind != core::BuiltinTypeKind::Unknown)
                    return castValue(loaded, storageType, expr.inferredType);
                return loaded;
            }
            if (const auto globalIt = globals_.find(variable->name); globalIt != globals_.end())
            {
                if (const auto symIt = globalSymbolNames_.find(variable->name);
                    symIt != globalSymbolNames_.end() && externalGlobalSymbols_.contains(symIt->second) && !manualLinkGlobalSymbols_.contains(symIt->second))
                    usedExternCSymbols_.insert(symIt->second);
                llvm::Value *loaded = builder_->CreateLoad(globalIt->second->getValueType(), globalIt->second, variable->name + ".gload");
                const auto globalTypeIt = globalTypes_.find(variable->name);
                if (globalTypeIt == globalTypes_.end())
                    core::throwDiagnostic(variable->location, "unknown global storage type in codegen: " + variable->name);
                const auto storageType = globalTypeIt->second;
                if (expr.inferredType.kind != core::BuiltinTypeKind::Unknown && storageType != expr.inferredType)
                    return castValue(loaded, storageType, expr.inferredType);
                if (storageType.kind == core::BuiltinTypeKind::Unknown && expr.inferredType.kind != core::BuiltinTypeKind::Unknown)
                    return castValue(loaded, storageType, expr.inferredType);
                return loaded;
            }
            if (expr.inferredType.isClass())
            {
                const auto classIt = classes_.find(expr.inferredType.name);
                if (classIt != classes_.end() && classIt->second.isStatic && classIt->second.staticInstance != nullptr)
                    return builder_->CreateLoad(classIt->second.type, classIt->second.staticInstance, variable->name + ".static.load");
            }
            if (const auto enumPos = variable->name.rfind("::"); enumPos != std::string::npos)
            {
                const std::string enumOwner = variable->name.substr(0, enumPos);
                const std::string enumItem = variable->name.substr(enumPos + 2);

                auto lookupEnumItem = [&](const std::string &owner) -> std::optional<std::int64_t>
                {
                    if (owner.empty())
                        return std::nullopt;
                    if (const auto enumIt = enums_.find(owner); enumIt != enums_.end())
                    {
                        if (const auto itemIt = enumIt->second.find(enumItem); itemIt != enumIt->second.end())
                            return itemIt->second;
                    }
                    return std::nullopt;
                };

                if (const auto value = lookupEnumItem(enumOwner))
                    return llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), static_cast<std::uint64_t>(*value), true);
                if (const auto ownerLeafPos = enumOwner.rfind("::"); ownerLeafPos != std::string::npos)
                {
                    if (const auto value = lookupEnumItem(enumOwner.substr(ownerLeafPos + 2)))
                        return llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), static_cast<std::uint64_t>(*value), true);
                }
            }
            core::throwDiagnostic(variable->location, "unknown variable: " + variable->name);
        }
        if (const auto *member = dynamic_cast<const ast::MemberExpr *>(&expr))
        {
            if (const auto *var = dynamic_cast<const ast::VariableExpr *>(member->object.get()))
            {
                auto lookupEnum = [&](const std::string &owner) -> const decltype(enums_)::mapped_type *
                {
                    if (owner.empty())
                        return nullptr;
                    if (const auto enumIt = enums_.find(owner); enumIt != enums_.end())
                        return &enumIt->second;
                    return nullptr;
                };

                const auto *enumItems = lookupEnum(var->name);
                if (enumItems == nullptr)
                {
                    if (const auto ownerLeafPos = var->name.rfind("::"); ownerLeafPos != std::string::npos)
                        enumItems = lookupEnum(var->name.substr(ownerLeafPos + 2));
                }
                if (enumItems != nullptr)
                {
                    const auto itemIt = enumItems->find(member->member);
                    if (itemIt == enumItems->end())
                        core::throwDiagnostic(member->location, "unknown enum item: " + member->member);
                    return llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), static_cast<std::uint64_t>(itemIt->second), true);
                }
            }
            if (member->object->inferredType.isString())
            {
                auto *strValue = castValue(emitExpr(*member->object), member->object->inferredType, core::TypeRef{core::BuiltinTypeKind::String, ""});
                if (member->member == "buffer" || member->member == "data")
                    return builder_->CreatePointerCast(strValue, llvm::PointerType::get(context_, 0), member->member + ".load");
                if (member->member == "length" || member->member == "len")
                {
                    auto *ptr = builder_->CreatePointerCast(strValue, llvm::PointerType::get(context_, 0), member->member + ".len.ptr");
                    auto *empty = builder_->CreateGlobalStringPtr("");
                    auto *isNull = builder_->CreateICmpEQ(ptr, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(llvm::PointerType::get(context_, 0))), member->member + ".len.null");
                    auto *safe = builder_->CreateSelect(isNull, empty, ptr, member->member + ".len.safe");
                    auto *len64 = builder_->CreateCall(getOrCreateStrlen(), {safe}, member->member + ".len");
                    auto *len32 = emitCheckedIntCast(*builder_, context_, len64, llvm::Type::getInt32Ty(context_), false, member->member + ".len32");
                    return castValue(len32, core::TypeRef{core::BuiltinTypeKind::Int, ""}, expr.inferredType);
                }
                core::throwDiagnostic(member->location, "unknown field: " + member->member);
            }
            auto objectType = member->object->inferredType;
            if (objectType.kind != core::BuiltinTypeKind::Class || objectType.name.empty() || !objectType.genericArguments.empty())
                objectType = resolveObjectClassType(*member->object);
            const auto &layout = requireClassLayoutByName(classes_, objectType.name, member->location, "member access");
            if (const auto staticField = layout.staticFields.find(member->member); staticField != layout.staticFields.end())
            {
                usedExternCSymbols_.insert(staticField->second->getName().str());
                return builder_->CreateLoad(toLLVMType(expr.inferredType), staticField->second, member->member + ".extern.load");
            }
            auto *fieldPtr = emitObjectPointer(*member->object);
            const auto fieldIndexIt = layout.fieldIndices.find(member->member);
            if (fieldIndexIt == layout.fieldIndices.end())
                core::throwDiagnostic(member->location, "unknown field in codegen: " + member->member);
            const auto fieldIndex = fieldIndexIt->second;
            auto *memberPtr = builder_->CreateStructGEP(layout.type, fieldPtr, static_cast<unsigned>(fieldIndex), member->member + ".ptr");
            return builder_->CreateLoad(toLLVMType(expr.inferredType), memberPtr, member->member + ".load");
        }
        if (const auto *objectInit = dynamic_cast<const ast::ObjectInitExpr *>(&expr))
        {
            const auto &layout = requireClassLayoutByName(classes_, objectInit->targetType.name, objectInit->location, "object init");
            llvm::Value *result = emitDefaultClassValue(objectInit->targetType);
            for (std::size_t i = 0; i < objectInit->fieldNames.size(); ++i)
            {
                const auto &fieldName = objectInit->fieldNames[i];
                auto *value = emitExpr(*objectInit->fieldValues[i]);
                const auto fieldTypeIt = layout.fieldTypes.find(fieldName);
                const auto fieldIndexIt = layout.fieldIndices.find(fieldName);
                if (fieldTypeIt == layout.fieldTypes.end() || fieldIndexIt == layout.fieldIndices.end())
                    core::throwDiagnostic(objectInit->location, "unknown field in codegen: " + fieldName);
                const auto &fieldType = fieldTypeIt->second;
                value = castValue(value, objectInit->fieldValues[i]->inferredType, fieldType);
                result = builder_->CreateInsertValue(result, value, {static_cast<unsigned>(fieldIndexIt->second)}, fieldName + ".inline.init");
            }
            return result;
        }

        if (const auto *aggregate = dynamic_cast<const ast::AggregateMemberInitExpr *>(&expr))
        {
            const auto &layout = requireClassLayoutByName(classes_, aggregate->targetType.name, aggregate->location, "aggregate init");
            const auto fieldTypeIt = layout.fieldTypes.find(aggregate->member);
            const auto fieldIndexIt = layout.fieldIndices.find(aggregate->member);
            if (fieldTypeIt == layout.fieldTypes.end() || fieldIndexIt == layout.fieldIndices.end())
                core::throwDiagnostic(aggregate->location, "unknown field in codegen: " + aggregate->member);
            llvm::Value *result = emitDefaultClassValue(aggregate->targetType);
            auto *value = emitExpr(*aggregate->value);
            const auto &fieldType = fieldTypeIt->second;
            value = castValue(value, aggregate->value->inferredType, fieldType);
            return builder_->CreateInsertValue(result, value, {static_cast<unsigned>(fieldIndexIt->second)}, aggregate->member + ".ret.init");
        }
        if (const auto *ternary = dynamic_cast<const ast::TernaryExpr *>(&expr))
        {
            llvm::Value *condition = emitExpr(*ternary->condition);
            if (condition->getType()->isIntegerTy() && !condition->getType()->isIntegerTy(1))
            {
                condition = builder_->CreateICmpNE(condition, llvm::ConstantInt::get(condition->getType(), 0), "ternary.cond.bool");
            }
            else if (condition->getType()->isPointerTy())
            {
                condition = builder_->CreateICmpNE(condition, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(condition->getType())), "ternary.cond.bool");
            }

            auto *thenBlock = llvm::BasicBlock::Create(context_, "ternary.then", currentFunction_);
            auto *elseBlock = llvm::BasicBlock::Create(context_, "ternary.else", currentFunction_);
            auto *mergeBlock = llvm::BasicBlock::Create(context_, "ternary.merge", currentFunction_);

            builder_->CreateCondBr(condition, thenBlock, elseBlock);

            builder_->SetInsertPoint(thenBlock);
            llvm::Value *thenValue = emitExpr(*ternary->thenExpr);
            thenValue = castValue(thenValue, ternary->thenExpr->inferredType, expr.inferredType);
            auto *thenEnd = builder_->GetInsertBlock();
            if (thenEnd->getTerminator() == nullptr)
                builder_->CreateBr(mergeBlock);

            builder_->SetInsertPoint(elseBlock);
            llvm::Value *elseValue = emitExpr(*ternary->elseExpr);
            elseValue = castValue(elseValue, ternary->elseExpr->inferredType, expr.inferredType);
            auto *elseEnd = builder_->GetInsertBlock();
            if (elseEnd->getTerminator() == nullptr)
                builder_->CreateBr(mergeBlock);

            builder_->SetInsertPoint(mergeBlock);
            auto *phi = builder_->CreatePHI(toLLVMType(expr.inferredType), 2, "ternary.result");
            phi->addIncoming(thenValue, thenEnd);
            phi->addIncoming(elseValue, elseEnd);
            return phi;
        }
        if (const auto *ifExpr = dynamic_cast<const ast::IfExpr *>(&expr))
        {
            llvm::Value *condition = emitExpr(*ifExpr->condition);
            if (condition->getType()->isIntegerTy() && !condition->getType()->isIntegerTy(1))
                condition = builder_->CreateICmpNE(condition, llvm::ConstantInt::get(condition->getType(), 0), "ifexpr.cond.bool");
            else if (condition->getType()->isPointerTy())
                condition = builder_->CreateICmpNE(condition, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(condition->getType())), "ifexpr.cond.bool");

            auto *thenBlock = llvm::BasicBlock::Create(context_, "ifexpr.then", currentFunction_);
            auto *mergeBlock = llvm::BasicBlock::Create(context_, "ifexpr.merge", currentFunction_);
            auto *elseBlock = ifExpr->elseExpr != nullptr ? llvm::BasicBlock::Create(context_, "ifexpr.else", currentFunction_) : mergeBlock;

            builder_->CreateCondBr(condition, thenBlock, elseBlock);

            builder_->SetInsertPoint(thenBlock);
            llvm::Value *thenValue = emitExpr(*ifExpr->thenExpr);
            if (!expr.inferredType.isVoid())
                thenValue = castValue(thenValue, ifExpr->thenExpr->inferredType, expr.inferredType);
            auto *thenEnd = builder_->GetInsertBlock();
            if (thenEnd->getTerminator() == nullptr)
                builder_->CreateBr(mergeBlock);

            llvm::Value *elseValue = nullptr;
            llvm::BasicBlock *elseEnd = nullptr;
            if (ifExpr->elseExpr != nullptr)
            {
                builder_->SetInsertPoint(elseBlock);
                elseValue = emitExpr(*ifExpr->elseExpr);
                if (!expr.inferredType.isVoid())
                    elseValue = castValue(elseValue, ifExpr->elseExpr->inferredType, expr.inferredType);
                elseEnd = builder_->GetInsertBlock();
                if (elseEnd->getTerminator() == nullptr)
                    builder_->CreateBr(mergeBlock);
            }

            builder_->SetInsertPoint(mergeBlock);
            if (expr.inferredType.isVoid() || ifExpr->elseExpr == nullptr)
                return llvm::PoisonValue::get(llvm::Type::getInt8Ty(context_));

            auto *phi = builder_->CreatePHI(toLLVMType(expr.inferredType), 2, "ifexpr.result");
            phi->addIncoming(thenValue, thenEnd);
            phi->addIncoming(elseValue, elseEnd);
            return phi;
        }

        if (const auto *method = dynamic_cast<const ast::MethodCallExpr *>(&expr))
        {
            auto classType = method->object->inferredType;
            if (classType.kind != core::BuiltinTypeKind::Class || classType.name.empty())
                classType = resolveObjectClassType(*method->object);
            const ClassLayout *layoutPtr = nullptr;
            if (classType.kind == core::BuiltinTypeKind::Class)
            {
                if (const auto it = classes_.find(classType.name); it != classes_.end())
                    layoutPtr = &it->second;
            }

            auto emitTextLikeData = [&]() -> llvm::Value *
            {
                if (isBuiltinTextScalar(classType))
                {
                    auto *stringValue = emitExpr(*method->object);
                    return castValue(stringValue, classType, core::TypeRef{core::BuiltinTypeKind::String, ""});
                }
                if (layoutPtr != nullptr && isTextLikeClassLayout(*layoutPtr))
                {
                    const auto dataField = detectTextDataField(*layoutPtr);
                    if (!dataField.empty() && layoutPtr->fieldIndices.contains(dataField))
                    {
                        auto *objectPtr = emitObjectPointer(*method->object);
                        auto *fieldPtr = builder_->CreateStructGEP(layoutPtr->type, objectPtr, static_cast<unsigned>(layoutPtr->fieldIndices.at(dataField)), dataField + ".str.ptr");
                        const auto fieldType = layoutPtr->fieldTypes.at(dataField);
                        if (fieldType.isPointer())
                            return builder_->CreateLoad(toLLVMType(fieldType), fieldPtr, dataField + ".str.load");
                    }
                }
                return nullptr;
            };

            const auto materializeStrArgumentPointer = [&](const ast::Expr &argumentExpr,
                                                          llvm::Value *value,
                                                          const core::TypeRef &fromType,
                                                          const std::string &baseName) -> llvm::Value *
            {
                (void)argumentExpr;
                (void)baseName;
                return castValue(value, fromType, core::TypeRef{core::BuiltinTypeKind::String, ""});
            };

            const auto textLikeRole = layoutPtr != nullptr ? inferStructMethodRoleFromCallSite(*layoutPtr, *method) : InferredStructMethodRole::None;
            if (classType.isString())
            {
                auto *strValue = castValue(emitExpr(*method->object), method->object->inferredType, core::TypeRef{core::BuiltinTypeKind::String, ""});
                if (method->arguments.empty() && (method->method == "data" || method->method == "ptr"))
                    return builder_->CreatePointerCast(strValue, llvm::PointerType::get(context_, 0), "str.method.ptr");
                if (method->arguments.empty() && (method->method == "len" || method->method == "length"))
                {
                    auto *ptr = builder_->CreatePointerCast(strValue, llvm::PointerType::get(context_, 0), "str.method.len.ptr");
                    auto *empty = builder_->CreateGlobalStringPtr("");
                    auto *isNull = builder_->CreateICmpEQ(ptr, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(llvm::PointerType::get(context_, 0))), "str.method.len.null");
                    auto *safe = builder_->CreateSelect(isNull, empty, ptr, "str.method.len.safe");
                    auto *len64 = builder_->CreateCall(getOrCreateStrlen(), {safe}, "str.method.len");
                    auto *len32 = emitCheckedIntCast(*builder_, context_, len64, llvm::Type::getInt32Ty(context_), false, "str.method.len32");
                    return castValue(len32, core::TypeRef{core::BuiltinTypeKind::Int, ""}, expr.inferredType);
                }
            }

            if (isTextLikeType(layoutPtr, classType))
            {
                const bool textDataAccessor = method->arguments.empty() &&
                                                (textLikeRole == InferredStructMethodRole::StorageAccessor ||
                                                 (isBuiltinTextScalar(classType) && expr.inferredType.isPointer()));
                if (textDataAccessor)
                {
                    auto *stringValue = emitTextLikeData();
                    if (stringValue != nullptr)
                        return builder_->CreatePointerCast(stringValue, toLLVMType(expr.inferredType), "str.data");
                }
                const bool textSizeAccessor = method->arguments.empty() &&
                                                (textLikeRole == InferredStructMethodRole::SizeAccessor ||
                                                 (isBuiltinTextScalar(classType) && expr.inferredType.isNumeric()));
                if (textSizeAccessor)
                {
                    if (layoutPtr != nullptr)
                    {
                        const auto lengthField = detectTextLengthField(*layoutPtr);
                        if (!lengthField.empty() && layoutPtr->fieldIndices.contains(lengthField))
                        {
                            auto *objectPtr = emitObjectPointer(*method->object);
                            auto *sizePtr = builder_->CreateStructGEP(layoutPtr->type, objectPtr, static_cast<unsigned>(layoutPtr->fieldIndices.at(lengthField)), lengthField + ".str.len.ptr");
                            const auto sizeType = layoutPtr->fieldTypes.at(lengthField);
                            auto *loaded = builder_->CreateLoad(toLLVMType(sizeType), sizePtr, lengthField + ".str.len.load");
                            return castValue(loaded, sizeType, expr.inferredType);
                        }
                    }
                    auto *stringValue = emitTextLikeData();
                    if (stringValue != nullptr)
                    {
                        auto *length = builder_->CreateCall(getOrCreateStrlen(), {stringValue}, "str.len");
                        return castValue(length, core::TypeRef{core::BuiltinTypeKind::Long, ""}, expr.inferredType);
                    }
                }
            }

            const std::string ownerTypeName = classType.kind == core::BuiltinTypeKind::Class ? classType.name : core::toString(classType);
            std::string resolvedMethod = method->method;
            std::string resolvedMethodKey = method->resolvedOverloadKey;
            if (layoutPtr != nullptr && resolvedMethodKey.empty() && !layoutPtr->methods.contains(resolvedMethod) && resolvedMethod == "init")
            {
                const std::string ctorName = shortClassName(classType.name);
                if (layoutPtr->methods.contains(ctorName) && !layoutPtr->methods.at(ctorName)->isStatic)
                    resolvedMethod = ctorName;
            }
            const ast::MemberFunctionDecl *resolvedLayoutMethod = nullptr;
            if (layoutPtr != nullptr)
            {
                if (!resolvedMethodKey.empty())
                {
                    if (const auto it = layoutPtr->methodsByOverloadKey.find(resolvedMethodKey); it != layoutPtr->methodsByOverloadKey.end())
                        resolvedLayoutMethod = it->second;
                }
                if (resolvedLayoutMethod == nullptr)
                {
                    if (const auto it = layoutPtr->methods.find(resolvedMethod); it != layoutPtr->methods.end())
                        resolvedLayoutMethod = it->second;
                }
                if (resolvedLayoutMethod == nullptr)
                {
                    if (const auto qualifier = resolvedMethod.rfind("::"); qualifier != std::string::npos)
                    {
                        const auto shortName = resolvedMethod.substr(qualifier + 2);
                        if (const auto it = layoutPtr->methods.find(shortName); it != layoutPtr->methods.end())
                            resolvedLayoutMethod = it->second;
                    }
                }
            }
            const bool hasDirectMethod = resolvedLayoutMethod != nullptr;

            std::string freeMethodName = ownerTypeName + "::" + resolvedMethod;
            if (layoutPtr != nullptr && !hasDirectMethod && resolvedMethod.find("::") != std::string::npos && (functions_.contains(resolvedMethod) || (!resolvedMethodKey.empty() && functions_.contains(resolvedMethodKey))))
                freeMethodName = resolvedMethod;

            std::string freeMethodLookupKey = !resolvedMethodKey.empty() ? resolvedMethodKey : freeMethodName;
            if (!functions_.contains(freeMethodLookupKey) && functions_.contains(freeMethodName))
                freeMethodLookupKey = freeMethodName;
            const auto freeMethodIt = functions_.find(freeMethodLookupKey);
            const bool hasFreeMethod = freeMethodIt != functions_.end();
            const std::vector<core::TypeRef> *freeParameterTypes = nullptr;
            if (hasFreeMethod)
            {
                if (const auto parameterIt = functionParameterTypes_.find(freeMethodLookupKey); parameterIt != functionParameterTypes_.end())
                    freeParameterTypes = &parameterIt->second;
                else
                    core::throwDiagnostic(method->location, "missing function parameter metadata in codegen: " + freeMethodLookupKey);
            }

            const auto isUnresolvedTypeObject = [&]() -> bool
            {
                const auto *objectVar = dynamic_cast<const ast::VariableExpr *>(method->object.get());
                if (objectVar == nullptr || !method->object->inferredType.isClass())
                    return false;
                for (auto it = localScopes_.rbegin(); it != localScopes_.rend(); ++it)
                {
                    if (it->contains(objectVar->name))
                        return false;
                }
                if (globals_.contains(objectVar->name))
                    return false;
                return canonicalClassFamilyName(method->object->inferredType.name) == canonicalClassFamilyName(classType.name);
            };

            const auto emitFreeMethodSelfValue = [&](const core::TypeRef &selfType) -> llvm::Value *
            {
                const auto isAddressableMethodObject = [&]() -> bool
                {
                    const ast::Expr *objectExpr = method->object.get();
                    while (const auto *paren = dynamic_cast<const ast::ParenExpr *>(objectExpr))
                        objectExpr = paren->operand.get();
                    return dynamic_cast<const ast::VariableExpr *>(objectExpr) != nullptr ||
                           dynamic_cast<const ast::MemberExpr *>(objectExpr) != nullptr ||
                           dynamic_cast<const ast::IndexExpr *>(objectExpr) != nullptr;
                };

                if (isUnresolvedTypeObject())
                {
                    if ((selfType.kind == core::BuiltinTypeKind::Class && selfType.structRef) ||
                        (selfType.isPointer() && selfType.pointeeType().kind == core::BuiltinTypeKind::Class))
                    {
                        auto *temporary = createEntryAlloca(currentFunction_, toLLVMType(method->object->inferredType), classType.name + ".type.self");
                        builder_->CreateStore(emitDefaultClassValue(method->object->inferredType), temporary);
                        return builder_->CreatePointerCast(temporary, toLLVMType(selfType), classType.name + ".type.self.cast");
                    }
                    auto *defaultValue = emitDefaultClassValue(method->object->inferredType);
                    return castValue(defaultValue, method->object->inferredType, selfType);
                }

                if (selfType.isPointer())
                {
                    const auto pointee = selfType.pointeeType();
                    if (pointee.isString())
                    {
                        if (method->object->inferredType.isString() && isAddressableMethodObject())
                            return emitAddressOf(*method->object);
                        auto *strValue = castValue(emitExpr(*method->object), method->object->inferredType, core::TypeRef{core::BuiltinTypeKind::String, ""});
                        auto *temporary = createEntryAlloca(currentFunction_, toLLVMType(core::TypeRef{core::BuiltinTypeKind::String, ""}), classType.name + ".type.str.self");
                        builder_->CreateStore(strValue, temporary);
                        return builder_->CreatePointerCast(temporary, toLLVMType(selfType), classType.name + ".type.str.self.cast");
                    }

                    const bool objectAlreadyPointerLike = method->object->inferredType.isPointer() || method->object->inferredType.isString();
                    const bool pointeeMatchesObject =
                        method->object->inferredType == pointee ||
                        core::isImplicitlyConvertible(method->object->inferredType, pointee) ||
                        (method->object->inferredType.kind == core::BuiltinTypeKind::Class && pointee.kind == core::BuiltinTypeKind::Class &&
                         canonicalClassFamilyName(method->object->inferredType.name) == canonicalClassFamilyName(pointee.name));
                    if (!objectAlreadyPointerLike && isAddressableMethodObject() && pointeeMatchesObject)
                    {
                        auto addressType = method->object->inferredType;
                        ++addressType.pointerDepth;
                        auto *address = emitAddressOf(*method->object);
                        return castValue(address, addressType, selfType);
                    }
                }

                llvm::Value *selfValue = nullptr;
                if ((selfType.kind == core::BuiltinTypeKind::Class && selfType.structRef) ||
                    (selfType.isPointer() && selfType.pointeeType().kind == core::BuiltinTypeKind::Class))
                {
                    selfValue = emitObjectPointer(*method->object);
                }
                else
                {
                    selfValue = emitExpr(*method->object);
                }
                return castValue(selfValue, method->object->inferredType, selfType);
            };

            if (layoutPtr == nullptr)
            {
                if (hasFreeMethod)
                {
                    auto *callee = freeMethodIt->second;
                    const auto &parameterTypes = *freeParameterTypes;
                    std::vector<llvm::Value *> args;
                    if (!parameterTypes.empty())
                        args.push_back(emitFreeMethodSelfValue(parameterTypes.front()));

                    for (std::size_t i = 0; i < method->arguments.size(); ++i)
                    {
                        llvm::Value *value = emitExpr(*method->arguments[i]);
                        if ((i + 1) < parameterTypes.size())
                        {
                            if (parameterTypes[i + 1].isString())
                                value = materializeStrArgumentPointer(*method->arguments[i], value, method->arguments[i]->inferredType, freeMethodName + ".arg" + std::to_string(i));
                            else
                                value = castValue(value, method->arguments[i]->inferredType, parameterTypes[i + 1]);
                        }
                        args.push_back(value);
                    }

                    if (callee->isDeclaration())
                    {
                        const auto symbolIt = functionSymbolNames_.find(freeMethodLookupKey);
                        if (symbolIt != functionSymbolNames_.end() && !manualLinkFunctionSymbols_.contains(symbolIt->second))
                            usedExternCSymbols_.insert(symbolIt->second);
                    }

                    const auto displayNamePos = freeMethodName.rfind("::");
                    const std::string displayName = displayNamePos == std::string::npos ? freeMethodName : freeMethodName.substr(displayNamePos + 2);
                    return builder_->CreateCall(callee, args, callee->getReturnType()->isVoidTy() ? "" : displayName + ".call");
                }
                core::throwDiagnostic(expr.location, "method call requires a type object");
            }
            const auto &layout = *layoutPtr;

            const auto storageField = detectIndexedStorageField(layout);
            const auto sizeField = detectIndexedSizeField(layout);
            const auto inferredRole = resolvedLayoutMethod != nullptr
                                          ? inferStructMethodRole(layout, *resolvedLayoutMethod)
                                          : inferStructMethodRoleFromCallSite(layout, *method);
            const bool canFastPathIndexedFreeMethod =
                !hasDirectMethod &&
                hasFreeMethod &&
                freeParameterTypes != nullptr &&
                !freeParameterTypes->empty() &&
                (inferredRole == InferredStructMethodRole::StorageAccessor ||
                 inferredRole == InferredStructMethodRole::SizeAccessor ||
                 inferredRole == InferredStructMethodRole::IndexedGetter ||
                 inferredRole == InferredStructMethodRole::AppendOne) &&
                ((freeParameterTypes->front().kind == core::BuiltinTypeKind::Class &&
                  canonicalClassFamilyName(freeParameterTypes->front().name) == canonicalClassFamilyName(classType.name)) ||
                 (freeParameterTypes->front().isPointer() &&
                  freeParameterTypes->front().pointeeType().kind == core::BuiltinTypeKind::Class &&
                  canonicalClassFamilyName(freeParameterTypes->front().pointeeType().name) == canonicalClassFamilyName(classType.name)));
            if ((!hasDirectMethod || canFastPathIndexedFreeMethod) && !storageField.empty())
            {
                const auto fieldTypeIt = layout.fieldTypes.find(storageField);
                if (fieldTypeIt != layout.fieldTypes.end())
                {
                    const auto &storageType = fieldTypeIt->second;
                    auto *objectPtr = emitObjectPointer(*method->object);
                    const auto fieldIndex = layout.fieldIndices.at(storageField);
                    auto *fieldPtr = builder_->CreateStructGEP(layout.type, objectPtr, static_cast<unsigned>(fieldIndex), storageField + ".fast.ptr");

                    if (inferredRole == InferredStructMethodRole::SizeAccessor && method->arguments.empty() && !sizeField.empty() && layout.fieldIndices.contains(sizeField))
                    {
                        if (const auto *readCache = lookupActiveReadCache(*method->object))
                        {
                            if (readCache->cachedSize != nullptr)
                                return castValue(readCache->cachedSize, core::TypeRef{core::BuiltinTypeKind::Long, ""}, expr.inferredType);
                        }
                        auto *sizePtr = builder_->CreateStructGEP(layout.type, objectPtr, static_cast<unsigned>(layout.fieldIndices.at(sizeField)), "struct.len.ptr");
                        auto sizeType = layout.fieldTypes.at(sizeField);
                        auto *loaded = builder_->CreateLoad(toLLVMType(sizeType), sizePtr, "struct.len.load");
                        return castValue(loaded, sizeType, expr.inferredType);
                    }
                    if (inferredRole == InferredStructMethodRole::StorageAccessor && method->arguments.empty())
                    {
                        if (const auto *readCache = lookupActiveReadCache(*method->object))
                        {
                            if (readCache->cachedData != nullptr)
                                return castValue(readCache->cachedData, readCache->arrayType, expr.inferredType);
                        }
                        if (storageType.isPointer())
                            return builder_->CreateLoad(toLLVMType(storageType), fieldPtr, "struct.data.load");
                        if (storageType.isArray())
                            return emitArrayDataPointer(fieldPtr, storageType);
                    }
                    if (inferredRole == InferredStructMethodRole::IndexedGetter && method->arguments.size() == 1)
                    {
                        const auto indexType = method->arguments.front() != nullptr ? method->arguments.front()->inferredType : core::TypeRef{};
                        if (indexType.isInt() || indexType.isUInt())
                        {
                            const LoopArrayReadCache *readCache = nullptr;
                        if (const auto *indexVar = dynamic_cast<const ast::VariableExpr *>(stripParenExpr(*method->arguments[0])))
                            readCache = lookupActiveReadCache(*method->object, &indexVar->name);

                        auto *indexValue = emitExpr(*method->arguments[0]);
                        indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);
                        if (storageType.isPointer())
                        {
                            auto elementType = storageType.pointeeType();
                            auto *basePtr = readCache != nullptr && readCache->cachedData != nullptr
                                                ? readCache->cachedData
                                                : builder_->CreateLoad(toLLVMType(storageType), fieldPtr, "struct.get.base");
                            if (readCache == nullptr && !sizeField.empty() && layout.fieldIndices.contains(sizeField))
                            {
                                const auto sizeType = layout.fieldTypes.at(sizeField);
                                auto *sizePtr = builder_->CreateStructGEP(layout.type, objectPtr, static_cast<unsigned>(layout.fieldIndices.at(sizeField)), "struct.get.size.ptr");
                                auto *loadedSize = builder_->CreateLoad(toLLVMType(sizeType), sizePtr, "struct.get.size.raw");
                                auto *currentSize = builder_->CreateIntCast(loadedSize, llvm::Type::getInt64Ty(context_), !sizeType.isUInt(), "struct.get.size.i64");
                                auto *indexInRange = builder_->CreateICmpULT(indexValue, currentSize);
                                (void)emitTrapIf(*builder_, *module_, context_, currentFunction_, indexInRange);
                            }
                            auto *elementLLVMType = toLLVMType(elementType);
                            auto *typedBase = emitArrayTypedData(*builder_, basePtr, elementLLVMType);
                            auto *elementPtr = builder_->CreateInBoundsGEP(elementLLVMType, typedBase, indexValue, "struct.get.ptr");
                            const auto abiAlign = module_->getDataLayout().getABITypeAlign(elementLLVMType).value();
                            const auto minAlign = elementLLVMType->isIntegerTy(32) ? 4ULL : 1ULL;
                            const auto elementAlign = llvm::Align(std::max<std::uint64_t>(minAlign, std::min<std::uint64_t>(16, abiAlign)));
                            return builder_->CreateAlignedLoad(elementLLVMType, elementPtr, elementAlign, "struct.get");
                        }
                        if (storageType.isArray())
                        {
                            auto *currentSize = readCache != nullptr && readCache->cachedSize != nullptr
                                                    ? readCache->cachedSize
                                                    : emitArraySizeValue(fieldPtr);
                            auto *dataPtr = readCache != nullptr && readCache->cachedData != nullptr
                                                ? readCache->cachedData
                                                : emitArrayDataPointer(fieldPtr, storageType);
                            if (readCache == nullptr)
                            {
                                auto *indexInRange = builder_->CreateICmpULT(indexValue, currentSize);
                                (void)emitTrapIf(*builder_, *module_, context_, currentFunction_, indexInRange);
                            }
                            auto elementType = makeArrayElementType(storageType);
                            auto *elementLLVMType = toLLVMType(elementType);
                            auto *typedPtr = emitArrayTypedData(*builder_, dataPtr, elementLLVMType);
                            auto *elementPtr = builder_->CreateInBoundsGEP(elementLLVMType, typedPtr, indexValue, "struct.get.arr.ptr");
                            const auto abiAlign = module_->getDataLayout().getABITypeAlign(elementLLVMType).value();
                            const auto minAlign = elementLLVMType->isIntegerTy(32) ? 4ULL : 1ULL;
                            const auto elementAlign = llvm::Align(std::max<std::uint64_t>(minAlign, std::min<std::uint64_t>(16, abiAlign)));
                            return builder_->CreateAlignedLoad(elementLLVMType, elementPtr, elementAlign, "struct.get.arr");
                        }
                        }
                    }
                    if (inferredRole == InferredStructMethodRole::AppendOne && method->arguments.size() == 1 && storageType.isPointer())
                    {
                        if (const auto *pushCache = lookupActivePushCache(*method->object))
                        {
                            auto elementType = storageType.pointeeType();
                            llvm::Value *currentSize = nullptr;
                            if (!pushCache->skipPerPushSizeTracking)
                                currentSize = builder_->CreateLoad(llvm::Type::getInt64Ty(context_), pushCache->sizeCursor, "struct.push.cache.size");
                            auto *elementLLVMType = toLLVMType(elementType);
                            llvm::Value *slot = nullptr;
                            if (pushCache->ptrCursor != nullptr)
                            {
                                slot = builder_->CreateLoad(llvm::PointerType::get(context_, 0), pushCache->ptrCursor, "struct.push.cache.cursor");
                            }
                            else
                            {
                                auto *typedBase = emitArrayTypedData(*builder_, pushCache->cachedData, elementLLVMType);
                                slot = builder_->CreateInBoundsGEP(elementLLVMType, typedBase, currentSize, "struct.push.cache.ptr");
                            }
                            llvm::Value *stored = emitExpr(*method->arguments[0]);
                            stored = castValue(stored, method->arguments[0]->inferredType, elementType);
                            const auto slotAlign = llvm::Align(std::max<std::uint64_t>(1, std::min<std::uint64_t>(64, module_->getDataLayout().getABITypeAlign(elementLLVMType).value())));
                            builder_->CreateAlignedStore(stored, slot, slotAlign);
                            if (pushCache->ptrCursor != nullptr)
                            {
                                auto *nextPtr = builder_->CreateInBoundsGEP(elementLLVMType, slot, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1), "struct.push.cache.ptr.next");
                                builder_->CreateStore(nextPtr, pushCache->ptrCursor);
                            }
                            if (!pushCache->skipPerPushSizeTracking)
                            {
                                auto *nextSize = builder_->CreateNUWAdd(currentSize, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1), "struct.push.cache.next");
                                builder_->CreateStore(nextSize, pushCache->sizeCursor);
                            }
                            return emitValueOrDefault(expr.inferredType, nullptr);
                        }
                    }
                }
            }

            if (!hasDirectMethod)
            {
                if (hasFreeMethod)
                {
                    auto *callee = freeMethodIt->second;
                    const auto &parameterTypes = *freeParameterTypes;
                    std::vector<llvm::Value *> args;
                    if (!parameterTypes.empty())
                        args.push_back(emitFreeMethodSelfValue(parameterTypes.front()));

                    for (std::size_t i = 0; i < method->arguments.size(); ++i)
                    {
                        llvm::Value *value = emitExpr(*method->arguments[i]);
                        if ((i + 1) < parameterTypes.size())
                            value = castValue(value, method->arguments[i]->inferredType, parameterTypes[i + 1]);
                        args.push_back(value);
                    }

                    if (callee->isDeclaration())
                    {
                        const auto symbolIt = functionSymbolNames_.find(freeMethodLookupKey);
                        if (symbolIt != functionSymbolNames_.end() && !manualLinkFunctionSymbols_.contains(symbolIt->second))
                            usedExternCSymbols_.insert(symbolIt->second);
                    }

                    const auto displayNamePos = freeMethodName.rfind("::");
                    const std::string displayName = displayNamePos == std::string::npos ? freeMethodName : freeMethodName.substr(displayNamePos + 2);
                    return builder_->CreateCall(callee, args, callee->getReturnType()->isVoidTy() ? "" : displayName + ".call");
                }
            }

            const ast::MemberFunctionDecl *decl = resolvedLayoutMethod;
            if (decl == nullptr)
            {
                if (const auto methodIt = layout.methods.find(resolvedMethod); methodIt != layout.methods.end())
                    decl = methodIt->second;
                else
                    core::throwDiagnostic(method->location, "unknown method in codegen: " + resolvedMethod);
            }
            const auto mangled = mangleMethodName(classType.name, decl->name, decl->parameters);
            auto calleeIt = functions_.find(mangled);
            if (calleeIt == functions_.end())
                core::throwDiagnostic(method->location, "missing method body in codegen: " + mangled);
            auto *callee = calleeIt->second;

            if (!decl->isStatic && !storageField.empty())
            {
                const auto fieldTypeIt = layout.fieldTypes.find(storageField);
                if (fieldTypeIt != layout.fieldTypes.end())
                {
                    const auto &storageType = fieldTypeIt->second;
                    auto *objectPtr = emitObjectPointer(*method->object);
                    const auto fieldIndex = layout.fieldIndices.at(storageField);
                    auto *fieldPtr = builder_->CreateStructGEP(layout.type, objectPtr, static_cast<unsigned>(fieldIndex), storageField + ".fast.ptr");

                    if (inferredRole == InferredStructMethodRole::SizeAccessor && method->arguments.empty() && !sizeField.empty() && layout.fieldIndices.contains(sizeField))
                    {
                        if (const auto *readCache = lookupActiveReadCache(*method->object))
                        {
                            if (readCache->cachedSize != nullptr)
                                return castValue(readCache->cachedSize, core::TypeRef{core::BuiltinTypeKind::Long, ""}, expr.inferredType);
                        }
                        auto *sizePtr = builder_->CreateStructGEP(layout.type, objectPtr, static_cast<unsigned>(layout.fieldIndices.at(sizeField)), "struct.len.ptr");
                        auto sizeType = layout.fieldTypes.at(sizeField);
                        auto *loaded = builder_->CreateLoad(toLLVMType(sizeType), sizePtr, "struct.len.load");
                        return castValue(loaded, sizeType, expr.inferredType);
                    }
                    if (inferredRole == InferredStructMethodRole::StorageAccessor && method->arguments.empty())
                    {
                        if (const auto *readCache = lookupActiveReadCache(*method->object))
                        {
                            if (readCache->cachedData != nullptr)
                                return castValue(readCache->cachedData, readCache->arrayType, expr.inferredType);
                        }
                        if (storageType.isPointer())
                            return builder_->CreateLoad(toLLVMType(storageType), fieldPtr, "struct.data.load");
                        if (storageType.isArray())
                            return emitArrayDataPointer(fieldPtr, storageType);
                    }
                    if (inferredRole == InferredStructMethodRole::IndexedGetter && method->arguments.size() == 1)
                    {
                        const auto indexType = method->arguments.front() != nullptr ? method->arguments.front()->inferredType : core::TypeRef{};
                        if (indexType.isInt() || indexType.isUInt())
                        {
                            const LoopArrayReadCache *readCache = nullptr;
                        if (const auto *indexVar = dynamic_cast<const ast::VariableExpr *>(stripParenExpr(*method->arguments[0])))
                            readCache = lookupActiveReadCache(*method->object, &indexVar->name);

                        auto *indexValue = emitExpr(*method->arguments[0]);
                        indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);
                        if (storageType.isPointer())
                        {
                            auto elementType = storageType.pointeeType();
                            auto *basePtr = readCache != nullptr && readCache->cachedData != nullptr
                                                ? readCache->cachedData
                                                : builder_->CreateLoad(toLLVMType(storageType), fieldPtr, "struct.get.base");
                            if (readCache == nullptr && !sizeField.empty() && layout.fieldIndices.contains(sizeField))
                            {
                                const auto sizeType = layout.fieldTypes.at(sizeField);
                                auto *sizePtr = builder_->CreateStructGEP(layout.type, objectPtr, static_cast<unsigned>(layout.fieldIndices.at(sizeField)), "struct.get.size.ptr");
                                auto *loadedSize = builder_->CreateLoad(toLLVMType(sizeType), sizePtr, "struct.get.size.raw");
                                auto *currentSize = builder_->CreateIntCast(loadedSize, llvm::Type::getInt64Ty(context_), !sizeType.isUInt(), "struct.get.size.i64");
                                auto *indexInRange = builder_->CreateICmpULT(indexValue, currentSize);
                                (void)emitTrapIf(*builder_, *module_, context_, currentFunction_, indexInRange);
                            }
                            auto *elementLLVMType = toLLVMType(elementType);
                            auto *typedBase = emitArrayTypedData(*builder_, basePtr, elementLLVMType);
                            auto *elementPtr = builder_->CreateInBoundsGEP(elementLLVMType, typedBase, indexValue, "struct.get.ptr");
                            const auto abiAlign = module_->getDataLayout().getABITypeAlign(elementLLVMType).value();
                            const auto minAlign = elementLLVMType->isIntegerTy(32) ? 4ULL : 1ULL;
                            const auto elementAlign = llvm::Align(std::max<std::uint64_t>(minAlign, std::min<std::uint64_t>(16, abiAlign)));
                            return builder_->CreateAlignedLoad(elementLLVMType, elementPtr, elementAlign, "struct.get");
                        }
                        if (storageType.isArray())
                        {
                            auto *currentSize = readCache != nullptr && readCache->cachedSize != nullptr
                                                    ? readCache->cachedSize
                                                    : emitArraySizeValue(fieldPtr);
                            auto *dataPtr = readCache != nullptr && readCache->cachedData != nullptr
                                                ? readCache->cachedData
                                                : emitArrayDataPointer(fieldPtr, storageType);
                            if (readCache == nullptr)
                            {
                                auto *indexInRange = builder_->CreateICmpULT(indexValue, currentSize);
                                (void)emitTrapIf(*builder_, *module_, context_, currentFunction_, indexInRange);
                            }
                            auto elementType = makeArrayElementType(storageType);
                            auto *elementLLVMType = toLLVMType(elementType);
                            auto *typedPtr = emitArrayTypedData(*builder_, dataPtr, elementLLVMType);
                            auto *elementPtr = builder_->CreateInBoundsGEP(elementLLVMType, typedPtr, indexValue, "struct.get.arr.ptr");
                            const auto abiAlign = module_->getDataLayout().getABITypeAlign(elementLLVMType).value();
                            const auto minAlign = elementLLVMType->isIntegerTy(32) ? 4ULL : 1ULL;
                            const auto elementAlign = llvm::Align(std::max<std::uint64_t>(minAlign, std::min<std::uint64_t>(16, abiAlign)));
                            return builder_->CreateAlignedLoad(elementLLVMType, elementPtr, elementAlign, "struct.get.arr");
                        }
                        }
                    }
                    if (inferredRole == InferredStructMethodRole::AppendOne && method->arguments.size() == 1 && storageType.isPointer())
                    {
                        if (const auto *pushCache = lookupActivePushCache(*method->object))
                        {
                            auto elementType = storageType.pointeeType();
                            llvm::Value *currentSize = nullptr;
                            if (!pushCache->skipPerPushSizeTracking)
                                currentSize = builder_->CreateLoad(llvm::Type::getInt64Ty(context_), pushCache->sizeCursor, "struct.push.cache.size");
                            auto *elementLLVMType = toLLVMType(elementType);
                            llvm::Value *slot = nullptr;
                            if (pushCache->ptrCursor != nullptr)
                            {
                                slot = builder_->CreateLoad(llvm::PointerType::get(context_, 0), pushCache->ptrCursor, "struct.push.cache.cursor");
                            }
                            else
                            {
                                auto *typedBase = emitArrayTypedData(*builder_, pushCache->cachedData, elementLLVMType);
                                slot = builder_->CreateInBoundsGEP(elementLLVMType, typedBase, currentSize, "struct.push.cache.ptr");
                            }
                            llvm::Value *stored = emitExpr(*method->arguments[0]);
                            stored = castValue(stored, method->arguments[0]->inferredType, elementType);
                            const auto slotAlign = llvm::Align(std::max<std::uint64_t>(1, std::min<std::uint64_t>(64, module_->getDataLayout().getABITypeAlign(elementLLVMType).value())));
                            builder_->CreateAlignedStore(stored, slot, slotAlign);
                            if (pushCache->ptrCursor != nullptr)
                            {
                                auto *nextPtr = builder_->CreateInBoundsGEP(elementLLVMType, slot, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1), "struct.push.cache.ptr.next");
                                builder_->CreateStore(nextPtr, pushCache->ptrCursor);
                            }
                            if (!pushCache->skipPerPushSizeTracking)
                            {
                                auto *nextSize = builder_->CreateNUWAdd(currentSize, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1), "struct.push.cache.next");
                                builder_->CreateStore(nextSize, pushCache->sizeCursor);
                            }
                            return emitValueOrDefault(expr.inferredType, nullptr);
                        }
                    }
                }
            }

            std::vector<llvm::Value *> args;
            const bool variadic = !decl->parameters.empty() && decl->parameters.back().isVariadic;
            const std::size_t fixedCount = variadic ? decl->parameters.size() - 1 : decl->parameters.size();
            const auto appendPackedRailMethodVariadics = [&]()
            {
                std::vector<llvm::Value *> vargs;
                for (std::size_t i = fixedCount; i < method->arguments.size(); ++i)
                {
                    llvm::Value *value = emitExpr(*method->arguments[i]);
                    vargs.push_back(emitRuntimeVariadicTag(*method->arguments[i]));
                    value = packRailVariadicPayload(value, method->arguments[i]->inferredType, resolvedMethod + ".varg", method->arguments[i]->location);
                    vargs.push_back(value);
                }
                args.push_back(llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), vargs.size() / 2));
                if (vargs.empty())
                {
                    args.push_back(llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(llvm::PointerType::get(context_, 0))));
                    return;
                }
                auto *arrayType = llvm::ArrayType::get(llvm::Type::getInt64Ty(context_), static_cast<std::uint64_t>(vargs.size()));
                auto *stackBuffer = createEntryAlloca(currentFunction_, arrayType, resolvedMethod + ".vargs.stack");
                auto *typedBase = builder_->CreateInBoundsGEP(
                    arrayType,
                    stackBuffer,
                    {llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0),
                     llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0)},
                    resolvedMethod + ".vargs.base");
                for (std::size_t i = 0; i < vargs.size(); ++i)
                {
                    auto *ptr = builder_->CreateGEP(llvm::Type::getInt64Ty(context_), typedBase, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), i));
                    builder_->CreateStore(vargs[i], ptr);
                }
                args.push_back(builder_->CreatePointerCast(typedBase, llvm::PointerType::get(context_, 0)));
            };
            const ast::VariadicForwardExpr *forwardExpr = nullptr;
            if (variadic && method->arguments.size() == fixedCount + 1)
                forwardExpr = dynamic_cast<const ast::VariadicForwardExpr *>(method->arguments.back().get());

            if (!decl->isExtern)
                args.push_back(emitObjectPointer(*method->object));
            else if (!layout.isStatic)
                args.push_back(emitObjectPointer(*method->object));

            for (std::size_t i = 0; i < std::min(method->arguments.size(), fixedCount); ++i)
            {
                llvm::Value *value = emitExpr(*method->arguments[i]);
                if (decl->isExtern && decl->abi == "c" && decl->parameters[i].type.isArray() && callee->isDeclaration())
                {
                    auto *arrayAddr = emitAddressOf(*method->arguments[i]);
                    value = emitArrayDataPointer(arrayAddr, method->arguments[i]->inferredType);
                }
                else if (decl->parameters[i].type.isString())
                {
                    value = materializeStrArgumentPointer(*method->arguments[i], value, method->arguments[i]->inferredType, resolvedMethod + ".arg" + std::to_string(i));
                }
                else
                {
                    value = castValue(value, method->arguments[i]->inferredType, decl->parameters[i].type);
                }
                args.push_back(value);
            }
            if (variadic)
            {
                if (decl->isExtern && decl->abi == "c")
                {
                    if (forwardExpr != nullptr)
                    {
                        auto *sizeAlloca = lookupLocal(forwardExpr->name + "_size", forwardExpr->location);
                        auto *dataAlloca = lookupLocal(forwardExpr->name + "_data", forwardExpr->location);
                        auto *sizeValue = builder_->CreateLoad(sizeAlloca->getAllocatedType(), sizeAlloca, forwardExpr->name + ".fwd.size");
                        auto *dataValue = builder_->CreateLoad(llvm::PointerType::get(context_, 0), dataAlloca, forwardExpr->name + ".fwd.data");
                        std::vector<llvm::Type *> forwardedTypes;
                        auto *calleeType = callee->getFunctionType();
                        for (unsigned i = 0; i < calleeType->getNumParams(); ++i)
                            forwardedTypes.push_back(calleeType->getParamType(i));
                        forwardedTypes.push_back(llvm::Type::getInt64Ty(context_));
                        forwardedTypes.push_back(llvm::PointerType::get(context_, 0));
                        auto *forwardType = llvm::FunctionType::get(calleeType->getReturnType(), forwardedTypes, false);
                        auto *forwardCallee = builder_->CreatePointerCast(callee, llvm::PointerType::get(context_, 0), mangled + ".variadic.forward");
                        args.push_back(sizeValue);
                        args.push_back(dataValue);
                        if (decl->isExtern)
                            usedExternCSymbols_.insert(functionSymbolNames_.at(mangled));
                        return builder_->CreateCall(forwardType, forwardCallee, args, forwardType->getReturnType()->isVoidTy() ? "" : resolvedMethod + ".call");
                    }
                    for (std::size_t i = fixedCount; i < method->arguments.size(); ++i)
                        args.push_back(emitExpr(*method->arguments[i]));
                }
                else
                {
                    if (forwardExpr != nullptr)
                    {
                        auto *sizeAlloca = lookupLocal(forwardExpr->name + "_size", forwardExpr->location);
                        auto *dataAlloca = lookupLocal(forwardExpr->name + "_data", forwardExpr->location);
                        args.push_back(builder_->CreateLoad(sizeAlloca->getAllocatedType(), sizeAlloca, forwardExpr->name + ".fwd.size"));
                        args.push_back(builder_->CreateLoad(llvm::PointerType::get(context_, 0), dataAlloca, forwardExpr->name + ".fwd.data"));
                    }
                    else
                    {
                        appendPackedRailMethodVariadics();
                    }
                }
            }
            if (decl->isExtern)
                usedExternCSymbols_.insert(functionSymbolNames_.at(mangled));
            auto *callResult = builder_->CreateCall(callee, args, callee->getFunctionType()->getReturnType()->isVoidTy() ? "" : resolvedMethod + ".call");
            return callResult;
        }
        if (const auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr))
        {
            if (unary->op == '&')
                return emitAddressOf(*unary->operand);
            llvm::Value *operand = emitExpr(*unary->operand);
            if (unary->op == '*')
            {
                llvm::Type *pointeeType = expr.inferredType.kind == core::BuiltinTypeKind::Unknown ? llvm::Type::getInt64Ty(context_) : toLLVMType(expr.inferredType);
                if (operand->getType()->isIntegerTy())
                    operand = builder_->CreateIntToPtr(operand, llvm::PointerType::get(context_, 0), "deref.ptr");
                else if (operand->getType()->isPointerTy() && operand->getType() != llvm::PointerType::get(context_, 0))
                    operand = builder_->CreatePointerCast(operand, llvm::PointerType::get(context_, 0), "deref.cast");
                return builder_->CreateLoad(pointeeType, operand, "dereftmp");
            }
            if (unary->op == '!')
            {
                const auto operandType = unary->operand->inferredType;
                if (operandType.isBool())
                    return builder_->CreateNot(operand, "nottmp");
                if (operandType.isFloating())
                    return builder_->CreateFCmpOEQ(operand, llvm::ConstantFP::get(llvm::Type::getDoubleTy(context_), 0.0), "nottmp");
                return builder_->CreateICmpEQ(castValue(operand, operandType, core::TypeRef{core::BuiltinTypeKind::Int, ""}), llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0), "nottmp");
            }
            if (expr.inferredType.isFloating())
                return builder_->CreateFNeg(operand, "negtmp");
            return builder_->CreateNeg(operand, "negtmp");
        }
        if (const auto *binary = dynamic_cast<const ast::BinaryExpr *>(&expr))
        {
            if (binary->left->inferredType.isMap() && (binary->op == "+" || binary->op == "-"))
            {
                const auto mapType = binary->left->inferredType;
                const auto *entry = dynamic_cast<const ast::MapEntryLiteralExpr *>(binary->right.get());
                if (entry == nullptr)
                    core::throwDiagnostic(expr.location, "map arithmetic expects a map entry literal");
                auto *mapAddress = emitAddressOf(*binary->left);
                auto keyType = mapType.mapKeyType();
                auto valueType = mapType.mapValueType();
                auto *keyValue = emitExpr(*entry->key);
                keyValue = castValue(keyValue, entry->key->inferredType, keyType);
                llvm::Value *keyTag = nullptr;
                if (keyType.kind == core::BuiltinTypeKind::Unknown)
                    keyTag = emitRuntimeVariadicTag(*entry->key);
                else
                    keyTag = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), variadicTagForType(keyType));
                if (binary->op == "+")
                {
                    auto *mappedValue = emitExpr(*entry->value);
                    mappedValue = castValue(mappedValue, entry->value->inferredType, valueType);
                    emitMapInsertOrAssign(mapAddress, mapType, keyValue, keyTag, mappedValue);
                }
                else
                {
                    emitMapEraseKey(mapAddress, mapType, keyValue, keyTag);
                }
                return builder_->CreateLoad(mapType_, mapAddress, "map.binary.result");
            }
            auto toLogicalBool = [&](llvm::Value *value) -> llvm::Value *
            {
                if (value->getType()->isIntegerTy(1))
                    return value;
                if (value->getType()->isIntegerTy())
                    return builder_->CreateICmpNE(value, llvm::ConstantInt::get(value->getType(), 0), "logic.bool");
                if (value->getType()->isPointerTy())
                    return builder_->CreateICmpNE(value, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(value->getType())), "logic.bool");
                if (value->getType()->isDoubleTy())
                    return builder_->CreateFCmpONE(value, llvm::ConstantFP::get(value->getType(), 0.0), "logic.bool");
                core::throwDiagnostic(expr.location, "logical operator received unsupported operand type during LLVM emission");
            };

            if (binary->op == "||")
            {
                llvm::Value *lhsRaw = emitExpr(*binary->left);
                llvm::Value *lhsBool = toLogicalBool(lhsRaw);

                auto *rhsBlock = llvm::BasicBlock::Create(context_, "or.rhs", currentFunction_);
                auto *mergeBlock = llvm::BasicBlock::Create(context_, "or.end", currentFunction_);
                auto *lhsBlock = builder_->GetInsertBlock();

                builder_->CreateCondBr(lhsBool, mergeBlock, rhsBlock);

                builder_->SetInsertPoint(rhsBlock);
                llvm::Value *rhsRaw = emitExpr(*binary->right);
                llvm::Value *rhsBool = toLogicalBool(rhsRaw);
                auto *rhsEndBlock = builder_->GetInsertBlock();
                builder_->CreateBr(mergeBlock);

                builder_->SetInsertPoint(mergeBlock);
                auto *phi = builder_->CreatePHI(llvm::Type::getInt1Ty(context_), 2, "ortmp");
                phi->addIncoming(llvm::ConstantInt::getTrue(context_), lhsBlock);
                phi->addIncoming(rhsBool, rhsEndBlock);
                return phi;
            }

            if (binary->op == "&&")
            {
                llvm::Value *lhsRaw = emitExpr(*binary->left);
                llvm::Value *lhsBool = toLogicalBool(lhsRaw);

                auto *rhsBlock = llvm::BasicBlock::Create(context_, "and.rhs", currentFunction_);
                auto *mergeBlock = llvm::BasicBlock::Create(context_, "and.end", currentFunction_);
                auto *lhsBlock = builder_->GetInsertBlock();

                builder_->CreateCondBr(lhsBool, rhsBlock, mergeBlock);

                builder_->SetInsertPoint(rhsBlock);
                llvm::Value *rhsRaw = emitExpr(*binary->right);
                llvm::Value *rhsBool = toLogicalBool(rhsRaw);
                auto *rhsEndBlock = builder_->GetInsertBlock();
                builder_->CreateBr(mergeBlock);

                builder_->SetInsertPoint(mergeBlock);
                auto *phi = builder_->CreatePHI(llvm::Type::getInt1Ty(context_), 2, "andtmp");
                phi->addIncoming(llvm::ConstantInt::getFalse(context_), lhsBlock);
                phi->addIncoming(rhsBool, rhsEndBlock);
                return phi;
            }

            llvm::Value *lhs = emitExpr(*binary->left);
            llvm::Value *rhs = emitExpr(*binary->right);
            const auto isSignedIntegerLikeType = [](const core::TypeRef &type) -> bool
            {
                return type.isInt() || type.isChar();
            };
            const auto emitFastIntegerCast = [&](llvm::Value *value,
                                                 const core::TypeRef &fromType,
                                                 const core::TypeRef &toType,
                                                 const llvm::Twine &name) -> llvm::Value *
            {
                if (value == nullptr)
                    return nullptr;
                auto *targetLLVM = toLLVMType(toType);
                if (value->getType() == targetLLVM)
                    return value;
                if (!value->getType()->isIntegerTy() || !targetLLVM->isIntegerTy())
                    return castValue(value, fromType, toType);
                if (value->getType()->isIntegerTy(1) && llvm::cast<llvm::IntegerType>(targetLLVM)->getBitWidth() > 1 && !isSignedIntegerLikeType(fromType))
                {
                    return builder_->CreateSelect(
                        value,
                        llvm::ConstantInt::get(targetLLVM, 1),
                        llvm::ConstantInt::get(targetLLVM, 0),
                        name);
                }
                return builder_->CreateIntCast(value, targetLLVM, isSignedIntegerLikeType(fromType), name);
            };
            const auto emitConstNoWrapFlags = [](llvm::Value *lhsValue,
                                                llvm::Value *rhsValue,
                                                bool signedOp,
                                                bool &nuw,
                                                bool &nsw,
                                                char op) -> void
            {
                auto *lhsConst = llvm::dyn_cast<llvm::ConstantInt>(lhsValue);
                auto *rhsConst = llvm::dyn_cast<llvm::ConstantInt>(rhsValue);
                if (lhsConst == nullptr || rhsConst == nullptr)
                    return;

                const auto &lhsBits = lhsConst->getValue();
                const auto &rhsBits = rhsConst->getValue();
                bool overflow = false;
                switch (op)
                {
                case '+':
                    lhsBits.uadd_ov(rhsBits, overflow);
                    nuw = !overflow;
                    if (signedOp)
                    {
                        overflow = false;
                        lhsBits.sadd_ov(rhsBits, overflow);
                        nsw = !overflow;
                    }
                    break;
                case '-':
                    lhsBits.usub_ov(rhsBits, overflow);
                    nuw = !overflow;
                    if (signedOp)
                    {
                        overflow = false;
                        lhsBits.ssub_ov(rhsBits, overflow);
                        nsw = !overflow;
                    }
                    break;
                case '*':
                    lhsBits.umul_ov(rhsBits, overflow);
                    nuw = !overflow;
                    if (signedOp)
                    {
                        overflow = false;
                        lhsBits.smul_ov(rhsBits, overflow);
                        nsw = !overflow;
                    }
                    break;
                default:
                    break;
                }
            };

            const auto emitBitwiseOrShift = [&](const std::string &op,
                                                const core::TypeRef &targetType,
                                                const core::TypeRef &lhsType,
                                                const core::TypeRef &rhsType,
                                                llvm::Value *lhsValue,
                                                llvm::Value *rhsValue) -> llvm::Value *
            {
                auto *lhsCast = emitFastIntegerCast(lhsValue, lhsType, targetType, "ibit.lhs");
                auto *rhsCast = emitFastIntegerCast(rhsValue, rhsType, targetType, "ibit.rhs");
                if (lhsCast == nullptr || rhsCast == nullptr || !lhsCast->getType()->isIntegerTy() || lhsCast->getType() != rhsCast->getType())
                    core::throwDiagnostic(binary->location, "integer operator lowering requires matching integer operand types");

                if (op == "|")
                    return builder_->CreateOr(lhsCast, rhsCast, "bitortmp");
                if (op == "&")
                    return builder_->CreateAnd(lhsCast, rhsCast, "bitandtmp");
                if (op == "^")
                    return builder_->CreateXor(lhsCast, rhsCast, "bitxortmp");
                if (op == "<<")
                    return builder_->CreateShl(lhsCast, rhsCast, "shltmp");
                if (op == ">>")
                    return targetType.isUInt()
                        ? builder_->CreateLShr(lhsCast, rhsCast, "lshrtmp")
                        : builder_->CreateAShr(lhsCast, rhsCast, "ashrtmp");

                core::throwDiagnostic(binary->location, "unknown integer bitwise operator during LLVM emission");
            };

            if (binary->op == "|" || binary->op == "&" || binary->op == "^")
                return emitBitwiseOrShift(binary->op, expr.inferredType, binary->left->inferredType, binary->right->inferredType, lhs, rhs);

            if (binary->op == "+" || binary->op == "-" || binary->op == "*" || binary->op == "/" || binary->op == "<<" || binary->op == ">>")
            {
                const auto lhsType = binary->left->inferredType;
                const auto rhsType = binary->right->inferredType;
                const bool lhsPointerLike = isPointerLikeValueType(lhsType);
                const bool rhsPointerLike = isPointerLikeValueType(rhsType);

                const auto emitPointerArithmetic = [&](llvm::Value *baseValue,
                                                      const core::TypeRef &baseType,
                                                      llvm::Value *offsetValue,
                                                      const core::TypeRef &offsetType,
                                                      bool negateOffset) -> llvm::Value *
                {
                    core::TypeRef basePointerType = baseType;
                    core::TypeRef pointeeType{};
                    if (baseType.isPointer())
                    {
                        pointeeType = baseType.pointeeType();
                    }
                    else if (isBuiltinTextScalar(baseType))
                    {
                        basePointerType = core::TypeRef{core::BuiltinTypeKind::Char, ""};
                        basePointerType.pointerDepth = 1;
                        pointeeType = core::TypeRef{core::BuiltinTypeKind::Char, ""};
                    }
                    else
                    {
                        return nullptr;
                    }

                    auto *basePointer = castValue(baseValue, baseType, basePointerType);
                    auto *elementLLVMType = toLLVMType(pointeeType);
                    auto *typedBase = emitArrayTypedData(*builder_, basePointer, elementLLVMType);
                    auto *index = offsetValue;
                    if (!index->getType()->isIntegerTy(64))
                        index = builder_->CreateIntCast(index, llvm::Type::getInt64Ty(context_), !offsetType.isUInt(), "ptrarith.index");
                    if (negateOffset)
                        index = builder_->CreateNeg(index, "ptrarith.neg");
                    auto *result = builder_->CreateInBoundsGEP(elementLLVMType, typedBase, index, negateOffset ? "ptrarith.sub" : "ptrarith.add");
                    return castValue(result, basePointerType, expr.inferredType);
                };

                if ((binary->op == "+" || binary->op == "-") && lhsPointerLike && (rhsType.isInt() || rhsType.isUInt()))
                    return emitPointerArithmetic(lhs, lhsType, rhs, rhsType, binary->op == "-");
                if (binary->op == "+" && (lhsType.isInt() || lhsType.isUInt()) && rhsPointerLike)
                    return emitPointerArithmetic(rhs, rhsType, lhs, lhsType, false);
                if (binary->op == "-" && lhsPointerLike && rhsPointerLike && lhsType == rhsType)
                {
                    auto *lhsInt = builder_->CreatePtrToInt(lhs, llvm::Type::getInt64Ty(context_), "ptrdiff.lhs");
                    auto *rhsInt = builder_->CreatePtrToInt(rhs, llvm::Type::getInt64Ty(context_), "ptrdiff.rhs");
                    return builder_->CreateSub(lhsInt, rhsInt, "ptrdiff");
                }

                if (binary->op == "<<" || binary->op == ">>")
                    return emitBitwiseOrShift(binary->op, expr.inferredType, lhsType, rhsType, lhs, rhs);

                if (!expr.inferredType.isFloating() && lhs->getType()->isIntegerTy() && rhs->getType()->isIntegerTy())
                {
                    lhs = emitFastIntegerCast(lhs, lhsType, expr.inferredType, "iarith.lhs");
                    rhs = emitFastIntegerCast(rhs, rhsType, expr.inferredType, "iarith.rhs");
                }
                else
                {
                    lhs = castValue(lhs, lhsType, expr.inferredType);
                    rhs = castValue(rhs, rhsType, expr.inferredType);
                }
                if (lhs == nullptr || rhs == nullptr || lhs->getType() != rhs->getType())
                    core::throwDiagnostic(binary->location, "binary operator lowering requires explicit matching operand types");

                if (expr.inferredType.isFloating())
                {
                    if (binary->op == "+")
                        return builder_->CreateFAdd(lhs, rhs, "faddtmp");
                    if (binary->op == "-")
                        return builder_->CreateFSub(lhs, rhs, "fsubtmp");
                    if (binary->op == "*")
                        return builder_->CreateFMul(lhs, rhs, "fmultmp");
                    if (binary->op == "/")
                        return builder_->CreateFDiv(lhs, rhs, "fdivtmp");
                }

                if (!lhs->getType()->isIntegerTy())
                    core::throwDiagnostic(binary->location, "integer arithmetic lowering expected integer operands");

                if (binary->op == "+")
                {
                    bool nuw = false;
                    bool nsw = false;
                    if (llvm::isa<llvm::ConstantInt>(lhs) && llvm::isa<llvm::ConstantInt>(rhs))
                        emitConstNoWrapFlags(lhs, rhs, isSignedIntegerLikeType(expr.inferredType), nuw, nsw, '+');
                    return builder_->CreateAdd(lhs, rhs, "addtmp", nuw, nsw);
                }
                if (binary->op == "-")
                {
                    bool nuw = false;
                    bool nsw = false;
                    if (llvm::isa<llvm::ConstantInt>(lhs) && llvm::isa<llvm::ConstantInt>(rhs))
                        emitConstNoWrapFlags(lhs, rhs, isSignedIntegerLikeType(expr.inferredType), nuw, nsw, '-');
                    return builder_->CreateSub(lhs, rhs, "subtmp", nuw, nsw);
                }
                if (binary->op == "*")
                {
                    bool nuw = false;
                    bool nsw = false;
                    if (llvm::isa<llvm::ConstantInt>(lhs) && llvm::isa<llvm::ConstantInt>(rhs))
                        emitConstNoWrapFlags(lhs, rhs, isSignedIntegerLikeType(expr.inferredType), nuw, nsw, '*');
                    return builder_->CreateMul(lhs, rhs, "multmp", nuw, nsw);
                }
                if (binary->op == "/")
                    return expr.inferredType.isUInt() ? builder_->CreateUDiv(lhs, rhs, "udivtmp") : builder_->CreateSDiv(lhs, rhs, "sdivtmp");
            }
            if (binary->op == "%")
            {
                if (!expr.inferredType.isFloating() && lhs->getType()->isIntegerTy() && rhs->getType()->isIntegerTy())
                {
                    lhs = emitFastIntegerCast(lhs, binary->left->inferredType, expr.inferredType, "imod.lhs");
                    rhs = emitFastIntegerCast(rhs, binary->right->inferredType, expr.inferredType, "imod.rhs");
                }
                else
                {
                    lhs = castValue(lhs, binary->left->inferredType, expr.inferredType);
                    rhs = castValue(rhs, binary->right->inferredType, expr.inferredType);
                }
                if (lhs == nullptr || rhs == nullptr || lhs->getType() != rhs->getType())
                    core::throwDiagnostic(binary->location, "modulo lowering requires explicit matching operand types");
                if (expr.inferredType.isFloating())
                    return builder_->CreateFRem(lhs, rhs, "fremtmp");
                if (!lhs->getType()->isIntegerTy())
                    core::throwDiagnostic(binary->location, "integer modulo lowering expected integer operands");
                if (expr.inferredType.isUInt())
                    return builder_->CreateURem(lhs, rhs, "uremtmp");
                return builder_->CreateSRem(lhs, rhs, "sremtmp");
            }
            const auto lhsTypeCmp = binary->left->inferredType;
            const auto rhsTypeCmp = binary->right->inferredType;
            auto *strcmpFn = llvm::cast<llvm::Function>(
                module_->getOrInsertFunction(
                    "strcmp",
                    llvm::FunctionType::get(
                        llvm::Type::getInt32Ty(context_),
                        {llvm::PointerType::get(context_, 0), llvm::PointerType::get(context_, 0)},
                        false))
                    .getCallee());

            auto emitRawPointerCompare = [&](llvm::Value *lhsRaw, const core::TypeRef &lhsRawType, llvm::Value *rhsRaw, const core::TypeRef &rhsRawType, const std::string &name) -> llvm::Value *
            {
                auto toPtrInt = [&](llvm::Value *value, const core::TypeRef &type) -> llvm::Value *
                {
                    if (isPointerLikeValueType(type))
                        return builder_->CreatePtrToInt(value, llvm::Type::getInt64Ty(context_), "ptrcmp.int");
                    return castValue(value, type, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
                };
                auto *lhsCmp = toPtrInt(lhsRaw, lhsRawType);
                auto *rhsCmp = toPtrInt(rhsRaw, rhsRawType);
                return builder_->CreateICmpEQ(lhsCmp, rhsCmp, name);
            };

            auto emitContentCompare = [&](llvm::Value *lhsVal, const core::TypeRef &lhsValType, llvm::Value *rhsVal, const core::TypeRef &rhsValType, bool negate) -> llvm::Value *
            {
                if (lhsValType.isString() && rhsValType.isString())
                {
                    usedExternCSymbols_.insert("strcmp");
                    auto *lhsPtr = castValue(lhsVal, lhsValType, core::TypeRef{core::BuiltinTypeKind::String, ""});
                    auto *rhsPtr = castValue(rhsVal, rhsValType, core::TypeRef{core::BuiltinTypeKind::String, ""});
                    auto *empty = builder_->CreateGlobalStringPtr("");
                    auto *lhsNull = builder_->CreateICmpEQ(lhsPtr, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(lhsPtr->getType())), "strcmp.lhs.null");
                    auto *rhsNull = builder_->CreateICmpEQ(rhsPtr, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(rhsPtr->getType())), "strcmp.rhs.null");
                    auto *lhsSafe = builder_->CreateSelect(lhsNull, empty, lhsPtr, "strcmp.lhs.safe");
                    auto *rhsSafe = builder_->CreateSelect(rhsNull, empty, rhsPtr, "strcmp.rhs.safe");
                    auto *cmp = builder_->CreateCall(getOrCreateStrcmp(), {lhsSafe, rhsSafe}, "strcmp.call");
                    auto *eq = builder_->CreateICmpEQ(cmp, llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0), "strcmp.eq");
                    return negate ? builder_->CreateNot(eq, "strcmp.ne") : eq;
                }
                if (isBuiltinTextScalar(lhsValType) && isBuiltinTextScalar(rhsValType))
                {
                    usedExternCSymbols_.insert("strcmp");
                    auto *cmp = builder_->CreateCall(strcmpFn, {lhsVal, rhsVal}, "strcmp.call");
                    auto *zero = llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0);
                    return negate ? builder_->CreateICmpNE(cmp, zero, "strcmp.ne") : builder_->CreateICmpEQ(cmp, zero, "strcmp.eq");
                }
                if ((lhsValType.isInt() || lhsValType.isUInt() || lhsValType.isChar() || lhsValType.isBool()) && (rhsValType.isInt() || rhsValType.isUInt() || rhsValType.isChar() || rhsValType.isBool()))
                {
                    auto *lhsCmp = castValue(lhsVal, lhsValType, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
                    auto *rhsCmp = castValue(rhsVal, rhsValType, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
                    return negate ? builder_->CreateICmpNE(lhsCmp, rhsCmp, "valcmp.ne") : builder_->CreateICmpEQ(lhsCmp, rhsCmp, "valcmp.eq");
                }
                if (lhsValType.isFloating() && rhsValType.isFloating())
                    return negate ? builder_->CreateFCmpUNE(lhsVal, rhsVal, "valcmp.ne") : builder_->CreateFCmpUEQ(lhsVal, rhsVal, "valcmp.eq");
                return negate ? builder_->CreateICmpNE(lhsVal, rhsVal, "valcmp.ne") : builder_->CreateICmpEQ(lhsVal, rhsVal, "valcmp.eq");
            };

            if (binary->op == "*=")
            {
                return emitRawPointerCompare(lhs, lhsTypeCmp, rhs, rhsTypeCmp, "ptrcmp.raw.eq");
            }

            if ((binary->op == "==" || binary->op == "!=") && lhsTypeCmp.isMap() && rhsTypeCmp.isMap())
            {
                auto *lhsAddr = createEntryAlloca(currentFunction_, toLLVMType(lhsTypeCmp), "map.cmp.lhs");
                auto *rhsAddr = createEntryAlloca(currentFunction_, toLLVMType(rhsTypeCmp), "map.cmp.rhs");
                builder_->CreateStore(lhs, lhsAddr);
                builder_->CreateStore(rhs, rhsAddr);
                auto *eq = emitMapEquals(lhsAddr, rhsAddr, lhsTypeCmp);
                return binary->op == "!=" ? builder_->CreateNot(eq, "mapcmp.ne") : eq;
            }

            auto emitClassEquals = [&](llvm::Value *lhsVal, llvm::Value *rhsVal, const core::TypeRef &classType, bool negate) -> llvm::Value *
            {
                if (classType.kind != core::BuiltinTypeKind::Class)
                    return nullptr;

                const auto layoutIt = classes_.find(classType.name);
                if (layoutIt == classes_.end())
                    return nullptr;

                const auto &layout = layoutIt->second;
                if (isTextLikeClassLayout(layout))
                {
                    const auto dataField = detectTextDataField(layout);
                    if (dataField.empty() || !layout.fieldIndices.contains(dataField) || !layout.fieldTypes.contains(dataField))
                        return nullptr;

                    auto *lhsTmp = createEntryAlloca(currentFunction_, toLLVMType(classType), "structcmp.lhs.tmp");
                    auto *rhsTmp = createEntryAlloca(currentFunction_, toLLVMType(classType), "structcmp.rhs.tmp");
                    builder_->CreateStore(lhsVal, lhsTmp);
                    builder_->CreateStore(rhsVal, rhsTmp);

                    const auto dataIndex = static_cast<unsigned>(layout.fieldIndices.at(dataField));
                    const auto dataType = layout.fieldTypes.at(dataField);
                    auto *lhsDataPtr = builder_->CreateStructGEP(layout.type, lhsTmp, dataIndex, dataField + ".lhs.ptr");
                    auto *rhsDataPtr = builder_->CreateStructGEP(layout.type, rhsTmp, dataIndex, dataField + ".rhs.ptr");
                    auto *lhsData = builder_->CreateLoad(toLLVMType(dataType), lhsDataPtr, dataField + ".lhs.load");
                    auto *rhsData = builder_->CreateLoad(toLLVMType(dataType), rhsDataPtr, dataField + ".rhs.load");
                    auto lhsStringType = dataType;
                    lhsStringType.kind = core::BuiltinTypeKind::String;
                    lhsStringType.name.clear();
                    lhsStringType.pointerDepth = 0;
                    return emitContentCompare(lhsData, lhsStringType, rhsData, lhsStringType, negate);
                }

                usedExternCSymbols_.insert("memcmp");
                auto *lhsTmp = createEntryAlloca(currentFunction_, toLLVMType(classType), "structcmp.lhs.mem");
                auto *rhsTmp = createEntryAlloca(currentFunction_, toLLVMType(classType), "structcmp.rhs.mem");
                builder_->CreateStore(lhsVal, lhsTmp);
                builder_->CreateStore(rhsVal, rhsTmp);
                auto *bytes = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), static_cast<std::uint64_t>(module_->getDataLayout().getTypeAllocSize(toLLVMType(classType))));
                auto *cmp = builder_->CreateCall(getOrCreateMemcmp(), {builder_->CreatePointerCast(lhsTmp, llvm::PointerType::get(context_, 0)), builder_->CreatePointerCast(rhsTmp, llvm::PointerType::get(context_, 0)), bytes}, "structcmp.memcmp");
                auto *zero = llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0);
                return negate ? builder_->CreateICmpNE(cmp, zero, "structcmp.ne") : builder_->CreateICmpEQ(cmp, zero, "structcmp.eq");
            };

            if ((binary->op == "==" || binary->op == "!=") && isBuiltinTextScalar(lhsTypeCmp) && isBuiltinTextScalar(rhsTypeCmp))
            {
                return emitContentCompare(lhs, lhsTypeCmp, rhs, rhsTypeCmp, binary->op == "!=");
            }

            if (binary->op == "==" || binary->op == "!=")
            {
                const bool negate = (binary->op == "!=");
                if (lhsTypeCmp.kind == core::BuiltinTypeKind::Class && rhsTypeCmp == lhsTypeCmp)
                {
                    if (auto *classEq = emitClassEquals(lhs, rhs, lhsTypeCmp, negate))
                        return classEq;
                }
                if (lhsTypeCmp.isPointer() && rhsTypeCmp == lhsTypeCmp.pointeeType())
                {
                    auto *loaded = builder_->CreateLoad(toLLVMType(lhsTypeCmp.pointeeType()), castValue(lhs, lhsTypeCmp, lhsTypeCmp), "ptr.content.lhs");
                    return emitContentCompare(loaded, lhsTypeCmp.pointeeType(), rhs, rhsTypeCmp, negate);
                }
                if (rhsTypeCmp.isPointer() && lhsTypeCmp == rhsTypeCmp.pointeeType())
                {
                    auto *loaded = builder_->CreateLoad(toLLVMType(rhsTypeCmp.pointeeType()), castValue(rhs, rhsTypeCmp, rhsTypeCmp), "ptr.content.rhs");
                    return emitContentCompare(lhs, lhsTypeCmp, loaded, rhsTypeCmp.pointeeType(), negate);
                }
                if (lhsTypeCmp.isPointer() && rhsTypeCmp.isPointer() && lhsTypeCmp.pointeeType() == rhsTypeCmp.pointeeType())
                {
                    auto pointeeType = lhsTypeCmp.pointeeType();
                    auto *lhsLoaded = builder_->CreateLoad(toLLVMType(pointeeType), castValue(lhs, lhsTypeCmp, lhsTypeCmp), "ptr.content.lhs");
                    auto *rhsLoaded = builder_->CreateLoad(toLLVMType(pointeeType), castValue(rhs, rhsTypeCmp, rhsTypeCmp), "ptr.content.rhs");
                    return emitContentCompare(lhsLoaded, pointeeType, rhsLoaded, pointeeType, negate);
                }
            }

            const bool lhsPointerLikeCmp = isPointerLikeValueType(lhsTypeCmp);
            const bool rhsPointerLikeCmp = isPointerLikeValueType(rhsTypeCmp);
            if ((binary->op == "==" || binary->op == "!=") &&
                ((lhsPointerLikeCmp && rhsPointerLikeCmp) ||
                 (lhsPointerLikeCmp && (rhsTypeCmp.isInt() || rhsTypeCmp.isUInt() || rhsTypeCmp.kind == core::BuiltinTypeKind::Unknown)) ||
                 ((lhsTypeCmp.isInt() || lhsTypeCmp.isUInt() || lhsTypeCmp.kind == core::BuiltinTypeKind::Unknown) && rhsPointerLikeCmp)))
            {
                auto *eq = emitRawPointerCompare(lhs, lhsTypeCmp, rhs, rhsTypeCmp, "ptrcmp.eq");
                if (binary->op == "==")
                    return eq;
                return builder_->CreateNot(eq, "ptrcmp.ne");
            }

            if (binary->left->inferredType.isFloating() || binary->right->inferredType.isFloating())
            {
                const auto arithmeticType = core::usualArithmeticType(binary->left->inferredType, binary->right->inferredType);
                lhs = castValue(lhs, binary->left->inferredType, arithmeticType);
                rhs = castValue(rhs, binary->right->inferredType, arithmeticType);
                if (binary->op == "<")
                    return builder_->CreateFCmpOLT(lhs, rhs, "fcmp.lt");
                if (binary->op == "<=")
                    return builder_->CreateFCmpOLE(lhs, rhs, "fcmp.le");
                if (binary->op == ">")
                    return builder_->CreateFCmpOGT(lhs, rhs, "fcmp.gt");
                if (binary->op == ">=")
                    return builder_->CreateFCmpOGE(lhs, rhs, "fcmp.ge");
                if (binary->op == "==")
                    return builder_->CreateFCmpOEQ(lhs, rhs, "fcmp.eq");
                if (binary->op == "!=")
                    return builder_->CreateFCmpONE(lhs, rhs, "fcmp.ne");
            }
            const bool lhsIntegerLike = binary->left->inferredType.isNumeric() || binary->left->inferredType.isBool();
            const bool rhsIntegerLike = binary->right->inferredType.isNumeric() || binary->right->inferredType.isBool();
            if (lhsIntegerLike && rhsIntegerLike)
            {
                const auto arithmeticType = core::usualArithmeticType(
                    binary->left->inferredType.isBool() ? core::TypeRef{core::BuiltinTypeKind::UInt, ""} : binary->left->inferredType,
                    binary->right->inferredType.isBool() ? core::TypeRef{core::BuiltinTypeKind::UInt, ""} : binary->right->inferredType);
                lhs = castValue(lhs, binary->left->inferredType, arithmeticType);
                rhs = castValue(rhs, binary->right->inferredType, arithmeticType);
                const bool isUnsigned = arithmeticType.isUInt();
                if (binary->op == "<")
                    return isUnsigned ? builder_->CreateICmpULT(lhs, rhs, "icmp.lt") : builder_->CreateICmpSLT(lhs, rhs, "icmp.lt");
                if (binary->op == "<=")
                    return isUnsigned ? builder_->CreateICmpULE(lhs, rhs, "icmp.le") : builder_->CreateICmpSLE(lhs, rhs, "icmp.le");
                if (binary->op == ">")
                    return isUnsigned ? builder_->CreateICmpUGT(lhs, rhs, "icmp.gt") : builder_->CreateICmpSGT(lhs, rhs, "icmp.gt");
                if (binary->op == ">=")
                    return isUnsigned ? builder_->CreateICmpUGE(lhs, rhs, "icmp.ge") : builder_->CreateICmpSGE(lhs, rhs, "icmp.ge");
                if (binary->op == "==")
                    return builder_->CreateICmpEQ(lhs, rhs, "icmp.eq");
                if (binary->op == "!=")
                    return builder_->CreateICmpNE(lhs, rhs, "icmp.ne");
            }

            if (lhs->getType()->isIntegerTy() && rhs->getType()->isIntegerTy())
            {
                const bool comparisonOp =
                    binary->op == "<" || binary->op == "<=" || binary->op == ">" || binary->op == ">=" ||
                    binary->op == "==" || binary->op == "!=";
                if (comparisonOp)
                {
                    const unsigned width = std::max(lhs->getType()->getIntegerBitWidth(), rhs->getType()->getIntegerBitWidth());
                    auto *intTy = llvm::IntegerType::get(context_, width);
                    const bool lhsSigned = binary->left->inferredType.isInt() || binary->left->inferredType.isChar();
                    const bool rhsSigned = binary->right->inferredType.isInt() || binary->right->inferredType.isChar();
                    if (lhs->getType() != intTy)
                        lhs = builder_->CreateIntCast(lhs, intTy, lhsSigned, "icmp.fallback.lhs");
                    if (rhs->getType() != intTy)
                        rhs = builder_->CreateIntCast(rhs, intTy, rhsSigned, "icmp.fallback.rhs");
                    const bool signedCmp = lhsSigned || rhsSigned;
                    if (binary->op == "<")
                        return signedCmp ? builder_->CreateICmpSLT(lhs, rhs, "icmp.fallback.lt") : builder_->CreateICmpULT(lhs, rhs, "icmp.fallback.lt");
                    if (binary->op == "<=")
                        return signedCmp ? builder_->CreateICmpSLE(lhs, rhs, "icmp.fallback.le") : builder_->CreateICmpULE(lhs, rhs, "icmp.fallback.le");
                    if (binary->op == ">")
                        return signedCmp ? builder_->CreateICmpSGT(lhs, rhs, "icmp.fallback.gt") : builder_->CreateICmpUGT(lhs, rhs, "icmp.fallback.gt");
                    if (binary->op == ">=")
                        return signedCmp ? builder_->CreateICmpSGE(lhs, rhs, "icmp.fallback.ge") : builder_->CreateICmpUGE(lhs, rhs, "icmp.fallback.ge");
                    if (binary->op == "==")
                        return builder_->CreateICmpEQ(lhs, rhs, "icmp.fallback.eq");
                    return builder_->CreateICmpNE(lhs, rhs, "icmp.fallback.ne");
                }
            }
            core::throwDiagnostic(expr.location, "unsupported binary operator during LLVM emission");
        }
        if (const auto *call = dynamic_cast<const ast::CallExpr *>(&expr))
        {
            const std::string resolvedCalleeKey = resolveCodegenFunctionLookupKey(functions_, call->callee);
            if (resolvedCalleeKey.empty())
                core::throwDiagnostic(call->location, "missing function body in codegen: " + call->callee);
            auto calleeIt = functions_.find(resolvedCalleeKey);
            if (calleeIt == functions_.end())
                core::throwDiagnostic(call->location, "missing function body in codegen: " + call->callee);
            auto *callee = calleeIt->second;
            const auto emitFormattedCall = [&]() -> llvm::Value *
            {
                if (call->arguments.size() < 2)
                    return nullptr;
                const auto *fmt = dynamic_cast<const ast::StringLiteralExpr *>(call->arguments[0].get());
                if (fmt == nullptr)
                    return nullptr;
                const auto paramKey = resolveCodegenFunctionLookupKey(functionParameterTypes_, resolvedCalleeKey);
                const auto paramIt = paramKey.empty() ? functionParameterTypes_.end() : functionParameterTypes_.find(paramKey);
                if (paramIt == functionParameterTypes_.end() || paramIt->second.size() != 1)
                    return nullptr;

                std::vector<std::string> segments;
                std::vector<std::string> placeholderSpecs;
                std::string currentSegment;
                for (std::size_t pos = 0; pos < fmt->value.size(); ++pos)
                {
                    if (fmt->value[pos] != '{')
                    {
                        currentSegment.push_back(fmt->value[pos]);
                        continue;
                    }
                    const auto close = fmt->value.find('}', pos + 1);
                    if (close == std::string::npos)
                    {
                        currentSegment.push_back(fmt->value[pos]);
                        continue;
                    }
                    segments.push_back(currentSegment);
                    currentSegment.clear();
                    placeholderSpecs.push_back(fmt->value.substr(pos + 1, close - pos - 1));
                    pos = close;
                }
                segments.push_back(currentSegment);

                if (placeholderSpecs.size() != (call->arguments.size() - 1))
                    return nullptr;

                const bool hasAdvancedPlaceholders = std::any_of(placeholderSpecs.begin(), placeholderSpecs.end(), [](const std::string &spec) { return !spec.empty(); });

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

                auto emitNamedCall = [&](const std::string &logicalName,
                                         const std::vector<llvm::Value *> &rawArgs,
                                         const std::vector<core::TypeRef> &rawTypes) -> void
                {
                    const std::string resolvedLogicalName = resolveCodegenFunctionLookupKey(functions_, logicalName);
                    if (resolvedLogicalName.empty())
                        core::throwDiagnostic(call->location, "missing lowered formatting target: " + logicalName);
                    auto fnIt = functions_.find(resolvedLogicalName);
                    if (fnIt == functions_.end())
                        core::throwDiagnostic(call->location, "missing lowered formatting target: " + logicalName);
                    auto *fn = fnIt->second;
                    const std::string resolvedLogicalParams = resolveCodegenFunctionLookupKey(functionParameterTypes_, resolvedLogicalName);
                    const auto targetParamsIt = resolvedLogicalParams.empty() ? functionParameterTypes_.end() : functionParameterTypes_.find(resolvedLogicalParams);
                    if (targetParamsIt == functionParameterTypes_.end())
                        core::throwDiagnostic(call->location, "missing function parameter metadata in codegen: " + logicalName);
                    const auto &targetParams = targetParamsIt->second;
                    std::vector<llvm::Value *> emitted;
                    emitted.reserve(rawArgs.size());
                    for (std::size_t i = 0; i < rawArgs.size(); ++i)
                    {
                        llvm::Value *value = rawArgs[i];
                        if (i < targetParams.size())
                            value = castValue(value, rawTypes[i], targetParams[i]);
                        emitted.push_back(value);
                    }
                    if (fn->isDeclaration())
                    {
                        const auto symbolKey = resolveCodegenFunctionLookupKey(functionSymbolNames_, resolvedLogicalName);
                        const auto symbolIt = symbolKey.empty() ? functionSymbolNames_.end() : functionSymbolNames_.find(symbolKey);
                        if (symbolIt != functionSymbolNames_.end() && !manualLinkFunctionSymbols_.contains(symbolIt->second))
                            usedExternCSymbols_.insert(symbolIt->second);
                    }
                    builder_->CreateCall(fn, emitted);
                };

                auto suffixFor = [&](const core::TypeRef &type) -> std::string
                {
                    if (type.kind == core::BuiltinTypeKind::Class)
                    {
                        if (const auto it = classes_.find(type.name); it != classes_.end() && isTextLikeClassLayout(it->second))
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

                if (hasAdvancedPlaceholders && false)
                {
                    auto *printfType = llvm::FunctionType::get(llvm::Type::getInt32Ty(context_), {llvm::PointerType::get(context_, 0)}, true);
                    auto *printfFn = llvm::cast<llvm::Function>(module_->getOrInsertFunction("printf", printfType).getCallee());
                    usedExternCSymbols_.insert("printf");

                    std::string printfFormat;
                    std::vector<llvm::Value *> printfArgs;
                    printfArgs.reserve(call->arguments.size());

                    auto materializeStringCompatibleValue = [&](const core::TypeRef &rawType, llvm::Value *value) -> std::pair<core::TypeRef, llvm::Value *>
                    {
                        if (rawType.isString() || isBuiltinTextScalar(rawType))
                            return {core::TypeRef{core::BuiltinTypeKind::String, ""}, castValue(value, rawType, core::TypeRef{core::BuiltinTypeKind::String, ""})};
                        if (rawType.kind == core::BuiltinTypeKind::Class)
                        {
                            if (const auto it = classes_.find(rawType.name); it != classes_.end() && isTextLikeClassLayout(it->second))
                            {
                                const auto dataField = detectTextDataField(it->second);
                                if (!dataField.empty() && it->second.fieldIndices.contains(dataField))
                                {
                                    llvm::Value *dataValue = nullptr;
                                    const auto fieldIndex = static_cast<unsigned>(it->second.fieldIndices.at(dataField));
                                    if (value->getType()->isPointerTy())
                                    {
                                        auto *fieldPtr = builder_->CreateStructGEP(it->second.type, value, fieldIndex, dataField + ".fmt.ptr");
                                        dataValue = builder_->CreateLoad(toLLVMType(it->second.fieldTypes.at(dataField)), fieldPtr, dataField + ".fmt.load");
                                    }
                                    else
                                    {
                                        dataValue = builder_->CreateExtractValue(value, {fieldIndex}, dataField + ".fmt.extract");
                                    }
                                    dataValue = builder_->CreatePointerCast(dataValue, toLLVMType(core::TypeRef{core::BuiltinTypeKind::String, ""}), dataField + ".fmt.cast");
                                    return {core::TypeRef{core::BuiltinTypeKind::String, ""}, dataValue};
                                }
                            }
                        }
                        return {rawType, value};
                    };

                    auto specifierFor = [&](std::string placeholder, const core::TypeRef &rawType, llvm::Value *&value) -> std::string
                    {
                        auto normalized = materializeStringCompatibleValue(rawType, value);
                        auto type = normalized.first;
                        value = normalized.second;

                        if (!placeholder.empty() && placeholder.front() == ':')
                            placeholder.erase(placeholder.begin());

                        int precision = -1;
                        if (!placeholder.empty() && placeholder.front() == '.')
                        {
                            std::size_t cursor = 1;
                            while (cursor < placeholder.size() && std::isdigit(static_cast<unsigned char>(placeholder[cursor])))
                                ++cursor;
                            if (cursor > 1)
                            {
                                precision = std::stoi(placeholder.substr(1, cursor - 1));
                                placeholder.erase(0, cursor);
                            }
                        }

                        char explicitKind = placeholder.empty() ? '\0' : placeholder.back();
                        if (explicitKind == '\0')
                        {
                            if (type.isBool()) explicitKind = 'b';
                            else if (type.isChar()) explicitKind = 'c';
                            else if (isPrintfStringCompatibleType(type)) explicitKind = 's';
                            else if (type.isPointer()) explicitKind = 'p';
                            else if (type.isFloat() || type.isDouble()) explicitKind = 'f';
                            else if (type.isUInt()) explicitKind = 'u';
                            else if (type.isLong()) explicitKind = 'd';
                            else explicitKind = 'd';
                        }

                        switch (explicitKind)
                        {
                        case 'c':
                            value = castValue(value, rawType, core::TypeRef{core::BuiltinTypeKind::Int, ""});
                            return "%c";
                        case 's':
                            if (type.isString() || isBuiltinTextScalar(type))
                                value = castValue(value, type, core::TypeRef{core::BuiltinTypeKind::String, ""});
                            else if (!(type.isPointer() && type.pointeeType().isChar()))
                                core::throwDiagnostic(call->location, "format placeholder expects string-compatible value");
                            return "%s";
                        case 'p':
                            if (!value->getType()->isPointerTy())
                                value = builder_->CreateIntToPtr(value, llvm::PointerType::get(context_, 0), "fmt.ptr.cast");
                            return "%p";
                        case 'f':
                        case 'e':
                        case 'g':
                            value = castValue(value, rawType, core::TypeRef{core::BuiltinTypeKind::Double, ""});
                            if (precision >= 0)
                                return "%." + std::to_string(precision) + explicitKind;
                            return std::string("%") + explicitKind;
                        case 'u':
                        case 'x':
                        case 'X':
                        case 'o':
                            value = castValue(value, rawType, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
                            return type.isLong() || type.isUInt() ? (std::string("%l") + explicitKind) : (std::string("%") + explicitKind);
                        case 'b':
                        {
                            auto *trueStr = builder_->CreateGlobalStringPtr("true");
                            auto *falseStr = builder_->CreateGlobalStringPtr("false");
                            auto *cond = emitConditionBool(value, "fmt.bool");
                            value = builder_->CreateSelect(cond, trueStr, falseStr, "fmt.bool.select");
                            return "%s";
                        }
                        case 'd':
                        case 'i':
                        default:
                            if (rawType.isLong() || rawType.isUInt())
                            {
                                value = castValue(value, rawType, rawType.isUInt() ? core::TypeRef{core::BuiltinTypeKind::UInt, ""} : core::TypeRef{core::BuiltinTypeKind::Long, ""});
                                return rawType.isUInt() ? "%lu" : "%ld";
                            }
                            value = castValue(value, rawType, core::TypeRef{core::BuiltinTypeKind::Int, ""});
                            return "%d";
                        }
                    };

                    for (std::size_t i = 0; i < placeholderSpecs.size(); ++i)
                    {
                        printfFormat += escapeString(segments[i]);
                        llvm::Value *value = emitExpr(*call->arguments[i + 1]);
                        printfFormat += specifierFor(placeholderSpecs[i], call->arguments[i + 1]->inferredType, value);
                        printfArgs.push_back(value);
                    }
                    printfFormat += escapeString(segments.back());
                    if (!newlineCall.empty())
                        printfFormat += "\n";

                    std::vector<llvm::Value *> args;
                    args.reserve(printfArgs.size() + 1);
                    args.push_back(builder_->CreateGlobalStringPtr(printfFormat));
                    args.insert(args.end(), printfArgs.begin(), printfArgs.end());
                    builder_->CreateCall(printfFn, args);
                    auto *fflushType = llvm::FunctionType::get(llvm::Type::getInt32Ty(context_), {llvm::PointerType::get(context_, 0)}, false);
                    auto *fflushFn = llvm::cast<llvm::Function>(module_->getOrInsertFunction("fflush", fflushType).getCallee());
                    usedExternCSymbols_.insert("fflush");
                    builder_->CreateCall(fflushFn, {llvm::ConstantPointerNull::get(llvm::PointerType::get(context_, 0))});
                    return llvm::PoisonValue::get(llvm::Type::getInt8Ty(context_));
                }

                std::size_t argIndex = 1;
                for (std::size_t i = 0; i < placeholderSpecs.size(); ++i)
                {
                    const auto &segment = segments[i];
                    if (!segment.empty())
                    {
                        emitNamedCall(segmentBase,
                                      {builder_->CreateGlobalStringPtr(escapeString(segment))},
                                      {core::TypeRef{core::BuiltinTypeKind::Char, "", core::BuiltinTypeKind::Unknown, "", false, 0, 1}});
                    }
                    llvm::Value *value = emitExpr(*call->arguments[argIndex]);
                    auto argType = call->arguments[argIndex]->inferredType;
                    const auto targetName = valueBase + suffixFor(argType);
                    emitNamedCall(targetName, {value}, {argType});
                    ++argIndex;
                }
                const auto &tail = segments.back();
                if (!tail.empty())
                {
                    emitNamedCall(segmentBase,
                                  {builder_->CreateGlobalStringPtr(escapeString(tail))},
                                  {core::TypeRef{core::BuiltinTypeKind::Char, "", core::BuiltinTypeKind::Unknown, "", false, 0, 1}});
                }
                if (!newlineCall.empty())
                {
                    emitNamedCall(newlineCall, {}, {});
                    auto *fflushType = llvm::FunctionType::get(llvm::Type::getInt32Ty(context_), {llvm::PointerType::get(context_, 0)}, false);
                    auto *fflushFn = llvm::cast<llvm::Function>(module_->getOrInsertFunction("fflush", fflushType).getCallee());
                    usedExternCSymbols_.insert("fflush");
                    builder_->CreateCall(fflushFn, {llvm::ConstantPointerNull::get(llvm::PointerType::get(context_, 0))});
                }
                return llvm::PoisonValue::get(llvm::Type::getInt8Ty(context_));
            };
            if (auto *formatted = emitFormattedCall())
                return formatted;
            const std::string resolvedParameterKey = resolveCodegenFunctionLookupKey(functionParameterTypes_, resolvedCalleeKey);
            const auto parameterTypesIt = resolvedParameterKey.empty() ? functionParameterTypes_.end() : functionParameterTypes_.find(resolvedParameterKey);
            if (parameterTypesIt == functionParameterTypes_.end())
                core::throwDiagnostic(call->location, "missing function parameter metadata in codegen: " + call->callee);
            const auto &parameterTypes = parameterTypesIt->second;
            const std::string resolvedAbiKey = resolveCodegenFunctionLookupKey(functionAbis_, resolvedCalleeKey);
            const auto abiIt = resolvedAbiKey.empty() ? functionAbis_.end() : functionAbis_.find(resolvedAbiKey);
            const std::string functionAbi = abiIt == functionAbis_.end() ? "rail" : abiIt->second;
            const bool callbackReference = call->arguments.empty() && !parameterTypes.empty();
            if (callbackReference)
                return builder_->CreatePtrToInt(callee, llvm::Type::getInt64Ty(context_), resolvedCalleeKey + ".fnptr");

            const auto resolvedExternSymbol = [&]() -> std::string
            {
                if (const auto symbolKey = resolveCodegenFunctionLookupKey(functionSymbolNames_, resolvedCalleeKey); !symbolKey.empty())
                {
                    if (const auto symbolIt = functionSymbolNames_.find(symbolKey); symbolIt != functionSymbolNames_.end())
                        return symbolIt->second;
                }
                if (const auto symbolIt = functionSymbolNames_.find(call->callee); symbolIt != functionSymbolNames_.end())
                    return symbolIt->second;
                return call->callee;
            }();

            if (resolvedExternSymbol == "malloc" && call->arguments.size() == 1 && expr.inferredType.isPointer())
            {
                auto *bytes = emitExpr(*call->arguments[0]);
                bytes = castValue(bytes, call->arguments[0]->inferredType, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
                auto *aligned = emitAlignedAlloc(bytes, "intrinsic.malloc");
                return castValue(aligned, core::TypeRef{core::BuiltinTypeKind::UInt, ""}, expr.inferredType);
            }

            if (resolvedExternSymbol == "rail.system.syscall3" && call->arguments.size() == 7)
            {
                std::vector<llvm::Value *> syscallArgs;
                syscallArgs.reserve(7);
                for (std::size_t i = 0; i < 7; ++i)
                {
                    auto *arg = emitExpr(*call->arguments[i]);
                    arg = castValue(arg, call->arguments[i]->inferredType, core::TypeRef{core::BuiltinTypeKind::Long, ""});
                    if (!arg->getType()->isIntegerTy(64))
                        arg = emitCheckedIntCast(*builder_, context_, arg, llvm::Type::getInt64Ty(context_), true, "syscall3.arg" + std::to_string(i));
                    syscallArgs.push_back(arg);
                }

                auto *syscallType = llvm::FunctionType::get(
                    llvm::Type::getInt64Ty(context_),
                    std::vector<llvm::Type *>(7, llvm::Type::getInt64Ty(context_)),
                    false);

                auto *inlineAsm = llvm::InlineAsm::get(
                    syscallType,
                    "syscall",
                    "={rax},0,{rdi},{rsi},{rdx},{r10},{r8},{r9},~{rcx},~{r11},~{memory},~{cc}",
                    true,
                    false);

                return builder_->CreateCall(inlineAsm, syscallArgs, "syscall3.call");
            }

            if (resolvedExternSymbol == "free" && call->arguments.size() == 1)
            {
                auto *pointer = emitExpr(*call->arguments[0]);
                if (!pointer->getType()->isPointerTy())
                    pointer = builder_->CreateIntToPtr(pointer, llvm::PointerType::get(context_, 0), "intrinsic.free.ptr");
                else
                    pointer = builder_->CreatePointerCast(pointer, llvm::PointerType::get(context_, 0), "intrinsic.free.ptr");
                builder_->CreateCall(getOrCreateFree(), {pointer});
                return llvm::PoisonValue::get(llvm::Type::getInt8Ty(context_));
            }

            if (resolvedExternSymbol == "memcpy" && (call->arguments.size() == 3 || call->arguments.size() == 4))
            {
                auto stripPointerSurfaceSyntax = [&](const ast::Expr &argExpr) -> const ast::Expr *
                {
                    const ast::Expr *sourceExpr = &argExpr;
                    while (true)
                    {
                        if (const auto *paren = dynamic_cast<const ast::ParenExpr *>(sourceExpr))
                        {
                            sourceExpr = paren->operand.get();
                            continue;
                        }
                        if (const auto *cast = dynamic_cast<const ast::CastExpr *>(sourceExpr))
                        {
                            sourceExpr = cast->operand.get();
                            continue;
                        }
                        break;
                    }
                    return sourceExpr;
                };

                auto deriveMemcpyFacts = [&](const ast::Expr &argExpr, llvm::Value *emittedValue) -> internal::PointerFacts
                {
                    const ast::Expr *sourceExpr = stripPointerSurfaceSyntax(argExpr);
                    llvm::Type *pointeeHint = nullptr;
                    if (sourceExpr->inferredType.isPointer())
                    {
                        const auto pointeeType = sourceExpr->inferredType.pointeeType();
                        if (!pointeeType.isVoid() && pointeeType.kind != core::BuiltinTypeKind::Unknown)
                            pointeeHint = toLLVMType(pointeeType);
                    }

                    auto facts = emittedValue != nullptr && emittedValue->getType()->isPointerTy()
                                     ? internal::derivePointerFactsFromValue(module_->getDataLayout(), emittedValue, pointeeHint)
                                     : internal::PointerFacts{};

                    if (const auto *callExpr = dynamic_cast<const ast::CallExpr *>(sourceExpr))
                    {
                        if (callExpr->callee == "malloc")
                        {
                            auto allocFacts = internal::makeAlignedAllocationFacts(64);
                            facts = internal::mergePointerFacts(facts, allocFacts);
                        }
                    }

                    const bool preferInternalFloor = facts.internal || facts.owned;
                    facts = internal::strengthenTransferFacts(module_->getDataLayout(),
                                                             facts,
                                                             pointeeHint,
                                                             preferInternalFloor,
                                                             16,
                                                             64);
                    return facts;
                };

                auto *dst = emitExpr(*call->arguments[0]);
                auto *src = emitExpr(*call->arguments[1]);
                auto *size = emitExpr(*call->arguments[2]);
                if (!dst->getType()->isPointerTy())
                    dst = builder_->CreateIntToPtr(dst, llvm::PointerType::get(context_, 0), "intrinsic.memcpy.dst");
                else
                    dst = builder_->CreatePointerCast(dst, llvm::PointerType::get(context_, 0), "intrinsic.memcpy.dst");
                if (!src->getType()->isPointerTy())
                    src = builder_->CreateIntToPtr(src, llvm::PointerType::get(context_, 0), "intrinsic.memcpy.src");
                else
                    src = builder_->CreatePointerCast(src, llvm::PointerType::get(context_, 0), "intrinsic.memcpy.src");

                auto dstFacts = deriveMemcpyFacts(*call->arguments[0], dst);
                auto srcFacts = deriveMemcpyFacts(*call->arguments[1], src);

                size = castValue(size, call->arguments[2]->inferredType, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
                if (!size->getType()->isIntegerTy(64))
                    size = emitCheckedZeroExtendOrTrunc(*builder_, context_, size, llvm::Type::getInt64Ty(context_), "intrinsic.memcpy.size");
                internal::emitByteTransfer(*builder_,
                                           *module_,
                                           context_,
                                           dst,
                                           dstFacts,
                                           src,
                                           srcFacts,
                                           size,
                                           internal::ByteTransferSemantics::NoOverlap,
                                           "intrinsic.memcpy");
                if (expr.inferredType.isVoid())
                    return llvm::PoisonValue::get(llvm::Type::getInt8Ty(context_));
                return castValue(dst, core::TypeRef{core::BuiltinTypeKind::UInt, ""}, expr.inferredType);
            }

            if (callee->isDeclaration())
            {
                const auto symbolKey = resolveCodegenFunctionLookupKey(functionSymbolNames_, resolvedCalleeKey);
                const auto &symbolName = functionSymbolNames_.at(symbolKey.empty() ? resolvedCalleeKey : symbolKey);
                if (!manualLinkFunctionSymbols_.contains(symbolName) && symbolName.rfind("llvm.", 0) != 0)
                    usedExternCSymbols_.insert(symbolName);
            }
            if (currentClass_ != nullptr && resolvedExternSymbol == "malloc" && call->arguments.size() == 1 && expr.inferredType.isPointer())
            {
                auto *bytes = emitExpr(*call->arguments[0]);
                bytes = castValue(bytes, call->arguments[0]->inferredType, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
                auto *aligned = emitAlignedAlloc(bytes, "struct.malloc");
                return castValue(aligned, core::TypeRef{core::BuiltinTypeKind::UInt, ""}, expr.inferredType);
            }
            std::vector<llvm::Value *> args;
            if (const auto split = resolvedCalleeKey.rfind("::"); split != std::string::npos)
            {
                const std::string owner = resolvedCalleeKey.substr(0, split);
                const std::string methodName = resolvedCalleeKey.substr(split + 2);
                if (const auto classIt = classes_.find(owner); classIt != classes_.end())
                {
                    const auto methodIt = classIt->second.methods.find(methodName);
                    if (methodIt != classIt->second.methods.end() && methodIt->second->isStatic && !classIt->second.isStatic)
                    {
                        auto *temp = createEntryAlloca(currentFunction_, classIt->second.type, methodName + ".static.self");
                        builder_->CreateStore(emitDefaultClassValue(core::TypeRef{core::BuiltinTypeKind::Class, owner}), temp);
                        args.push_back(temp);
                    }
                }
            }
            const auto materializeStrCallArgumentPointer = [&](const ast::Expr &argumentExpr,
                                                              llvm::Value *value,
                                                              const core::TypeRef &fromType,
                                                              const std::string &baseName) -> llvm::Value *
            {
                const ast::Expr *root = &argumentExpr;
                while (const auto *paren = dynamic_cast<const ast::ParenExpr *>(root))
                    root = paren->operand.get();

                (void)root;
                (void)argumentExpr;
                (void)baseName;
                return castValue(value, fromType, core::TypeRef{core::BuiltinTypeKind::String, ""});
            };

            const auto appendPackedRailVariadics = [&](std::size_t startIndex)
            {
                std::vector<llvm::Value *> vargs;
                for (std::size_t i = startIndex; i < call->arguments.size(); ++i)
                {
                    llvm::Value *value = emitExpr(*call->arguments[i]);
                    vargs.push_back(emitRuntimeVariadicTag(*call->arguments[i]));
                    value = packRailVariadicPayload(value, call->arguments[i]->inferredType, call->callee + ".varg", call->arguments[i]->location);
                    vargs.push_back(value);
                }
                args.push_back(llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), vargs.size() / 2));
                if (vargs.empty())
                {
                    args.push_back(llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(llvm::PointerType::get(context_, 0))));
                    return;
                }
                auto *arrayType = llvm::ArrayType::get(llvm::Type::getInt64Ty(context_), static_cast<std::uint64_t>(vargs.size()));
                auto *stackBuffer = createEntryAlloca(currentFunction_, arrayType, call->callee + ".vargs.stack");
                auto *typedBase = builder_->CreateInBoundsGEP(
                    arrayType,
                    stackBuffer,
                    {llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0),
                     llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0)},
                    call->callee + ".vargs.base");
                for (std::size_t i = 0; i < vargs.size(); ++i)
                {
                    auto *ptr = builder_->CreateGEP(llvm::Type::getInt64Ty(context_), typedBase, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), i));
                    builder_->CreateStore(vargs[i], ptr);
                }
                args.push_back(builder_->CreatePointerCast(typedBase, llvm::PointerType::get(context_, 0)));
            };
            const std::size_t fixedCount = parameterTypes.size();
            const ast::VariadicForwardExpr *forwardExpr = (call->arguments.size() == fixedCount + 1)
                                                              ? dynamic_cast<const ast::VariadicForwardExpr *>(call->arguments.back().get())
                                                              : nullptr;
            for (std::size_t i = 0; i < std::min(call->arguments.size(), fixedCount); ++i)
            {
                llvm::Value *value = emitExpr(*call->arguments[i]);
                if (functionAbi == "c" && parameterTypes[i].isArray() && callee->isDeclaration())
                {
                    auto *arrayAddr = emitAddressOf(*call->arguments[i]);
                    value = emitArrayDataPointer(arrayAddr, call->arguments[i]->inferredType);
                }
                else if (parameterTypes[i].isString())
                {
                    value = materializeStrCallArgumentPointer(*call->arguments[i], value, call->arguments[i]->inferredType, call->callee + ".arg" + std::to_string(i));
                }
                else if (parameterTypes[i].kind == core::BuiltinTypeKind::Class && parameterTypes[i].structRef)
                {
                    value = emitObjectPointer(*call->arguments[i]);
                }
                else
                {
                    value = castValue(value, call->arguments[i]->inferredType, parameterTypes[i]);
                }
                args.push_back(value);
            }
            const bool isExternCVarArg = functionAbi == "c" && callee->isVarArg();
            if (call->arguments.size() > fixedCount)
            {
                if (isExternCVarArg)
                {
                    if (forwardExpr != nullptr)
                    {
                        auto *sizeAlloca = lookupLocal(forwardExpr->name + "_size", forwardExpr->location);
                        auto *dataAlloca = lookupLocal(forwardExpr->name + "_data", forwardExpr->location);
                        auto *sizeValue = builder_->CreateLoad(sizeAlloca->getAllocatedType(), sizeAlloca, forwardExpr->name + ".fwd.size");
                        auto *dataValue = builder_->CreateLoad(llvm::PointerType::get(context_, 0), dataAlloca, forwardExpr->name + ".fwd.data");
                        std::vector<llvm::Type *> forwardedTypes;
                        auto *calleeType = callee->getFunctionType();
                        for (unsigned i = 0; i < calleeType->getNumParams(); ++i)
                            forwardedTypes.push_back(calleeType->getParamType(i));
                        forwardedTypes.push_back(llvm::Type::getInt64Ty(context_));
                        forwardedTypes.push_back(llvm::PointerType::get(context_, 0));
                        auto *forwardType = llvm::FunctionType::get(calleeType->getReturnType(), forwardedTypes, false);
                        auto *forwardCallee = builder_->CreatePointerCast(callee, llvm::PointerType::get(context_, 0), call->callee + ".variadic.forward");
                        args.push_back(sizeValue);
                        args.push_back(dataValue);
                        return builder_->CreateCall(forwardType, forwardCallee, args, forwardType->getReturnType()->isVoidTy() ? "" : call->callee + ".call");
                    }
                    std::string printfFormat;
                    bool hasPrintfFormat = false;
                    const bool isScanf = (call->callee == "scanf");
                    if (call->callee == "printf" && !call->arguments.empty())
                    {
                        if (const auto *fmt = dynamic_cast<const ast::StringLiteralExpr *>(call->arguments[0].get()))
                        {
                            printfFormat = fmt->value;
                            hasPrintfFormat = true;
                        }
                    }
                    for (std::size_t i = fixedCount; i < call->arguments.size(); ++i)
                    {
                        llvm::Value *value = emitExpr(*call->arguments[i]);
                        if (hasPrintfFormat)
                            value = adaptExternVarArgForPrintf(*call->arguments[i], value, printfFormat);
                        else if (isScanf && call->arguments[i]->inferredType.kind == core::BuiltinTypeKind::Unknown && value->getType()->isIntegerTy())
                            value = builder_->CreateIntToPtr(value, llvm::PointerType::get(context_, 0), "scanf.vararg.ptr");
                        args.push_back(value);
                    }
                }
                else
                {
                    if (forwardExpr != nullptr)
                    {
                        auto *sizeAlloca = lookupLocal(forwardExpr->name + "_size", forwardExpr->location);
                        auto *dataAlloca = lookupLocal(forwardExpr->name + "_data", forwardExpr->location);
                        args.push_back(builder_->CreateLoad(sizeAlloca->getAllocatedType(), sizeAlloca, forwardExpr->name + ".fwd.size"));
                        args.push_back(builder_->CreateLoad(llvm::PointerType::get(context_, 0), dataAlloca, forwardExpr->name + ".fwd.data"));
                    }
                    else
                    {
                        appendPackedRailVariadics(fixedCount);
                    }
                }
            }
            auto *callResult = builder_->CreateCall(callee, args, callee->getFunctionType()->getReturnType()->isVoidTy() ? "" : call->callee + ".call");
            return callResult;
        }
        core::throwDiagnostic(expr.location, "unsupported expression during LLVM emission");
    }

    llvm::Value *CodeGenerator::emitAddressOf(const ast::Expr &expr)
    {
        if (const auto *variable = dynamic_cast<const ast::VariableExpr *>(&expr))
        {
            for (auto it = localScopes_.rbegin(); it != localScopes_.rend(); ++it)
            {
                if (const auto found = it->find(variable->name); found != it->end())
                    return found->second;
            }
            if (const auto found = globals_.find(variable->name); found != globals_.end())
                return found->second;
        }
        if (const auto *member = dynamic_cast<const ast::MemberExpr *>(&expr))
        {
            if (member->object->inferredType.isString())
            {
                auto *stringValue = castValue(emitExpr(*member->object), member->object->inferredType, core::TypeRef{core::BuiltinTypeKind::String, ""});
                if (member->member == "buffer" || member->member == "data")
                {
                    auto *tmp = createEntryAlloca(currentFunction_, toLLVMType(core::TypeRef{core::BuiltinTypeKind::String, ""}), member->member + ".str.addr.base");
                    builder_->CreateStore(stringValue, tmp);
                    return tmp;
                }
                auto *ptr = builder_->CreatePointerCast(stringValue, llvm::PointerType::get(context_, 0), member->member + ".len.ptr");
                auto *empty = builder_->CreateGlobalStringPtr("");
                auto *isNull = builder_->CreateICmpEQ(ptr, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(llvm::PointerType::get(context_, 0))), member->member + ".len.null");
                auto *safe = builder_->CreateSelect(isNull, empty, ptr, member->member + ".len.safe");
                auto *len64 = builder_->CreateCall(getOrCreateStrlen(), {safe}, member->member + ".len");
                auto *len32 = emitCheckedIntCast(*builder_, context_, len64, llvm::Type::getInt32Ty(context_), false, member->member + ".len32");
                auto *tmp = createEntryAlloca(currentFunction_, llvm::Type::getInt32Ty(context_), member->member + ".len.addr.base");
                builder_->CreateStore(len32, tmp);
                return tmp;
            }
            auto objectType = member->object->inferredType;
            if (objectType.kind != core::BuiltinTypeKind::Class || objectType.name.empty() || !objectType.genericArguments.empty())
                objectType = resolveObjectClassType(*member->object);
            const auto &layout = requireClassLayoutByName(classes_, objectType.name, member->location, "member access");
            if (const auto staticField = layout.staticFields.find(member->member); staticField != layout.staticFields.end())
            {
                usedExternCSymbols_.insert(staticField->second->getName().str());
                return staticField->second;
            }
            const auto fieldIndexIt = layout.fieldIndices.find(member->member);
            if (fieldIndexIt == layout.fieldIndices.end())
                core::throwDiagnostic(member->location, "unknown field in codegen member access: " + member->member);
            auto *fieldPtr = emitObjectPointer(*member->object);
            return builder_->CreateStructGEP(layout.type, fieldPtr, static_cast<unsigned>(fieldIndexIt->second), member->member + ".addr");
        }
        if (const auto *indexExpr = dynamic_cast<const ast::IndexExpr *>(&expr))
        {
            if (indexExpr->object->inferredType.isClass())
            {
                auto objectType = indexExpr->object->inferredType;
                if (objectType.kind != core::BuiltinTypeKind::Class || objectType.name.empty() || !objectType.genericArguments.empty())
                    objectType = resolveObjectClassType(*indexExpr->object);
                const auto &layout = requireClassLayoutByName(classes_, objectType.name, indexExpr->location, "index access");
                const auto storageField = detectIndexedStorageField(layout);
                if (!storageField.empty())
                {
                    auto *objectPtr = emitObjectPointer(*indexExpr->object);
                    const auto fieldIndex = layout.fieldIndices.at(storageField);
                    auto *fieldPtr = builder_->CreateStructGEP(layout.type, objectPtr, static_cast<unsigned>(fieldIndex), storageField + ".index.addr");
                    const auto storageType = layout.fieldTypes.at(storageField);
                    if (storageType.isArray())
                    {
                        auto *currentSize = emitArraySizeValue(fieldPtr);
                        auto *dataPtr = emitArrayDataPointer(fieldPtr, storageType);
                        auto *indexValue = emitExpr(*indexExpr->index);
                        indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);
                        auto *indexInRange = builder_->CreateICmpULT(indexValue, currentSize);
                        (void)emitTrapIf(*builder_, *module_, context_, currentFunction_, indexInRange);
                        auto elementType = makeArrayElementType(storageType);
                        auto *elementLLVMType = toLLVMType(elementType);
                        auto *typedPtr = emitArrayTypedData(*builder_, dataPtr, elementLLVMType);
                        return builder_->CreateInBoundsGEP(elementLLVMType, typedPtr, indexValue, "struct.array.idx.addr");
                    }
                    if (storageType.isPointer())
                    {
                        auto elementType = storageType.pointeeType();
                        auto *basePtr = builder_->CreateLoad(toLLVMType(storageType), fieldPtr, storageField + ".load");
                        auto *indexValue = emitExpr(*indexExpr->index);
                        indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);
                        auto *elementLLVMType = toLLVMType(elementType);
                        auto *typedBase = builder_->CreatePointerCast(basePtr, llvm::PointerType::get(context_, 0));
                        return builder_->CreateInBoundsGEP(elementLLVMType, typedBase, indexValue, "struct.ptr.idx.addr");
                    }
                }
            }
            if (indexExpr->object->inferredType.isArray())
            {
                auto *arrayAddress = emitAddressOf(*indexExpr->object);
                auto *currentSize = emitArraySizeValue(arrayAddress);
                auto *dataPtr = emitArrayDataPointer(arrayAddress, indexExpr->object->inferredType);
                auto *indexValue = emitExpr(*indexExpr->index);
                indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);
                auto *indexInRange = builder_->CreateICmpULT(indexValue, currentSize);
                (void)emitTrapIf(*builder_, *module_, context_, currentFunction_, indexInRange);
                auto elementType = makeArrayElementType(indexExpr->object->inferredType);
                auto *elementLLVMType = toLLVMType(elementType);
                auto *typedPtr = emitArrayTypedData(*builder_, dataPtr, elementLLVMType);
                return builder_->CreateInBoundsGEP(elementLLVMType, typedPtr, indexValue, "array.idx.addr");
            }
            if (indexExpr->object->inferredType.isPointer())
            {
                auto elementType = indexExpr->object->inferredType.pointeeType();
                auto *basePtr = emitExpr(*indexExpr->object);
                auto *indexValue = emitExpr(*indexExpr->index);
                indexValue = builder_->CreateIntCast(indexValue, llvm::Type::getInt64Ty(context_), false);
                auto *elementLLVMType = toLLVMType(elementType);
                auto *typedBase = builder_->CreatePointerCast(basePtr, llvm::PointerType::get(context_, 0));
                return builder_->CreateInBoundsGEP(elementLLVMType, typedBase, indexValue, "ptr.idx.addr");
            }
        }
        core::throwDiagnostic(expr.location, "address-of currently only supports variables, fields, and indexed elements");
    }

    llvm::Value *CodeGenerator::emitObjectPointer(const ast::Expr &expr)
    {
        if (const auto *method = dynamic_cast<const ast::MethodCallExpr *>(&expr))
        {
            if (method->returnsSelf)
            {
                (void)emitExpr(expr);
                return emitObjectPointer(*method->object);
            }
        }

        if (const auto *variable = dynamic_cast<const ast::VariableExpr *>(&expr))
        {
            for (auto it = localScopes_.rbegin(); it != localScopes_.rend(); ++it)
            {
                if (const auto found = it->find(variable->name); found != it->end())
                {
                    auto *alloca = found->second;
                    if (alloca->getAllocatedType()->isPointerTy())
                        return builder_->CreateLoad(alloca->getAllocatedType(), alloca, variable->name + ".self.ptr");
                    return alloca;
                }
            }

            if (const auto globalIt = globals_.find(variable->name); globalIt != globals_.end())
            {
                return globalIt->second;
            }

            if (expr.inferredType.isClass())
            {
                const auto classIt = classes_.find(expr.inferredType.name);
                if (classIt != classes_.end() && classIt->second.isStatic && classIt->second.staticInstance != nullptr)
                    return classIt->second.staticInstance;
            }

            core::throwDiagnostic(variable->location, "unknown struct object: " + variable->name);
        }

        if (const auto *member = dynamic_cast<const ast::MemberExpr *>(&expr))
        {
            if (member->object->inferredType.isString())
            {
                auto *stringValue = castValue(emitExpr(*member->object), member->object->inferredType, core::TypeRef{core::BuiltinTypeKind::String, ""});
                if (member->member == "buffer" || member->member == "data")
                {
                    auto *tmp = createEntryAlloca(currentFunction_, toLLVMType(core::TypeRef{core::BuiltinTypeKind::String, ""}), member->member + ".str.addr.base");
                    builder_->CreateStore(stringValue, tmp);
                    return tmp;
                }
                auto *ptr = builder_->CreatePointerCast(stringValue, llvm::PointerType::get(context_, 0), member->member + ".len.ptr");
                auto *empty = builder_->CreateGlobalStringPtr("");
                auto *isNull = builder_->CreateICmpEQ(ptr, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(llvm::PointerType::get(context_, 0))), member->member + ".len.null");
                auto *safe = builder_->CreateSelect(isNull, empty, ptr, member->member + ".len.safe");
                auto *len64 = builder_->CreateCall(getOrCreateStrlen(), {safe}, member->member + ".len");
                auto *len32 = emitCheckedIntCast(*builder_, context_, len64, llvm::Type::getInt32Ty(context_), false, member->member + ".len32");
                auto *tmp = createEntryAlloca(currentFunction_, llvm::Type::getInt32Ty(context_), member->member + ".len.addr.base");
                builder_->CreateStore(len32, tmp);
                return tmp;
            }
            auto objectType = member->object->inferredType;
            if (objectType.kind != core::BuiltinTypeKind::Class || objectType.name.empty() || !objectType.genericArguments.empty())
                objectType = resolveObjectClassType(*member->object);
            const auto &layout = requireClassLayoutByName(classes_, objectType.name, member->location, "member access");
            if (const auto staticField = layout.staticFields.find(member->member); staticField != layout.staticFields.end())
            {
                usedExternCSymbols_.insert(staticField->second->getName().str());
                return staticField->second;
            }
            const auto fieldIndexIt = layout.fieldIndices.find(member->member);
            if (fieldIndexIt == layout.fieldIndices.end())
                core::throwDiagnostic(member->location, "unknown field in codegen member access: " + member->member);
            auto *basePtr = emitObjectPointer(*member->object);
            return builder_->CreateStructGEP(layout.type, basePtr, static_cast<unsigned>(fieldIndexIt->second), member->member + ".addr");
        }

        if (expr.inferredType.isClass())
        {
            auto *temporary = createEntryAlloca(currentFunction_, toLLVMType(expr.inferredType), "chain.tmp");
            builder_->CreateStore(emitExpr(expr), temporary);
            return temporary;
        }

        core::throwDiagnostic(expr.location, "expression is not addressable as a struct object");
    }

    llvm::Value *CodeGenerator::emitRuntimeVariadicTag(const ast::Expr &expr)
    {
        if (const auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr))
        {
            if (unary->op == '&')
                return llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), variadicTagForType(unary->operand->inferredType) | VariadicRefFlag);
        }
        if (const auto *indexExpr = dynamic_cast<const ast::IndexExpr *>(&expr))
        {
            if (const auto *var = dynamic_cast<const ast::VariableExpr *>(indexExpr->object.get()))
            {
                for (auto it = localTypeScopes_.rbegin(); it != localTypeScopes_.rend(); ++it)
                {
                    if (it->contains(var->name + "_size"))
                    {
                        auto *baseAlloca = lookupLocal(var->name + "_data", expr.location);
                        auto *base = builder_->CreateLoad(llvm::PointerType::get(context_, 0), baseAlloca, var->name + ".data.tagbase");
                        llvm::Value *index = emitExpr(*indexExpr->index);
                        index = builder_->CreateIntCast(index, llvm::Type::getInt64Ty(context_), false);
                        auto *tagIndex = builder_->CreateMul(index, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 2));
                        auto *ptr = builder_->CreateGEP(llvm::Type::getInt64Ty(context_), base, tagIndex);
                        return builder_->CreateLoad(llvm::Type::getInt64Ty(context_), ptr, var->name + ".tag");
                    }
                }
            }
        }
        if (const auto *var = dynamic_cast<const ast::VariableExpr *>(&expr))
        {
            for (auto it = localTypeScopes_.rbegin(); it != localTypeScopes_.rend(); ++it)
            {
                if (it->contains(var->name + "__tag"))
                {
                    auto *tagAlloca = lookupLocal(var->name + "__tag", expr.location);
                    return builder_->CreateLoad(llvm::Type::getInt64Ty(context_), tagAlloca, var->name + ".tag.load");
                }
            }
        }
        return llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), variadicTagForType(expr.inferredType));
    }

    llvm::Value *CodeGenerator::adaptExternVarArgForPrintf(const ast::Expr &expr, llvm::Value *value, const std::string &format)
    {
        const char spec = firstPrintfSpecifier(format);
        if (expr.inferredType.kind != core::BuiltinTypeKind::Unknown)
        {
            if (expr.inferredType.isString() && spec == 's')
                return castValue(value, expr.inferredType, core::TypeRef{core::BuiltinTypeKind::String, ""});
            if (spec == 'c' && expr.inferredType.kind == core::BuiltinTypeKind::Char)
                return emitCheckedIntCast(*builder_, context_, value, llvm::Type::getInt32Ty(context_), false, "printf.char");
            return value;
        }
        if (spec == 's')
            return value->getType()->isPointerTy() ? value : builder_->CreateIntToPtr(value, llvm::PointerType::get(context_, 0), "printf.vararg.str");
        if (spec == 'f' || spec == 'g' || spec == 'e')
        {
            if (value->getType()->isDoubleTy())
                return value;
            if (value->getType()->isFloatTy())
                return builder_->CreateFPExt(value, llvm::Type::getDoubleTy(context_), "printf.vararg.double");
            if (value->getType()->isIntegerTy(64))
                return builder_->CreateBitCast(value, llvm::Type::getDoubleTy(context_), "printf.vararg.double");
            if (value->getType()->isIntegerTy())
                return builder_->CreateSIToFP(value, llvm::Type::getDoubleTy(context_), "printf.vararg.double");
        }
        if (spec == 'd' || spec == 'i')
            return emitCheckedIntCast(*builder_, context_, value, llvm::Type::getInt32Ty(context_), true, "printf.vararg.int");
        if (spec == 'u' || spec == 'x' || spec == 'X' || spec == 'o')
            return emitCheckedIntCast(*builder_, context_, value, llvm::Type::getInt32Ty(context_), false, "printf.vararg.uint");
        if (spec == 'c')
            return emitCheckedIntCast(*builder_, context_, value, llvm::Type::getInt32Ty(context_), false, "printf.vararg.char");
        if (spec == 'p')
            return builder_->CreateIntToPtr(value, llvm::PointerType::get(context_, 0), "printf.vararg.ptr");
        return value;
    }

    llvm::Value *CodeGenerator::packRailVariadicPayload(llvm::Value *payload, const core::TypeRef &payloadType, const std::string &name, const core::SourceLocation &location)
    {
        const auto projectAggregatePointer = [&](llvm::Value *aggregate, const std::string &tag) -> llvm::Value *
        {
            if (aggregate == nullptr || !aggregate->getType()->isStructTy())
                return nullptr;
            auto *structType = llvm::dyn_cast<llvm::StructType>(aggregate->getType());
            if (structType != nullptr && structType->getNumElements() > 0 && structType->getElementType(0)->isPointerTy())
                return builder_->CreateExtractValue(aggregate, {0}, tag + ".agg.ptr");
            return nullptr;
        };

        if (payloadType.isString())
        {
            llvm::Value *ptr = payload;
            if (ptr != nullptr && ptr->getType()->isIntegerTy())
                ptr = builder_->CreateIntToPtr(ptr, llvm::PointerType::get(context_, 0), name + ".str.ptr");
            else if (ptr != nullptr && ptr->getType()->isPointerTy() && ptr->getType() != llvm::PointerType::get(context_, 0))
                ptr = builder_->CreatePointerCast(ptr, llvm::PointerType::get(context_, 0), name + ".str.ptr");
            if (ptr != nullptr && ptr->getType()->isPointerTy())
                return builder_->CreatePtrToInt(ptr, llvm::Type::getInt64Ty(context_), name + ".str.i64");
        }
        if (auto *aggregatePtr = projectAggregatePointer(payload, name))
            return builder_->CreatePtrToInt(aggregatePtr, llvm::Type::getInt64Ty(context_), name + ".agg.i64");
        if (payloadType.kind == core::BuiltinTypeKind::Class)
        {
            if (const auto it = classes_.find(payloadType.name); it != classes_.end() && isTextLikeClassLayout(it->second))
            {
                const auto dataField = detectTextDataField(it->second);
                if (!dataField.empty() && it->second.fieldIndices.contains(dataField))
                {
                    const auto dataIndex = static_cast<unsigned>(it->second.fieldIndices.at(dataField));
                    llvm::Value *ptr = payload->getType()->isPointerTy()
                        ? builder_->CreateLoad(toLLVMType(it->second.fieldTypes.at(dataField)), builder_->CreateStructGEP(it->second.type, payload, dataIndex), dataField + ".varg.load")
                        : builder_->CreateExtractValue(payload, {dataIndex}, dataField + ".varg.extract");
                    if (ptr->getType()->isPointerTy())
                        return builder_->CreatePtrToInt(ptr, llvm::Type::getInt64Ty(context_), name + ".text.i64");
                }
            }
        }
        if (payload->getType()->isIntegerTy())
            return emitCheckedIntCast(*builder_, context_, payload, llvm::Type::getInt64Ty(context_), false, name + ".int.i64");
        if (payload->getType()->isPointerTy())
            return builder_->CreatePtrToInt(payload, llvm::Type::getInt64Ty(context_), name + ".ptr.i64");
        if (payload->getType()->isDoubleTy())
            return builder_->CreateBitCast(payload, llvm::Type::getInt64Ty(context_), name + ".f64.i64");
        if (payload->getType()->isFloatTy())
        {
            auto *bits = builder_->CreateBitCast(payload, llvm::Type::getInt32Ty(context_), name + ".f32.bits");
            return emitCheckedZeroExtendOrTrunc(*builder_, context_, bits, llvm::Type::getInt64Ty(context_), name + ".f32.i64");
        }
        core::throwDiagnostic(location, "unsupported variadic payload type during LLVM emission");
    }

    llvm::Value *CodeGenerator::castValue(llvm::Value *value, const core::TypeRef &from, const core::TypeRef &to)
    {
        const auto projectAggregatePointer = [&](llvm::Value *aggregate, const std::string &tag) -> llvm::Value *
        {
            if (aggregate == nullptr || !aggregate->getType()->isStructTy())
                return nullptr;
            auto *structType = llvm::dyn_cast<llvm::StructType>(aggregate->getType());
            if (structType != nullptr && structType->getNumElements() > 0 && structType->getElementType(0)->isPointerTy())
                return builder_->CreateExtractValue(aggregate, {0}, tag + ".agg.ptr");
            return nullptr;
        };

        const auto makeSafeString = [&](llvm::Value *ptr, const std::string &tag) -> llvm::Value *
        {
            if (ptr->getType()->isIntegerTy())
                ptr = builder_->CreateIntToPtr(ptr, llvm::PointerType::get(context_, 0), tag + ".ptr");
            else if (ptr->getType()->isPointerTy() && ptr->getType() != llvm::PointerType::get(context_, 0))
                ptr = builder_->CreatePointerCast(ptr, llvm::PointerType::get(context_, 0), tag + ".cast");
            auto *empty = builder_->CreateGlobalStringPtr("");
            auto *isNull = builder_->CreateICmpEQ(ptr, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(llvm::PointerType::get(context_, 0))), tag + ".null");
            return builder_->CreateSelect(isNull, empty, ptr, tag + ".safe");
        };

        const auto coerceAggregateToString = [&](llvm::Value *aggregate) -> llvm::Value *
        {
            if (aggregate == nullptr || !to.isString() || !aggregate->getType()->isStructTy())
                return nullptr;

            for (const auto &[_, layout] : classes_)
            {
                if (layout.type != aggregate->getType() || !isTextLikeClassLayout(layout))
                    continue;

                const auto dataField = detectTextDataField(layout);
                if (dataField.empty() || !layout.fieldIndices.contains(dataField))
                    continue;

                const auto dataIndex = static_cast<unsigned>(layout.fieldIndices.at(dataField));
                llvm::Value *ptr = builder_->CreateExtractValue(aggregate, {dataIndex}, dataField + ".str.extract");
                if (!ptr->getType()->isPointerTy())
                    continue;
                return builder_->CreatePointerCast(ptr, llvm::PointerType::get(context_, 0), "str.fromagg.ptr");
            }
            return nullptr;
        };

        if (to.isString())
        {
            if (value->getType()->isPointerTy())
                return value->getType() == toLLVMType(to) ? value : builder_->CreatePointerCast(value, toLLVMType(to), "str.cast");
            if (auto *aggregateAsStr = coerceAggregateToString(value))
                return aggregateAsStr;
        }

        if (from == to && value->getType() == toLLVMType(to))
        {
            return value;
        }

        const bool fromPointerLike = isPointerLikeValueType(from);
        const bool toPointerLike = isPointerLikeValueType(to);

        if (to.isClass())
        {
            const auto factoryKey = to.name + "::from(" + core::toString(from) + ")";
            if (const auto factoryIt = functions_.find(factoryKey); factoryIt != functions_.end())
                return builder_->CreateCall(factoryIt->second, {value}, to.name + ".from");
        }

        if (from.isString() && to.isBool())
        {
            auto *safe = makeSafeString(value, "str.tobool");
            auto *len64 = builder_->CreateCall(getOrCreateStrlen(), {safe}, "str.tobool.len");
            return builder_->CreateICmpNE(len64, llvm::ConstantInt::get(len64->getType(), 0), "str.tobool");
        }

        if (from.isString() && to.isPointer())
        {
            auto *ptr = value;
            if (ptr->getType()->isPointerTy() && ptr->getType() != toLLVMType(to))
                ptr = builder_->CreatePointerCast(ptr, toLLVMType(to), "str.toptr.cast");
            return ptr;
        }

        if (from.isString() && to.kind == core::BuiltinTypeKind::String)
        {
            if (value->getType()->isPointerTy() && value->getType() != toLLVMType(to))
                return builder_->CreatePointerCast(value, toLLVMType(to), "str.data.cast");
            return value;
        }

        if ((from.kind == core::BuiltinTypeKind::String || (from.isPointer() && from.pointeeType().isChar())) && to.isString())
        {
            llvm::Value *ptr = value;
            if (ptr->getType()->isIntegerTy())
                ptr = builder_->CreateIntToPtr(ptr, llvm::PointerType::get(context_, 0), "str.view.ptr");
            else if (ptr->getType()->isPointerTy() && ptr->getType() != llvm::PointerType::get(context_, 0))
                ptr = builder_->CreatePointerCast(ptr, llvm::PointerType::get(context_, 0), "str.view.cast");
            return ptr;
        }

        if (from.kind == core::BuiltinTypeKind::Class && to.isString())
        {
            if (const auto it = classes_.find(from.name); it != classes_.end() && isTextLikeClassLayout(it->second))
            {
                const auto dataField = detectTextDataField(it->second);
                if (!dataField.empty())
                {
                    const auto dataIndex = static_cast<unsigned>(it->second.fieldIndices.at(dataField));
                    llvm::Value *ptr = value->getType()->isPointerTy()
                        ? builder_->CreateLoad(toLLVMType(it->second.fieldTypes.at(dataField)), builder_->CreateStructGEP(it->second.type, value, dataIndex), dataField + ".str.load")
                        : builder_->CreateExtractValue(value, {dataIndex}, dataField + ".str.extract");
                    return builder_->CreatePointerCast(ptr, llvm::PointerType::get(context_, 0), "str.fromobj.ptr");
                }
            }
        }

        if (from.isArray() && to.isPointer())
        {
            if (value->getType()->isPointerTy())
                return builder_->CreatePointerCast(value, toLLVMType(to), "array.decay.ptr");
            if (value->getType()->isStructTy())
            {
                auto *dataPtr = builder_->CreateExtractValue(value, {0}, "array.decay.data");
                return builder_->CreatePointerCast(dataPtr, toLLVMType(to), "array.decay.cast");
            }
        }

        if (to.kind == core::BuiltinTypeKind::Unknown)
        {
            if (to.isPointer())
            {
                if (value->getType()->isPointerTy())
                    return builder_->CreatePointerCast(value, toLLVMType(to), "to.anyptr");
                if (value->getType()->isIntegerTy())
                    return builder_->CreateIntToPtr(value, toLLVMType(to), "to.anyptr");
                if (auto *aggregatePtr = projectAggregatePointer(value, "to.anyptr"))
                    return builder_->CreatePointerCast(aggregatePtr, toLLVMType(to), "to.anyptr.agg");
                return value;
            }
            if (value->getType()->isIntegerTy(64))
                return value;
            if (auto *aggregatePtr = projectAggregatePointer(value, "to.varitem"))
                return builder_->CreatePtrToInt(aggregatePtr, llvm::Type::getInt64Ty(context_), "to.varitem.agg");
            if (value->getType()->isIntegerTy())
                return emitCheckedIntCast(*builder_, context_, value, llvm::Type::getInt64Ty(context_), false, "to.varitem");
            if (value->getType()->isPointerTy())
                return builder_->CreatePtrToInt(value, llvm::Type::getInt64Ty(context_), "to.varitem");
            if (value->getType()->isDoubleTy())
                return builder_->CreateBitCast(value, llvm::Type::getInt64Ty(context_), "to.varitem");
            if (value->getType()->isFloatTy())
            {
                auto *bits = builder_->CreateBitCast(value, llvm::Type::getInt32Ty(context_), "to.varitem.f32bits");
                return emitCheckedZeroExtendOrTrunc(*builder_, context_, bits, llvm::Type::getInt64Ty(context_), "to.varitem.f32");
            }
        }

        if (toPointerLike)
        {
            if (value->getType()->isPointerTy())
            {
                if (fromPointerLike && toPointerLike)
                    return builder_->CreatePointerCast(value, toLLVMType(to), "ptrlike.cast");
                return value;
            }
            if (value->getType()->isIntegerTy())
                return builder_->CreateIntToPtr(value, toLLVMType(to), isBuiltinTextScalar(to) ? "inttostr" : "inttoptr");
        }

        if (from.kind == core::BuiltinTypeKind::Unknown)
        {
            if (isBuiltinTextScalar(to))
            {
                if (auto *aggregatePtr = projectAggregatePointer(value, "varitem.tostr"))
                    return builder_->CreatePointerCast(aggregatePtr, toLLVMType(to), "varitem.tostr.agg");
                if (value->getType()->isPointerTy())
                    return builder_->CreatePointerCast(value, toLLVMType(to), "varitem.tostr");
                return builder_->CreateIntToPtr(value, toLLVMType(to), "varitem.tostr");
            }
            if (to.isDouble())
            {
                if (value->getType()->isDoubleTy())
                    return value;
                if (value->getType()->isFloatTy())
                    return builder_->CreateFPExt(value, toLLVMType(to), "varitem.todouble.fp");
                if (value->getType()->isPointerTy())
                {
                    auto *bits = builder_->CreatePtrToInt(value, llvm::Type::getInt64Ty(context_), "varitem.todouble.ptrbits");
                    return builder_->CreateUIToFP(bits, toLLVMType(to), "varitem.todouble.ptr");
                }
                return builder_->CreateBitCast(value, toLLVMType(to), "varitem.todouble");
            }
            if (to.isFloat())
            {
                if (value->getType()->isFloatTy())
                    return value;
                if (value->getType()->isDoubleTy())
                    return builder_->CreateFPTrunc(value, toLLVMType(to), "varitem.tofloat.fp");
                if (value->getType()->isPointerTy())
                {
                    auto *bits = builder_->CreatePtrToInt(value, llvm::Type::getInt64Ty(context_), "varitem.tofloat.ptrbits");
                    auto *narrow = builder_->CreateTrunc(bits, llvm::Type::getInt32Ty(context_), "varitem.tofloat.ptr32");
                    return builder_->CreateBitCast(narrow, toLLVMType(to), "varitem.tofloat.ptr");
                }
                auto *narrow = value->getType()->isIntegerTy(32)
                                   ? value
                                   : builder_->CreateTruncOrBitCast(value, llvm::Type::getInt32Ty(context_), "varitem.tofloat.bits");
                return builder_->CreateBitCast(narrow, toLLVMType(to), "varitem.tofloat");
            }
            if (to.isBool())
            {
                if (value->getType()->isFloatTy())
                    return builder_->CreateFCmpONE(value, llvm::ConstantFP::get(value->getType(), 0.0), "varitem.tobool");
                if (value->getType()->isDoubleTy())
                    return builder_->CreateFCmpONE(value, llvm::ConstantFP::get(value->getType(), 0.0), "varitem.tobool");
                if (auto *aggregatePtr = projectAggregatePointer(value, "varitem.tobool"))
                    return builder_->CreateICmpNE(aggregatePtr, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(aggregatePtr->getType())), "varitem.tobool.agg");
                if (value->getType()->isPointerTy())
                    return builder_->CreateICmpNE(value, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(value->getType())), "varitem.tobool");
                return builder_->CreateICmpNE(value, llvm::ConstantInt::get(value->getType(), 0), "varitem.tobool");
            }
            if (to.isInt() || to.isUInt() || to.isChar())
            {
                if (value->getType()->isFloatTy() || value->getType()->isDoubleTy())
                    return to.isInt() ? builder_->CreateFPToSI(value, toLLVMType(to), "varitem.toint")
                                      : builder_->CreateFPToUI(value, toLLVMType(to), "varitem.toint");
                if (auto *aggregatePtr = projectAggregatePointer(value, "varitem.toint"))
                {
                    auto *asInt = builder_->CreatePtrToInt(aggregatePtr, llvm::Type::getInt64Ty(context_), "varitem.toint.agg");
                    return emitCheckedIntCast(*builder_, context_, asInt, toLLVMType(to), to.isInt(), "varitem.toint.aggcast");
                }
                if (value->getType()->isPointerTy())
                {
                    auto *asInt = builder_->CreatePtrToInt(value, llvm::Type::getInt64Ty(context_), "varitem.toint.ptr");
                    return emitCheckedIntCast(*builder_, context_, asInt, toLLVMType(to), to.isInt(), "varitem.toint.ptrcast");
                }
                return emitCheckedIntCast(*builder_, context_, value, toLLVMType(to), to.isInt(), "varitem.toint");
            }
            if (to.isPointer())
            {
                if (auto *aggregatePtr = projectAggregatePointer(value, "varitem.toptr"))
                    return builder_->CreatePointerCast(aggregatePtr, toLLVMType(to), "varitem.toptr.agg");
                if (value->getType()->isPointerTy())
                    return builder_->CreatePointerCast(value, toLLVMType(to), "varitem.toptr");
                return builder_->CreateIntToPtr(value, toLLVMType(to), "varitem.toptr");
            }
        }

        if (fromPointerLike && (to.isInt() || to.isUInt() || to.isChar()))
        {
            return builder_->CreatePtrToInt(value, toLLVMType(to), isBuiltinTextScalar(from) ? "strtoint" : "ptrtoint");
        }

        if ((from.isInt() || from.isUInt() || from.isChar()) && toPointerLike)
        {
            return builder_->CreateIntToPtr(value, toLLVMType(to), isBuiltinTextScalar(to) ? "inttostr" : "inttoptr");
        }

        if (fromPointerLike && toPointerLike)
        {
            return builder_->CreatePointerCast(value, toLLVMType(to), "ptrcast");
        }

        if ((from.isInt() || from.isUInt() || from.isChar() || from.isBool()) &&
            (to.isInt() || to.isUInt() || to.isChar()) && value->getType()->isIntegerTy())
        {
            const bool sourceSigned = from.kind == core::BuiltinTypeKind::Int || from.kind == core::BuiltinTypeKind::Short || from.kind == core::BuiltinTypeKind::Long || from.kind == core::BuiltinTypeKind::Byte;
            return emitCheckedIntCast(*builder_, context_, value, toLLVMType(to), sourceSigned, "intcast");
        }

        if ((from.isInt() || from.isChar()) && (to.isDouble() || to.isFloat()))
        {
            return builder_->CreateSIToFP(value, toLLVMType(to), "sitofp");
        }

        if (from.isUInt() && (to.isDouble() || to.isFloat()))
        {
            return builder_->CreateUIToFP(value, toLLVMType(to), "uitofp");
        }

        if ((from.isInt() || from.isChar()) && to.isUInt())
        {
            return emitCheckedIntCast(*builder_, context_, value, toLLVMType(to), false, "inttouint");
        }

        if ((from.isUInt() || from.isChar()) && to.isInt())
        {
            return emitCheckedIntCast(*builder_, context_, value, toLLVMType(to), true, "uinttoint");
        }

        if ((from.isInt() || from.isUInt() || from.isChar()) && to.isBool())
        {
            return builder_->CreateICmpNE(value, llvm::ConstantInt::get(value->getType(), 0), "inttobool");
        }

        if (fromPointerLike && to.isBool())
        {
            return builder_->CreateICmpNE(value, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(value->getType())), "ptrtobool");
        }

        if (from.isBool() && (to.isInt() || to.isUInt() || to.isChar()))
        {
            return emitCheckedIntCast(*builder_, context_, value, toLLVMType(to), false, "booltoint");
        }

        if (from.isBool() && (to.isDouble() || to.isFloat()))
        {
            return builder_->CreateUIToFP(value, toLLVMType(to), "booltodouble");
        }

        if (from.isFloat() && to.isDouble())
        {
            return builder_->CreateFPExt(value, toLLVMType(to), "fpext");
        }

        if (from.isDouble() && to.isFloat())
        {
            return builder_->CreateFPTrunc(value, toLLVMType(to), "fptrunc");
        }

        if ((from.isInt() || from.isUInt()) && to.isChar())
        {
            return emitCheckedIntCast(*builder_, context_, value, toLLVMType(to), false, "tochar");
        }

        if ((from.isDouble() || from.isFloat()) && to.isInt())
        {
            return builder_->CreateFPToSI(value, toLLVMType(to), "fptosi");
        }

        if ((from.isDouble() || from.isFloat()) && to.isUInt())
        {
            return builder_->CreateFPToUI(value, toLLVMType(to), "fptoui");
        }

        if ((from.isDouble() || from.isFloat()) && to.isChar())
        {
            return builder_->CreateFPToUI(value, toLLVMType(to), "fptochar");
        }

        return value;
    }

    /**
     * Converts a checked Rail type into the concrete LLVM type used for storage and calls.
     *
     * Keeping the builtin-width mapping centralized here makes width-sensitive additions, such
     * as `short` and `byte`, affect the backend consistently without scattering ad-hoc cases.
     */
    llvm::Type *CodeGenerator::toLLVMType(const core::TypeRef &type)
    {
        if (type.isPointer())
            return llvm::PointerType::get(context_, 0);
        if (type.kind == core::BuiltinTypeKind::Class && type.structRef)
            return llvm::PointerType::get(context_, 0);
        switch (type.kind)
        {
        case core::BuiltinTypeKind::Void:
            return llvm::Type::getVoidTy(context_);
        case core::BuiltinTypeKind::Bool:
            return llvm::Type::getInt1Ty(context_);
        case core::BuiltinTypeKind::Int:
            return llvm::Type::getInt32Ty(context_);
        case core::BuiltinTypeKind::Short:
            return llvm::Type::getInt16Ty(context_);
        case core::BuiltinTypeKind::Long:
            return llvm::Type::getInt64Ty(context_);
        case core::BuiltinTypeKind::UInt:
            return llvm::Type::getInt64Ty(context_);
        case core::BuiltinTypeKind::Double:
            return llvm::Type::getDoubleTy(context_);
        case core::BuiltinTypeKind::Float:
            return llvm::Type::getFloatTy(context_);
        case core::BuiltinTypeKind::Char:
            return llvm::Type::getInt8Ty(context_);
        case core::BuiltinTypeKind::Byte:
            return llvm::Type::getInt8Ty(context_);
        case core::BuiltinTypeKind::String:
            return llvm::PointerType::get(context_, 0);
        case core::BuiltinTypeKind::Class:
        {
            const auto it = classes_.find(type.name);
            if (it == classes_.end())
                core::throwDiagnostic(core::SourceLocation{}, "cannot lower unknown struct to LLVM: " + type.name);
            return it->second.type;
        }
        case core::BuiltinTypeKind::Array:
            return arrayType_;
        case core::BuiltinTypeKind::Map:
            return mapType_;
        case core::BuiltinTypeKind::TypeQuery:
            core::throwDiagnostic(core::SourceLocation{}, "unresolved #type(...) reached LLVM lowering");
        case core::BuiltinTypeKind::Unknown:
            return llvm::Type::getInt64Ty(context_);
        }
        core::throwDiagnostic(core::SourceLocation{}, "cannot lower unknown type to LLVM");
    }

    llvm::AllocaInst *CodeGenerator::createEntryAlloca(llvm::Function *function, llvm::Type *type, const std::string &name)
    {
        llvm::IRBuilder<> entryBuilder(&function->getEntryBlock(), function->getEntryBlock().begin());
        auto *alloca = entryBuilder.CreateAlloca(type, nullptr, name);
        const llvm::DataLayout &dataLayout = module_->getDataLayout();
        const llvm::Align preferredAlign = dataLayout.getPrefTypeAlign(type);
        if (preferredAlign.value() != 0)
            alloca->setAlignment(preferredAlign);
        return alloca;
    }

    llvm::AllocaInst *CodeGenerator::lookupLocal(const std::string &name, const core::SourceLocation &location) const
    {
        for (auto it = localScopes_.rbegin(); it != localScopes_.rend(); ++it)
        {
            if (const auto found = it->find(name); found != it->end())
            {
                return found->second;
            }
        }
        core::throwDiagnostic(location, "unknown variable: " + name);
    }

    core::TypeRef CodeGenerator::lookupLocalType(const std::string &name, const core::SourceLocation &location) const
    {
        for (auto it = localTypeScopes_.rbegin(); it != localTypeScopes_.rend(); ++it)
        {
            if (const auto found = it->find(name); found != it->end())
            {
                return found->second;
            }
        }
        core::throwDiagnostic(location, "unknown variable: " + name);
    }


    core::TypeRef CodeGenerator::resolveObjectClassType(const ast::Expr &expr) const
    {
        const auto concretizeIfNeeded = [&](core::TypeRef type) -> core::TypeRef
        {
            if (type.kind == core::BuiltinTypeKind::Class && !type.name.empty() && !type.genericArguments.empty())
                type.name = concretizeClassTypeName(type);
            return type;
        };

        const auto directType = concretizeIfNeeded(expr.inferredType);
        if (directType.kind == core::BuiltinTypeKind::Class && !directType.name.empty())
            return directType;

        if (const auto *paren = dynamic_cast<const ast::ParenExpr *>(&expr))
            return resolveObjectClassType(*paren->operand);

        if (const auto *variable = dynamic_cast<const ast::VariableExpr *>(&expr))
        {
            for (auto it = localTypeScopes_.rbegin(); it != localTypeScopes_.rend(); ++it)
            {
                if (const auto found = it->find(variable->name); found != it->end())
                {
                    const auto type = concretizeIfNeeded(found->second);
                    if (type.kind == core::BuiltinTypeKind::Class && !type.name.empty())
                        return type;
                }
            }
            if (const auto globalTypeIt = globalTypes_.find(variable->name); globalTypeIt != globalTypes_.end())
            {
                const auto type = concretizeIfNeeded(globalTypeIt->second);
                if (type.kind == core::BuiltinTypeKind::Class && !type.name.empty())
                    return type;
            }
            if (variable->name == "self" || variable->name == "this")
            {
                if (currentClass_ != nullptr)
                {
                    for (const auto &[className, layout] : classes_)
                    {
                        if (&layout == currentClass_)
                            return core::TypeRef{core::BuiltinTypeKind::Class, className};
                    }
                }
            }
            return {};
        }

        if (const auto *member = dynamic_cast<const ast::MemberExpr *>(&expr))
        {
            const auto ownerType = resolveObjectClassType(*member->object);
            if (ownerType.kind != core::BuiltinTypeKind::Class || ownerType.name.empty())
                return {};
            if (const auto *layout = lookupClassLayoutByName(classes_, ownerType.name))
            {
                if (const auto it = layout->fieldTypes.find(member->member); it != layout->fieldTypes.end())
                    return concretizeIfNeeded(it->second);
            }
            return {};
        }

        if (const auto *method = dynamic_cast<const ast::MethodCallExpr *>(&expr))
        {
            if (method->returnsSelf)
                return resolveObjectClassType(*method->object);
            return concretizeIfNeeded(method->inferredType);
        }

        if (const auto *cast = dynamic_cast<const ast::CastExpr *>(&expr))
        {
            const auto type = concretizeIfNeeded(cast->targetType);
            if (type.kind == core::BuiltinTypeKind::Class && !type.name.empty())
                return type;
        }

        return {};
    }

    void CodeGenerator::declareLocal(const std::string &name, llvm::AllocaInst *alloca, const core::TypeRef &type)
    {
        localScopes_.back()[name] = alloca;
        localTypeScopes_.back()[name] = type;
    }

    void CodeGenerator::pushLocalScope()
    {
        localScopes_.emplace_back();
        localTypeScopes_.emplace_back();
    }

    void CodeGenerator::popLocalScope()
    {
        localScopes_.pop_back();
        localTypeScopes_.pop_back();
    }

    void CodeGenerator::pushScalarValueScope()
    {
        scalarValueScopes_.emplace_back();
    }

    void CodeGenerator::popScalarValueScope()
    {
        if (!scalarValueScopes_.empty())
            scalarValueScopes_.pop_back();
    }

    void CodeGenerator::setScalarValueOverride(const std::string &name, llvm::Value *value)
    {
        if (scalarValueScopes_.empty())
            scalarValueScopes_.emplace_back();
        scalarValueScopes_.back()[name] = value;
    }

    llvm::Value *CodeGenerator::lookupScalarValueOverride(const std::string &name) const
    {
        for (auto it = scalarValueScopes_.rbegin(); it != scalarValueScopes_.rend(); ++it)
        {
            if (const auto found = it->find(name); found != it->end())
                return found->second;
        }
        return nullptr;
    }

}
