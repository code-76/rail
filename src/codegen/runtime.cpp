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
 *   Runtime support helpers required by generated Rail programs and emitted artifacts.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * Runtime support guide:
 *   - Builds the minimal runtime-facing helpers required by Rail-generated programs.
 *   - Comments describe ownership and emitted helper intent so runtime coupling stays understandable.
 *   - Keep this layer lean because unnecessary runtime surface area complicates portability.
 */

#include "unit.hpp"
#include "detail.hpp"
#include "rail/codegen/internal/memory_ops.hpp"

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
        [[nodiscard]] llvm::Value *roundUpToAlignment(llvm::IRBuilder<> &builder, llvm::LLVMContext &context, llvm::Value *bytes, std::uint64_t alignment)
        {
            auto *i64Type = llvm::Type::getInt64Ty(context);
            auto *alignMinusOne = llvm::ConstantInt::get(i64Type, alignment - 1);
            auto *mask = llvm::ConstantInt::get(i64Type, ~static_cast<std::uint64_t>(alignment - 1));
            auto *padded = builder.CreateAdd(bytes, alignMinusOne, "align.pad");
            return builder.CreateAnd(padded, mask, "align.bytes");
        }

        [[nodiscard]] llvm::Value *emitMixU64(llvm::IRBuilder<> &builder, llvm::LLVMContext &context, llvm::Value *value, const std::string &prefix)
        {
            auto *i64Type = llvm::Type::getInt64Ty(context);
            auto *c33 = llvm::ConstantInt::get(i64Type, 33);
            auto *m1 = llvm::ConstantInt::get(i64Type, 0xff51afd7ed558ccdULL);
            auto *m2 = llvm::ConstantInt::get(i64Type, 0xc4ceb9fe1a85ec53ULL);
            auto *x1 = builder.CreateXor(value, builder.CreateLShr(value, c33), prefix + ".mix1");
            auto *x2 = builder.CreateMul(x1, m1, prefix + ".mix2");
            auto *x3 = builder.CreateXor(x2, builder.CreateLShr(x2, c33), prefix + ".mix3");
            auto *x4 = builder.CreateMul(x3, m2, prefix + ".mix4");
            return builder.CreateXor(x4, builder.CreateLShr(x4, c33), prefix + ".mix5");
        }

        [[nodiscard]] llvm::Function *getOrCreateRailMapHashBytes(llvm::Module &module, llvm::LLVMContext &context)
        {
            if (auto *existing = module.getFunction("__rail_map_hash_bytes"))
                return existing;

            auto *ptrType = llvm::PointerType::get(context, 0);
            auto *i8Type = llvm::Type::getInt8Ty(context);
            auto *i64Type = llvm::Type::getInt64Ty(context);
            auto *fnType = llvm::FunctionType::get(i64Type, {ptrType, i64Type}, false);
            auto *fn = llvm::Function::Create(fnType, llvm::GlobalValue::InternalLinkage, "__rail_map_hash_bytes", module);

            auto argIt = fn->arg_begin();
            llvm::Value *arg = &*argIt++;
            llvm::Value *sizeArg = &*argIt;
            arg->setName("data");
            sizeArg->setName("size");

            auto *entry = llvm::BasicBlock::Create(context, "entry", fn);
            auto *loop = llvm::BasicBlock::Create(context, "loop", fn);
            auto *body = llvm::BasicBlock::Create(context, "body", fn);
            auto *done = llvm::BasicBlock::Create(context, "done", fn);

            llvm::IRBuilder<> b(entry);
            auto *nullPtr = llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrType));
            auto *zero = llvm::ConstantInt::get(i64Type, 0);
            auto *isNull = b.CreateICmpEQ(arg, nullPtr, "memhash.null");
            auto *isZero = b.CreateICmpEQ(sizeArg, zero, "memhash.zero");
            b.CreateCondBr(b.CreateOr(isNull, isZero), done, loop);

            b.SetInsertPoint(loop);
            auto *ptrPhi = b.CreatePHI(ptrType, 2, "memhash.ptr");
            auto *indexPhi = b.CreatePHI(i64Type, 2, "memhash.idx");
            auto *hashPhi = b.CreatePHI(i64Type, 2, "memhash.hash");
            ptrPhi->addIncoming(arg, entry);
            indexPhi->addIncoming(zero, entry);
            hashPhi->addIncoming(llvm::ConstantInt::get(i64Type, 14695981039346656037ULL), entry);
            auto *typedPtr = b.CreatePointerCast(ptrPhi, llvm::PointerType::get(i8Type, 0), "memhash.i8");
            auto *ch = b.CreateLoad(i8Type, typedPtr, "memhash.ch");
            auto *ch64 = emitCheckedZeroExtendOrTrunc(b, context, ch, i64Type, "memhash.ch64");
            auto *mixed = b.CreateXor(hashPhi, ch64, "memhash.xor");
            auto *nextHash = b.CreateMul(mixed, llvm::ConstantInt::get(i64Type, 1099511628211ULL), "memhash.mul");
            auto *nextIndex = b.CreateAdd(indexPhi, llvm::ConstantInt::get(i64Type, 1), "memhash.next.idx");
            auto *doneNow = b.CreateICmpEQ(nextIndex, sizeArg, "memhash.done");
            b.CreateCondBr(doneNow, done, body);

            b.SetInsertPoint(body);
            auto *nextPtr = b.CreateGEP(i8Type, typedPtr, llvm::ConstantInt::get(i64Type, 1), "memhash.next.ptr");
            auto *nextPtrCast = b.CreatePointerCast(nextPtr, ptrType, "memhash.next.cast");
            b.CreateBr(loop);
            ptrPhi->addIncoming(nextPtrCast, body);
            indexPhi->addIncoming(nextIndex, body);
            hashPhi->addIncoming(nextHash, body);

            b.SetInsertPoint(done);
            auto *out = b.CreatePHI(i64Type, 2, "memhash.out");
            out->addIncoming(zero, entry);
            out->addIncoming(nextHash, loop);
            b.CreateRet(out);
            return fn;
        }

        [[nodiscard]] llvm::Function *getOrCreateRailMapHashString(llvm::Module &module, llvm::LLVMContext &context)
        {
            if (auto *existing = module.getFunction("__rail_map_hash_string"))
                return existing;

            auto *ptrType = llvm::PointerType::get(context, 0);
            auto *i8Type = llvm::Type::getInt8Ty(context);
            auto *i64Type = llvm::Type::getInt64Ty(context);
            auto *fnType = llvm::FunctionType::get(i64Type, {ptrType}, false);
            auto *fn = llvm::Function::Create(fnType, llvm::GlobalValue::InternalLinkage, "__rail_map_hash_string", module);

            auto argIt = fn->arg_begin();
            llvm::Value *arg = &*argIt;
            arg->setName("text");

            auto *entry = llvm::BasicBlock::Create(context, "entry", fn);
            auto *loop = llvm::BasicBlock::Create(context, "loop", fn);
            auto *body = llvm::BasicBlock::Create(context, "body", fn);
            auto *done = llvm::BasicBlock::Create(context, "done", fn);

            llvm::IRBuilder<> b(entry);
            auto *nullPtr = llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrType));
            auto *isNull = b.CreateICmpEQ(arg, nullPtr, "strhash.null");
            b.CreateCondBr(isNull, done, loop);

            b.SetInsertPoint(loop);
            auto *ptrPhi = b.CreatePHI(ptrType, 2, "strhash.ptr");
            auto *hashPhi = b.CreatePHI(i64Type, 2, "strhash.hash");
            ptrPhi->addIncoming(arg, entry);
            hashPhi->addIncoming(llvm::ConstantInt::get(i64Type, 14695981039346656037ULL), entry);
            auto *typedPtr = b.CreatePointerCast(ptrPhi, llvm::PointerType::get(i8Type, 0), "strhash.i8");
            auto *ch = b.CreateLoad(i8Type, typedPtr, "strhash.ch");
            auto *isZero = b.CreateICmpEQ(ch, llvm::ConstantInt::get(i8Type, 0), "strhash.done");
            b.CreateCondBr(isZero, done, body);

            b.SetInsertPoint(body);
            auto *ch64 = emitCheckedZeroExtendOrTrunc(b, context, ch, i64Type, "strhash.ch64");
            auto *mixed = b.CreateXor(hashPhi, ch64, "strhash.xor");
            auto *nextHash = b.CreateMul(mixed, llvm::ConstantInt::get(i64Type, 1099511628211ULL), "strhash.mul");
            auto *nextPtr = b.CreateGEP(i8Type, typedPtr, llvm::ConstantInt::get(i64Type, 1), "strhash.next.ptr");
            auto *nextPtrCast = b.CreatePointerCast(nextPtr, ptrType, "strhash.next.cast");
            b.CreateBr(loop);
            ptrPhi->addIncoming(nextPtrCast, body);
            hashPhi->addIncoming(nextHash, body);

            b.SetInsertPoint(done);
            auto *out = b.CreatePHI(i64Type, 2, "strhash.out");
            out->addIncoming(llvm::ConstantInt::get(i64Type, 0), entry);
            out->addIncoming(hashPhi, loop);
            b.CreateRet(out);
            return fn;
        }
    }

    llvm::Value *CodeGenerator::emitConditionBool(llvm::Value *condition, const std::string &name)
    {
        if (condition->getType()->isIntegerTy(1))
            return condition;

        if (auto *ci = llvm::dyn_cast<llvm::ConstantInt>(condition))
        {
            if (condition->getType()->isIntegerTy())
                return llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), !ci->isZero());
        }

        if (auto *cpn = llvm::dyn_cast<llvm::ConstantPointerNull>(condition))
        {
            (void)cpn;
            return llvm::ConstantInt::getFalse(context_);
        }

        if (condition->getType()->isIntegerTy())
        {
            return builder_->CreateICmpNE(
                condition,
                llvm::ConstantInt::get(condition->getType(), 0),
                name);
        }

        if (condition->getType()->isPointerTy())
        {
            return builder_->CreateICmpNE(
                condition,
                llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(condition->getType())),
                name);
        }

        return condition;
    }

    void CodeGenerator::emitArrayTailMoveIfNeeded(llvm::Value *typedData,
                                                  llvm::Type *elementLLVMType,
                                                  llvm::Value *srcIndex,
                                                  llvm::Value *dstIndex,
                                                  llvm::Value *count,
                                                  const std::string &prefix)
    {
        if (auto *constCount = llvm::dyn_cast<llvm::ConstantInt>(count))
        {
            if (constCount->isZero())
                return;
        }

        const auto elementSize =
            static_cast<std::uint64_t>(module_->getDataLayout().getTypeAllocSize(elementLLVMType));
        auto *elementSizeValue =
            llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), elementSize);

        auto emitMove = [&]()
        {
            auto *src = builder_->CreateInBoundsGEP(elementLLVMType, typedData, srcIndex, prefix + ".src");
            auto *dst = builder_->CreateInBoundsGEP(elementLLVMType, typedData, dstIndex, prefix + ".railt");
            auto *bytes = builder_->CreateMul(count, elementSizeValue, prefix + ".bytes");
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
                                       prefix + ".move");
        };

        if (llvm::isa<llvm::ConstantInt>(count))
        {
            emitMove();
            return;
        }

        auto *shouldMove = builder_->CreateICmpUGT(
            count,
            llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0),
            prefix + ".need");

        auto *moveBlock = llvm::BasicBlock::Create(context_, prefix + ".move", currentFunction_);
        auto *doneBlock = llvm::BasicBlock::Create(context_, prefix + ".done", currentFunction_);

        builder_->CreateCondBr(shouldMove, moveBlock, doneBlock);

        builder_->SetInsertPoint(moveBlock);
        emitMove();
        builder_->CreateBr(doneBlock);

        builder_->SetInsertPoint(doneBlock);
    }

    llvm::Value *CodeGenerator::ensureMutableArrayStorage(llvm::Value *arrayAddress,
                                                          const core::TypeRef &arrayType,
                                                          llvm::Value *minCapacity)
    {
        auto *entryBlock = builder_->GetInsertBlock();
        auto *currentData = emitArrayDataPointer(arrayAddress, arrayType);
        auto *currentSize = emitArraySizeValue(arrayAddress);
        auto *currentCapacity = emitArrayCapacityValue(arrayAddress);
        auto *currentOwned = emitArrayOwnedValue(arrayAddress);

        auto *hasEnough = builder_->CreateICmpUGE(currentCapacity, minCapacity);
        auto *ownedEnough = builder_->CreateAnd(currentOwned, hasEnough, "array.ensure.owned.enough");

        auto *growBlock = llvm::BasicBlock::Create(context_, "array.ensure.grow", currentFunction_);
        auto *copyBlock = llvm::BasicBlock::Create(context_, "array.ensure.copy", currentFunction_);
        auto *ownedCopyBlock = llvm::BasicBlock::Create(context_, "array.ensure.copy.owned", currentFunction_);
        auto *borrowedCopyBlock = llvm::BasicBlock::Create(context_, "array.ensure.copy.borrowed", currentFunction_);
        auto *postCopyBlock = llvm::BasicBlock::Create(context_, "array.ensure.postcopy", currentFunction_);
        auto *freeOldBlock = llvm::BasicBlock::Create(context_, "array.ensure.freeold", currentFunction_);
        auto *commitBlock = llvm::BasicBlock::Create(context_, "array.ensure.commit", currentFunction_);
        auto *doneBlock = llvm::BasicBlock::Create(context_, "array.ensure.done", currentFunction_);

        builder_->CreateCondBr(ownedEnough, doneBlock, growBlock);

        builder_->SetInsertPoint(growBlock);
        auto *doubleCapacity = builder_->CreateMul(
            currentCapacity,
            llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 2),
            "array.ensure.cap.double");
        auto *grownCapacity = builder_->CreateSelect(
            builder_->CreateICmpEQ(doubleCapacity, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0)),
            llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1),
            doubleCapacity,
            "array.ensure.cap.grown");
        auto *newCapacity = builder_->CreateSelect(
            builder_->CreateICmpUGE(grownCapacity, minCapacity),
            grownCapacity,
            minCapacity,
            "array.ensure.cap.new");

        auto elementType = makeArrayElementType(arrayType);
        auto *elementLLVMType = toLLVMType(elementType);
        const auto elementSize = static_cast<std::uint64_t>(module_->getDataLayout().getTypeAllocSize(elementLLVMType));
        auto *bytes = builder_->CreateMul(
            newCapacity,
            llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), elementSize),
            "array.ensure.bytes");
        auto *newData = emitAlignedAlloc(bytes, "array.aligned");

        auto *shouldCopy = builder_->CreateICmpUGT(
            currentSize,
            llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0),
            "array.ensure.copy.active");
        builder_->CreateCondBr(shouldCopy, copyBlock, postCopyBlock);

        builder_->SetInsertPoint(copyBlock);
        auto *copyBytes = builder_->CreateMul(
            currentSize,
            llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), elementSize),
            "array.ensure.copy.bytes");
        builder_->CreateCondBr(currentOwned, ownedCopyBlock, borrowedCopyBlock);

        builder_->SetInsertPoint(ownedCopyBlock);
        auto ownedDstFacts = internal::makeAlignedAllocationFacts(64);
        auto ownedSrcFacts = ownedDstFacts;
        internal::emitByteTransfer(*builder_,
                                   *module_,
                                   context_,
                                   newData,
                                   ownedDstFacts,
                                   currentData,
                                   ownedSrcFacts,
                                   copyBytes,
                                   internal::ByteTransferSemantics::NoOverlap,
                                   "array.ensure.copy.owned");
        builder_->CreateBr(postCopyBlock);

        builder_->SetInsertPoint(borrowedCopyBlock);
        auto borrowedSrcFacts = internal::derivePointerFactsFromValue(module_->getDataLayout(), currentData, elementLLVMType);
        if (!borrowedSrcFacts.align)
            borrowedSrcFacts.align = internal::abiAlignmentForType(module_->getDataLayout(), elementLLVMType);
        internal::emitByteTransfer(*builder_,
                                   *module_,
                                   context_,
                                   newData,
                                   ownedDstFacts,
                                   currentData,
                                   borrowedSrcFacts,
                                   copyBytes,
                                   internal::ByteTransferSemantics::NoOverlap,
                                   "array.ensure.copy.borrowed");
        builder_->CreateBr(postCopyBlock);

        builder_->SetInsertPoint(postCopyBlock);
        auto *hasOwnedData = builder_->CreateAnd(
            currentOwned,
            builder_->CreateICmpNE(currentData,
                                   llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(currentData->getType())),
                                   "array.ensure.has.data"),
            "array.ensure.should.free");
        builder_->CreateCondBr(hasOwnedData, freeOldBlock, commitBlock);

        builder_->SetInsertPoint(freeOldBlock);
        builder_->CreateCall(getOrCreateFree(), {currentData});
        builder_->CreateBr(commitBlock);

        builder_->SetInsertPoint(commitBlock);
        storeArrayDataValue(arrayAddress, newData);
        storeArrayCapacityValue(arrayAddress, newCapacity);
        storeArrayOwnedValue(arrayAddress, llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 1));
        builder_->CreateBr(doneBlock);

        builder_->SetInsertPoint(doneBlock);
        auto *result = builder_->CreatePHI(llvm::PointerType::get(context_, 0), 2, "array.ensure.result");
        result->addIncoming(currentData, entryBlock);
        result->addIncoming(newData, commitBlock);
        auto resultFacts = internal::makeAlignedAllocationFacts(64);
        resultFacts.nonNull = true;
        internal::emitPointerAlignmentAssume(*builder_, *module_, context_, result, resultFacts);
        internal::emitPointerNonNullAssume(*builder_, *module_, context_, result, resultFacts);
        return result;
    }

    llvm::Value *CodeGenerator::emitAlignedAlloc(llvm::Value *bytes, const std::string &name)
    {
        auto *ptrType = llvm::PointerType::get(context_, 0);
        auto *alignedBytes = roundUpToAlignment(*builder_, context_, bytes, 64);

        // Keep the allocation path in SSA form: aligned_alloc returns the final
        // pointer directly, avoiding the temporary stack slot required by
        // posix_memalign's out-parameter ABI.
        auto *ptr = builder_->CreateCall(
            getOrCreateAlignedAlloc(),
            {llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 64), alignedBytes},
            name + ".ptr");
        auto *ok = builder_->CreateICmpNE(
            ptr,
            llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrType)),
            name + ".ok");
        (void)emitTrapIf(*builder_, *module_, context_, currentFunction_, ok);
        internal::PointerFacts allocationFacts = internal::makeAlignedAllocationFacts(64);
        allocationFacts.nonNull = true;
        internal::emitPointerAlignmentAssume(*builder_, *module_, context_, ptr, allocationFacts);
        internal::emitPointerNonNullAssume(*builder_, *module_, context_, ptr, allocationFacts);
        return ptr;
    }

llvm::Function *CodeGenerator::getOrCreateAlignedAlloc()
    {
        if (alignedAllocFunction_ != nullptr)
            return alignedAllocFunction_;
        auto *type = llvm::FunctionType::get(
            llvm::PointerType::get(context_, 0),
            {llvm::Type::getInt64Ty(context_), llvm::Type::getInt64Ty(context_)},
            false);
        alignedAllocFunction_ = llvm::cast<llvm::Function>(module_->getOrInsertFunction("aligned_alloc", type).getCallee());
        alignedAllocFunction_->addRetAttr(llvm::Attribute::NoAlias);
        alignedAllocFunction_->addRetAttr(llvm::Attribute::getWithAlignment(context_, llvm::Align(64)));
        alignedAllocFunction_->addFnAttr(llvm::Attribute::NoUnwind);
        alignedAllocFunction_->addFnAttr("alloc-family", "malloc");
        return alignedAllocFunction_;
    }

    llvm::Function *CodeGenerator::getOrCreateMalloc()
    {
        if (mallocFunction_ != nullptr)
            return mallocFunction_;
        auto *type = llvm::FunctionType::get(llvm::PointerType::get(context_, 0), {llvm::Type::getInt64Ty(context_)}, false);
        mallocFunction_ = llvm::cast<llvm::Function>(module_->getOrInsertFunction("malloc", type).getCallee());
        mallocFunction_->addRetAttr(llvm::Attribute::NoAlias);
        mallocFunction_->addFnAttr(llvm::Attribute::NoUnwind);
        mallocFunction_->addFnAttr("alloc-family", "malloc");
        return mallocFunction_;
    }

    llvm::Function *CodeGenerator::getOrCreateFree()
    {
        if (freeFunction_ != nullptr)
            return freeFunction_;
        auto *type = llvm::FunctionType::get(llvm::Type::getVoidTy(context_), {llvm::PointerType::get(context_, 0)}, false);
        freeFunction_ = llvm::cast<llvm::Function>(module_->getOrInsertFunction("free", type).getCallee());
        freeFunction_->addFnAttr(llvm::Attribute::NoUnwind);
        freeFunction_->addFnAttr("alloc-family", "malloc");
        return freeFunction_;
    }

llvm::StructType *CodeGenerator::getOrCreateMapBucketType(const core::TypeRef &keyType, const core::TypeRef &valueType)
    {
        const auto key = core::toString(keyType) + "->" + core::toString(valueType);
        if (const auto it = mapBucketTypes_.find(key); it != mapBucketTypes_.end())
            return it->second;
        auto *bucket = llvm::StructType::create(context_, "rail.map.bucket." + std::to_string(mapBucketTypes_.size()));
        bucket->setBody({llvm::Type::getInt64Ty(context_), llvm::Type::getInt8Ty(context_), llvm::Type::getInt64Ty(context_), toLLVMType(keyType), toLLVMType(valueType)});
        mapBucketTypes_[key] = bucket;
        return bucket;
    }

    llvm::Value *CodeGenerator::emitMapHash(llvm::Value *keyValue, const core::TypeRef &keyType, llvm::Value *keyTag)
    {
        auto asU64 = [&](llvm::Value *value, const core::TypeRef &type, const std::string &prefix) -> llvm::Value *
        {
            if (type.kind == core::BuiltinTypeKind::Unknown)
            {
                if (value->getType()->isIntegerTy(64))
                    return value;
                if (value->getType()->isIntegerTy())
                    return emitCheckedIntCast(*builder_, context_, value, llvm::Type::getInt64Ty(context_), false, prefix + ".u64");
                if (value->getType()->isPointerTy())
                    return builder_->CreatePtrToInt(value, llvm::Type::getInt64Ty(context_), prefix + ".u64");
                if (value->getType()->isDoubleTy())
                    return builder_->CreateBitCast(value, llvm::Type::getInt64Ty(context_), prefix + ".u64");
                if (value->getType()->isFloatTy())
                {
                    auto *bits32 = builder_->CreateBitCast(value, llvm::Type::getInt32Ty(context_), prefix + ".f32");
                    return emitCheckedZeroExtendOrTrunc(*builder_, context_, bits32, llvm::Type::getInt64Ty(context_), prefix + ".u64");
                }
            }
            if (isPointerLikeValueType(type))
                return builder_->CreatePtrToInt(value, llvm::Type::getInt64Ty(context_), prefix + ".ptr");
            if (type.isDouble())
                return builder_->CreateBitCast(value, llvm::Type::getInt64Ty(context_), prefix + ".dbl");
            if (type.isFloat())
            {
                auto *bits32 = builder_->CreateBitCast(value, llvm::Type::getInt32Ty(context_), prefix + ".flt");
                return emitCheckedZeroExtendOrTrunc(*builder_, context_, bits32, llvm::Type::getInt64Ty(context_), prefix + ".flt64");
            }
            if (value->getType()->isIntegerTy(64))
                return value;
            if (value->getType()->isIntegerTy())
                return emitCheckedIntCast(*builder_, context_, value, llvm::Type::getInt64Ty(context_), type.isInt(), prefix + ".int");
            if (value->getType()->isPointerTy())
                return builder_->CreatePtrToInt(value, llvm::Type::getInt64Ty(context_), prefix + ".ptr");
            auto *tmp = createEntryAlloca(currentFunction_, value->getType(), prefix + ".tmp");
            builder_->CreateStore(value, tmp);
            auto *bytes = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), static_cast<std::uint64_t>(module_->getDataLayout().getTypeAllocSize(value->getType())));
            auto *raw = builder_->CreatePointerCast(tmp, llvm::PointerType::get(context_, 0), prefix + ".bytes");
            return builder_->CreateCall(getOrCreateRailMapHashBytes(*module_, context_), {raw, bytes}, prefix + ".memhash");
        };

        if (isBuiltinTextScalar(keyType))
        {
            llvm::Value *stringValue = keyValue;
            if (!stringValue->getType()->isPointerTy())
                stringValue = builder_->CreateIntToPtr(stringValue, llvm::PointerType::get(llvm::Type::getInt8Ty(context_), 0), "map.hash.str.ptr");
            return builder_->CreateCall(getOrCreateRailMapHashString(*module_, context_), {stringValue}, "map.hash.str");
        }

        if (keyType.kind == core::BuiltinTypeKind::Class)
        {
            if (const auto layoutIt = classes_.find(keyType.name); layoutIt != classes_.end() && isTextLikeClassLayout(layoutIt->second))
            {
                const auto &layout = layoutIt->second;
                const auto dataField = detectTextDataField(layout);
                if (!dataField.empty() && layout.fieldIndices.contains(dataField) && layout.fieldTypes.contains(dataField))
                {
                    auto *tmp = createEntryAlloca(currentFunction_, toLLVMType(keyType), "map.hash.agg.tmp");
                    builder_->CreateStore(keyValue, tmp);
                    const auto dataIndex = static_cast<unsigned>(layout.fieldIndices.at(dataField));
                    const auto dataType = layout.fieldTypes.at(dataField);
                    auto *dataPtr = builder_->CreateStructGEP(layout.type, tmp, dataIndex, dataField + ".hash.ptr");
                    auto *data = builder_->CreateLoad(toLLVMType(dataType), dataPtr, dataField + ".hash.load");
                    llvm::Value *stringValue = data;
                    if (!stringValue->getType()->isPointerTy())
                        stringValue = builder_->CreateIntToPtr(stringValue, llvm::PointerType::get(llvm::Type::getInt8Ty(context_), 0), "map.hash.agg.str.ptr");
                    return builder_->CreateCall(getOrCreateRailMapHashString(*module_, context_), {stringValue}, "map.hash.agg.str");
                }
            }
        }

        auto *payload = asU64(keyValue, keyType, "map.hash.payload");
        if (keyType.kind == core::BuiltinTypeKind::Unknown)
        {
            auto *tag = keyTag != nullptr ? keyTag : llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0);
            auto *tagMix = emitMixU64(*builder_, context_, tag, "map.hash.tag");
            payload = builder_->CreateXor(payload, tagMix, "map.hash.combine");
        }
        return emitMixU64(*builder_, context_, payload, "map.hash");
    }

    llvm::Value *CodeGenerator::emitMapKeyEquals(llvm::Value *lhs, llvm::Value *rhs, const core::TypeRef &keyType, llvm::Value *lhsTag, llvm::Value *rhsTag)
    {
        if (keyType.kind == core::BuiltinTypeKind::Unknown)
        {
            auto *lhsTagValue = lhsTag != nullptr ? lhsTag : llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0);
            auto *rhsTagValue = rhsTag != nullptr ? rhsTag : llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0);
            auto *tagsEqual = builder_->CreateICmpEQ(lhsTagValue, rhsTagValue, "map.keyeq.tag");
            auto *lhsPayload = castValue(lhs, keyType, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
            auto *rhsPayload = castValue(rhs, keyType, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
            auto *payloadEqual = builder_->CreateICmpEQ(lhsPayload, rhsPayload, "map.keyeq.payload");
            return builder_->CreateAnd(tagsEqual, payloadEqual, "map.keyeq.any");
        }
        if (isBuiltinTextScalar(keyType))
        {
            usedExternCSymbols_.insert("strcmp");
            llvm::Value *lhsStr = lhs->getType()->isPointerTy() ? lhs : builder_->CreateIntToPtr(lhs, llvm::PointerType::get(llvm::Type::getInt8Ty(context_), 0), "map.keyeq.lhs.str");
            llvm::Value *rhsStr = rhs->getType()->isPointerTy() ? rhs : builder_->CreateIntToPtr(rhs, llvm::PointerType::get(llvm::Type::getInt8Ty(context_), 0), "map.keyeq.rhs.str");
            auto *cmp = builder_->CreateCall(getOrCreateStrcmp(), {lhsStr, rhsStr}, "map.keyeq.strcmp");
            return builder_->CreateICmpEQ(cmp, llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0), "map.keyeq.str");
        }
        if (keyType.kind == core::BuiltinTypeKind::Class)
        {
            if (const auto layoutIt = classes_.find(keyType.name); layoutIt != classes_.end() && isTextLikeClassLayout(layoutIt->second))
            {
                const auto &layout = layoutIt->second;
                const auto dataField = detectTextDataField(layout);
                if (!dataField.empty() && layout.fieldIndices.contains(dataField) && layout.fieldTypes.contains(dataField))
                {
                    usedExternCSymbols_.insert("strcmp");
                    auto *lhsTmp = createEntryAlloca(currentFunction_, toLLVMType(keyType), "map.keyeq.agg.lhs.tmp");
                    auto *rhsTmp = createEntryAlloca(currentFunction_, toLLVMType(keyType), "map.keyeq.agg.rhs.tmp");
                    builder_->CreateStore(lhs, lhsTmp);
                    builder_->CreateStore(rhs, rhsTmp);
                    const auto dataIndex = static_cast<unsigned>(layout.fieldIndices.at(dataField));
                    const auto dataType = layout.fieldTypes.at(dataField);
                    auto *lhsDataPtr = builder_->CreateStructGEP(layout.type, lhsTmp, dataIndex, dataField + ".lhs.ptr");
                    auto *rhsDataPtr = builder_->CreateStructGEP(layout.type, rhsTmp, dataIndex, dataField + ".rhs.ptr");
                    auto *lhsData = builder_->CreateLoad(toLLVMType(dataType), lhsDataPtr, dataField + ".lhs.load");
                    auto *rhsData = builder_->CreateLoad(toLLVMType(dataType), rhsDataPtr, dataField + ".rhs.load");
                    llvm::Value *lhsStr = lhsData->getType()->isPointerTy() ? lhsData : builder_->CreateIntToPtr(lhsData, llvm::PointerType::get(llvm::Type::getInt8Ty(context_), 0), "map.keyeq.agg.lhs.str");
                    llvm::Value *rhsStr = rhsData->getType()->isPointerTy() ? rhsData : builder_->CreateIntToPtr(rhsData, llvm::PointerType::get(llvm::Type::getInt8Ty(context_), 0), "map.keyeq.agg.rhs.str");
                    auto *cmp = builder_->CreateCall(getOrCreateStrcmp(), {lhsStr, rhsStr}, "map.keyeq.agg.strcmp");
                    return builder_->CreateICmpEQ(cmp, llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0), "map.keyeq.agg.str");
                }
            }
        }
        if (keyType.isFloating())
            return builder_->CreateFCmpUEQ(lhs, rhs, keyType.isFloat() ? "map.keyeq.float" : "map.keyeq.double");
        if (lhs->getType()->isPointerTy() || rhs->getType()->isPointerTy())
        {
            auto *lhsInt = lhs->getType()->isPointerTy() ? builder_->CreatePtrToInt(lhs, llvm::Type::getInt64Ty(context_), "map.keyeq.lhs.ptr") : castValue(lhs, keyType, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
            auto *rhsInt = rhs->getType()->isPointerTy() ? builder_->CreatePtrToInt(rhs, llvm::Type::getInt64Ty(context_), "map.keyeq.rhs.ptr") : castValue(rhs, keyType, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
            return builder_->CreateICmpEQ(lhsInt, rhsInt, "map.keyeq.ptr");
        }
        if (lhs->getType()->isIntegerTy() && rhs->getType()->isIntegerTy())
        {
            auto *lhsCmp = castValue(lhs, keyType, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
            auto *rhsCmp = castValue(rhs, keyType, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
            return builder_->CreateICmpEQ(lhsCmp, rhsCmp, "map.keyeq.int");
        }
        usedExternCSymbols_.insert("memcmp");
        auto *lhsTmp = createEntryAlloca(currentFunction_, lhs->getType(), "map.keyeq.lhs.mem");
        auto *rhsTmp = createEntryAlloca(currentFunction_, rhs->getType(), "map.keyeq.rhs.mem");
        builder_->CreateStore(lhs, lhsTmp);
        builder_->CreateStore(rhs, rhsTmp);
        auto *bytes = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), static_cast<std::uint64_t>(module_->getDataLayout().getTypeAllocSize(lhs->getType())));
        auto *cmp = builder_->CreateCall(getOrCreateMemcmp(), {builder_->CreatePointerCast(lhsTmp, llvm::PointerType::get(context_, 0)), builder_->CreatePointerCast(rhsTmp, llvm::PointerType::get(context_, 0)), bytes}, "map.keyeq.memcmp");
        return builder_->CreateICmpEQ(cmp, llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0), "map.keyeq.mem");
    }

    llvm::Value *CodeGenerator::ensureMutableMapStorage(llvm::Value *mapAddress, const core::TypeRef &mapType, llvm::Value *minCapacity)
    {
        auto keyType = mapType.mapKeyType();
        auto valueType = mapType.mapValueType();
        auto *bucketType = getOrCreateMapBucketType(keyType, valueType);
        auto *bucketPtrType = llvm::PointerType::get(bucketType, 0);
        auto *currentBuckets = emitMapBucketsPointer(mapAddress);
        auto *currentSize = emitMapSizeValue(mapAddress);
        auto *currentCapacity = emitMapCapacityValue(mapAddress);
        auto *currentUsed = emitMapUsedValue(mapAddress);
        auto *currentOwned = emitMapOwnedValue(mapAddress);
        auto *i64Type = llvm::Type::getInt64Ty(context_);
        auto *i8Type = llvm::Type::getInt8Ty(context_);
        auto *zero = llvm::ConstantInt::get(i64Type, 0);
        auto *one = llvm::ConstantInt::get(i64Type, 1);
        auto *sixteen = llvm::ConstantInt::get(i64Type, 16);

        auto *needSizeGrow = builder_->CreateICmpULT(currentCapacity, minCapacity, "map.ensure.need.size");
        auto *loadNumerator = builder_->CreateMul(currentUsed, llvm::ConstantInt::get(i64Type, 10), "map.ensure.load.num");
        auto *loadDenominator = builder_->CreateMul(currentCapacity, llvm::ConstantInt::get(i64Type, 7), "map.ensure.load.den");
        auto *needLoadGrow = builder_->CreateOr(builder_->CreateICmpEQ(currentCapacity, zero), builder_->CreateICmpUGE(loadNumerator, loadDenominator), "map.ensure.need.load");
        auto *needGrow = builder_->CreateOr(builder_->CreateNot(currentOwned), builder_->CreateOr(needSizeGrow, needLoadGrow), "map.ensure.need");

        auto *growBlock = llvm::BasicBlock::Create(context_, "map.ensure.grow", currentFunction_);
        auto *doneBlock = llvm::BasicBlock::Create(context_, "map.ensure.done", currentFunction_);
        builder_->CreateCondBr(needGrow, growBlock, doneBlock);

        builder_->SetInsertPoint(growBlock);
        auto *doubled = builder_->CreateMul(currentCapacity, llvm::ConstantInt::get(i64Type, 2), "map.ensure.double");
        auto *baseCapacity = builder_->CreateSelect(builder_->CreateICmpULT(doubled, sixteen), sixteen, doubled, "map.ensure.base");
        auto *requestedFloor = builder_->CreateMul(minCapacity, llvm::ConstantInt::get(i64Type, 2), "map.ensure.reqfloor");
        auto *newCapacity = builder_->CreateSelect(builder_->CreateICmpUGE(baseCapacity, requestedFloor), baseCapacity, requestedFloor, "map.ensure.cap");

        const auto bucketSize = static_cast<std::uint64_t>(module_->getDataLayout().getTypeAllocSize(bucketType));
        auto *bucketSizeValue = llvm::ConstantInt::get(i64Type, bucketSize);
        auto *bytes = builder_->CreateMul(newCapacity, bucketSizeValue, "map.ensure.bytes");
        auto *newBuckets = emitAlignedAlloc(bytes, "map.buckets");
        builder_->CreateMemSet(newBuckets, llvm::ConstantInt::get(i8Type, 0), bytes, llvm::MaybeAlign(8));
        auto *newTypedBuckets = builder_->CreatePointerCast(newBuckets, bucketPtrType, "map.ensure.newtyped");

        auto *rehashCond = llvm::BasicBlock::Create(context_, "map.ensure.rehash.cond", currentFunction_);
        auto *rehashBody = llvm::BasicBlock::Create(context_, "map.ensure.rehash.body", currentFunction_);
        auto *rehashInsertCond = llvm::BasicBlock::Create(context_, "map.ensure.reinsert.cond", currentFunction_);
        auto *rehashInsertBody = llvm::BasicBlock::Create(context_, "map.ensure.reinsert.body", currentFunction_);
        auto *rehashNext = llvm::BasicBlock::Create(context_, "map.ensure.rehash.next", currentFunction_);
        auto *freeCheck = llvm::BasicBlock::Create(context_, "map.ensure.free.check", currentFunction_);
        auto *freeDo = llvm::BasicBlock::Create(context_, "map.ensure.free.do", currentFunction_);
        auto *freeDone = llvm::BasicBlock::Create(context_, "map.ensure.free.done", currentFunction_);

        auto *oldBucketsValid = builder_->CreateAnd(
            builder_->CreateICmpUGT(currentCapacity, zero),
            builder_->CreateICmpNE(currentBuckets, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(currentBuckets->getType())), "map.ensure.has.buckets"),
            "map.ensure.rehash");
        auto *oldIndex = createEntryAlloca(currentFunction_, i64Type, "map.rehash.idx");
        auto *insertIndex = createEntryAlloca(currentFunction_, i64Type, "map.reinsert.idx");
        builder_->CreateStore(zero, oldIndex);
        builder_->CreateCondBr(oldBucketsValid, rehashCond, freeCheck);

        builder_->SetInsertPoint(rehashCond);
        auto *idx = builder_->CreateLoad(i64Type, oldIndex, "map.rehash.idx.cur");
        auto *more = builder_->CreateICmpULT(idx, currentCapacity, "map.rehash.more");
        builder_->CreateCondBr(more, rehashBody, freeCheck);

        builder_->SetInsertPoint(rehashBody);
        auto *oldTypedBuckets = builder_->CreatePointerCast(currentBuckets, bucketPtrType, "map.rehash.oldtyped");
        auto *oldBucketPtr = builder_->CreateGEP(bucketType, oldTypedBuckets, idx, "map.rehash.bucket");
        auto *oldStatePtr = builder_->CreateStructGEP(bucketType, oldBucketPtr, 1, "map.rehash.state.ptr");
        auto *oldState = builder_->CreateLoad(i8Type, oldStatePtr, "map.rehash.state");
        auto *isFull = builder_->CreateICmpEQ(oldState, llvm::ConstantInt::get(i8Type, 1), "map.rehash.full");
        builder_->CreateCondBr(isFull, rehashInsertCond, rehashNext);

        builder_->SetInsertPoint(rehashInsertCond);
        auto *oldHash = builder_->CreateLoad(i64Type, builder_->CreateStructGEP(bucketType, oldBucketPtr, 0), "map.rehash.hash");
        auto *oldTag = builder_->CreateLoad(i64Type, builder_->CreateStructGEP(bucketType, oldBucketPtr, 2), "map.rehash.tag");
        auto *oldKey = builder_->CreateLoad(toLLVMType(keyType), builder_->CreateStructGEP(bucketType, oldBucketPtr, 3), "map.rehash.key");
        auto *oldValue = builder_->CreateLoad(toLLVMType(valueType), builder_->CreateStructGEP(bucketType, oldBucketPtr, 4), "map.rehash.value");
        auto *startIndex = builder_->CreateURem(oldHash, newCapacity, "map.reinsert.start");
        builder_->CreateStore(startIndex, insertIndex);
        builder_->CreateBr(rehashInsertBody);

        builder_->SetInsertPoint(rehashInsertBody);
        auto *newIdx = builder_->CreateLoad(i64Type, insertIndex, "map.reinsert.idx.cur");
        auto *newBucketPtr = builder_->CreateGEP(bucketType, newTypedBuckets, newIdx, "map.reinsert.bucket");
        auto *newStatePtr = builder_->CreateStructGEP(bucketType, newBucketPtr, 1, "map.reinsert.state.ptr");
        auto *newState = builder_->CreateLoad(i8Type, newStatePtr, "map.reinsert.state");
        auto *newIsEmpty = builder_->CreateICmpEQ(newState, llvm::ConstantInt::get(i8Type, 0), "map.reinsert.empty");
        auto *reinsertWrite = llvm::BasicBlock::Create(context_, "map.ensure.reinsert.write", currentFunction_);
        auto *reinsertAdvance = llvm::BasicBlock::Create(context_, "map.ensure.reinsert.advance", currentFunction_);
        builder_->CreateCondBr(newIsEmpty, reinsertWrite, reinsertAdvance);

        builder_->SetInsertPoint(reinsertWrite);
        builder_->CreateStore(oldHash, builder_->CreateStructGEP(bucketType, newBucketPtr, 0));
        builder_->CreateStore(llvm::ConstantInt::get(i8Type, 1), newStatePtr);
        builder_->CreateStore(oldTag, builder_->CreateStructGEP(bucketType, newBucketPtr, 2));
        builder_->CreateStore(oldKey, builder_->CreateStructGEP(bucketType, newBucketPtr, 3));
        builder_->CreateStore(oldValue, builder_->CreateStructGEP(bucketType, newBucketPtr, 4));
        builder_->CreateBr(rehashNext);

        builder_->SetInsertPoint(reinsertAdvance);
        auto *nextReinsert = builder_->CreateURem(builder_->CreateAdd(newIdx, one), newCapacity, "map.reinsert.next");
        builder_->CreateStore(nextReinsert, insertIndex);
        builder_->CreateBr(rehashInsertBody);

        builder_->SetInsertPoint(rehashNext);
        auto *nextOld = builder_->CreateAdd(idx, one, "map.rehash.idx.next");
        builder_->CreateStore(nextOld, oldIndex);
        builder_->CreateBr(rehashCond);

        builder_->SetInsertPoint(freeCheck);
        auto *shouldFree = builder_->CreateAnd(
            currentOwned,
            builder_->CreateICmpNE(currentBuckets, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(currentBuckets->getType())), "map.ensure.should.free.has"),
            "map.ensure.should.free");
        builder_->CreateCondBr(shouldFree, freeDo, freeDone);

        builder_->SetInsertPoint(freeDo);
        builder_->CreateCall(getOrCreateFree(), {currentBuckets});
        builder_->CreateBr(freeDone);

        builder_->SetInsertPoint(freeDone);
        storeMapBucketsValue(mapAddress, newBuckets);
        storeMapCapacityValue(mapAddress, newCapacity);
        storeMapUsedValue(mapAddress, currentSize);
        storeMapOwnedValue(mapAddress, llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 1));
        builder_->CreateBr(doneBlock);

        builder_->SetInsertPoint(doneBlock);
        return emitMapBucketsPointer(mapAddress);
    }

    llvm::Value *CodeGenerator::emitMapLookupValue(llvm::Value *mapAddress, const core::TypeRef &mapType, llvm::Value *keyValue, llvm::Value *keyTag, const core::SourceLocation &location)
    {
        auto keyType = mapType.mapKeyType();
        auto valueType = mapType.mapValueType();
        auto *bucketType = getOrCreateMapBucketType(keyType, valueType);
        auto *bucketPtrType = llvm::PointerType::get(bucketType, 0);
        auto *i64Type = llvm::Type::getInt64Ty(context_);
        auto *i8Type = llvm::Type::getInt8Ty(context_);
        auto *zero = llvm::ConstantInt::get(i64Type, 0);
        auto *one = llvm::ConstantInt::get(i64Type, 1);
        auto *buckets = emitMapBucketsPointer(mapAddress);
        auto *capacity = emitMapCapacityValue(mapAddress);
        auto *available = builder_->CreateAnd(builder_->CreateICmpUGT(capacity, zero), builder_->CreateICmpNE(buckets, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(buckets->getType())), "map.lookup.has"), "map.lookup.available");
        auto *hash = emitMapHash(keyValue, keyType, keyTag);
        auto *indexAlloca = createEntryAlloca(currentFunction_, i64Type, "map.lookup.idx");
        auto *resultAlloca = createEntryAlloca(currentFunction_, toLLVMType(valueType), "map.lookup.result");
        auto *startIndex = builder_->CreateSelect(available, builder_->CreateURem(hash, capacity), zero, "map.lookup.start");
        builder_->CreateStore(startIndex, indexAlloca);

        auto *loopBlock = llvm::BasicBlock::Create(context_, "map.lookup.loop", currentFunction_);
        auto *checkBlock = llvm::BasicBlock::Create(context_, "map.lookup.check", currentFunction_);
        auto *advanceBlock = llvm::BasicBlock::Create(context_, "map.lookup.advance", currentFunction_);
        auto *foundBlock = llvm::BasicBlock::Create(context_, "map.lookup.found", currentFunction_);
        auto *missBlock = llvm::BasicBlock::Create(context_, "map.lookup.miss", currentFunction_);
        auto *doneBlock = llvm::BasicBlock::Create(context_, "map.lookup.done", currentFunction_);
        builder_->CreateCondBr(available, loopBlock, missBlock);

        builder_->SetInsertPoint(loopBlock);
        auto *typedBuckets = builder_->CreatePointerCast(buckets, bucketPtrType, "map.lookup.typed");
        auto *idx = builder_->CreateLoad(i64Type, indexAlloca, "map.lookup.idx.cur");
        auto *bucketPtr = builder_->CreateGEP(bucketType, typedBuckets, idx, "map.lookup.bucket");
        auto *statePtr = builder_->CreateStructGEP(bucketType, bucketPtr, 1, "map.lookup.state.ptr");
        auto *state = builder_->CreateLoad(i8Type, statePtr, "map.lookup.state");
        auto *isEmpty = builder_->CreateICmpEQ(state, llvm::ConstantInt::get(i8Type, 0), "map.lookup.empty");
        auto *isFull = builder_->CreateICmpEQ(state, llvm::ConstantInt::get(i8Type, 1), "map.lookup.full");
        auto *fullOrMiss = llvm::BasicBlock::Create(context_, "map.lookup.fullormiss", currentFunction_);
        builder_->CreateCondBr(isEmpty, missBlock, fullOrMiss);

        builder_->SetInsertPoint(fullOrMiss);
        builder_->CreateCondBr(isFull, checkBlock, advanceBlock);

        builder_->SetInsertPoint(checkBlock);
        auto *bucketHash = builder_->CreateLoad(i64Type, builder_->CreateStructGEP(bucketType, bucketPtr, 0), "map.lookup.hash");
        auto *bucketTag = builder_->CreateLoad(i64Type, builder_->CreateStructGEP(bucketType, bucketPtr, 2), "map.lookup.tag");
        auto *hashEq = builder_->CreateICmpEQ(bucketHash, hash, "map.lookup.hash.eq");
        auto *storedKey = builder_->CreateLoad(toLLVMType(keyType), builder_->CreateStructGEP(bucketType, bucketPtr, 3), "map.lookup.key");
        auto *keyEq = emitMapKeyEquals(storedKey, keyValue, keyType, bucketTag, keyTag);
        auto *match = builder_->CreateAnd(hashEq, keyEq, "map.lookup.match");
        builder_->CreateCondBr(match, foundBlock, advanceBlock);

        builder_->SetInsertPoint(foundBlock);
        auto *value = builder_->CreateLoad(toLLVMType(valueType), builder_->CreateStructGEP(bucketType, bucketPtr, 4), "map.lookup.value");
        builder_->CreateStore(value, resultAlloca);
        builder_->CreateBr(doneBlock);

        builder_->SetInsertPoint(advanceBlock);
        auto *nextIdx = builder_->CreateURem(builder_->CreateAdd(idx, one), capacity, "map.lookup.next");
        builder_->CreateStore(nextIdx, indexAlloca);
        builder_->CreateBr(loopBlock);

        builder_->SetInsertPoint(missBlock);
        auto trap = llvm::Intrinsic::getOrInsertDeclaration(module_.get(), llvm::Intrinsic::trap);
        builder_->CreateCall(trap);
        builder_->CreateUnreachable();

        builder_->SetInsertPoint(doneBlock);
        return builder_->CreateLoad(toLLVMType(valueType), resultAlloca, "map.lookup.out");
    }

    void CodeGenerator::emitMapInsertOrAssign(llvm::Value *mapAddress, const core::TypeRef &mapType, llvm::Value *keyValue, llvm::Value *keyTag, llvm::Value *value)
    {
        auto keyType = mapType.mapKeyType();
        auto valueType = mapType.mapValueType();
        auto *bucketType = getOrCreateMapBucketType(keyType, valueType);
        auto *bucketPtrType = llvm::PointerType::get(bucketType, 0);
        auto *i64Type = llvm::Type::getInt64Ty(context_);
        auto *i8Type = llvm::Type::getInt8Ty(context_);
        auto *zero = llvm::ConstantInt::get(i64Type, 0);
        auto *one = llvm::ConstantInt::get(i64Type, 1);
        auto *minusOne = llvm::ConstantInt::getSigned(i64Type, -1);
        auto *currentSize = emitMapSizeValue(mapAddress);
        auto *minCapacity = builder_->CreateAdd(currentSize, one, "map.insert.mincap");
        auto *buckets = ensureMutableMapStorage(mapAddress, mapType, minCapacity);
        auto *capacity = emitMapCapacityValue(mapAddress);
        auto *typedBuckets = builder_->CreatePointerCast(buckets, bucketPtrType, "map.insert.typed");
        auto *hash = emitMapHash(keyValue, keyType, keyTag);
        auto *indexAlloca = createEntryAlloca(currentFunction_, i64Type, "map.insert.idx");
        auto *firstTombAlloca = createEntryAlloca(currentFunction_, i64Type, "map.insert.firsttomb");
        builder_->CreateStore(builder_->CreateURem(hash, capacity), indexAlloca);
        builder_->CreateStore(minusOne, firstTombAlloca);

        auto *loopBlock = llvm::BasicBlock::Create(context_, "map.insert.loop", currentFunction_);
        auto *fullCheckBlock = llvm::BasicBlock::Create(context_, "map.insert.fullcheck", currentFunction_);
        auto *tombBlock = llvm::BasicBlock::Create(context_, "map.insert.tomb", currentFunction_);
        auto *emptyBlock = llvm::BasicBlock::Create(context_, "map.insert.empty", currentFunction_);
        auto *writeBlock = llvm::BasicBlock::Create(context_, "map.insert.write", currentFunction_);
        auto *advanceBlock = llvm::BasicBlock::Create(context_, "map.insert.advance", currentFunction_);
        auto *foundBlock = llvm::BasicBlock::Create(context_, "map.insert.found", currentFunction_);
        auto *doneBlock = llvm::BasicBlock::Create(context_, "map.insert.done", currentFunction_);
        builder_->CreateBr(loopBlock);

        builder_->SetInsertPoint(loopBlock);
        auto *idx = builder_->CreateLoad(i64Type, indexAlloca, "map.insert.idx.cur");
        auto *bucketPtr = builder_->CreateGEP(bucketType, typedBuckets, idx, "map.insert.bucket");
        auto *statePtr = builder_->CreateStructGEP(bucketType, bucketPtr, 1, "map.insert.state.ptr");
        auto *state = builder_->CreateLoad(i8Type, statePtr, "map.insert.state");
        auto *isEmpty = builder_->CreateICmpEQ(state, llvm::ConstantInt::get(i8Type, 0), "map.insert.empty.state");
        auto *isFull = builder_->CreateICmpEQ(state, llvm::ConstantInt::get(i8Type, 1), "map.insert.full.state");
        auto *fullOrTomb = llvm::BasicBlock::Create(context_, "map.insert.fullortomb", currentFunction_);
        builder_->CreateCondBr(isEmpty, emptyBlock, fullOrTomb);

        builder_->SetInsertPoint(fullOrTomb);
        builder_->CreateCondBr(isFull, fullCheckBlock, tombBlock);

        builder_->SetInsertPoint(fullCheckBlock);
        auto *bucketHash = builder_->CreateLoad(i64Type, builder_->CreateStructGEP(bucketType, bucketPtr, 0), "map.insert.hash");
        auto *bucketTag = builder_->CreateLoad(i64Type, builder_->CreateStructGEP(bucketType, bucketPtr, 2), "map.insert.tag");
        auto *hashEq = builder_->CreateICmpEQ(bucketHash, hash, "map.insert.hash.eq");
        auto *storedKey = builder_->CreateLoad(toLLVMType(keyType), builder_->CreateStructGEP(bucketType, bucketPtr, 3), "map.insert.key");
        auto *keyEq = emitMapKeyEquals(storedKey, keyValue, keyType, bucketTag, keyTag);
        auto *match = builder_->CreateAnd(hashEq, keyEq, "map.insert.match");
        builder_->CreateCondBr(match, foundBlock, advanceBlock);

        builder_->SetInsertPoint(foundBlock);
        builder_->CreateStore(hash, builder_->CreateStructGEP(bucketType, bucketPtr, 0));
        builder_->CreateStore(llvm::ConstantInt::get(i8Type, 1), statePtr);
        builder_->CreateStore(keyTag != nullptr ? keyTag : llvm::ConstantInt::get(i64Type, variadicTagForType(keyType)), builder_->CreateStructGEP(bucketType, bucketPtr, 2));
        builder_->CreateStore(keyValue, builder_->CreateStructGEP(bucketType, bucketPtr, 3));
        builder_->CreateStore(value, builder_->CreateStructGEP(bucketType, bucketPtr, 4));
        builder_->CreateBr(doneBlock);

        builder_->SetInsertPoint(tombBlock);
        auto *firstTomb = builder_->CreateLoad(i64Type, firstTombAlloca, "map.insert.firsttomb.cur");
        auto *noTombYet = builder_->CreateICmpEQ(firstTomb, minusOne, "map.insert.no.tomb");
        auto *tombStoreBlock = llvm::BasicBlock::Create(context_, "map.insert.tomb.store", currentFunction_);
        auto *tombAdvanceBlock = llvm::BasicBlock::Create(context_, "map.insert.tomb.advance", currentFunction_);
        builder_->CreateCondBr(noTombYet, tombStoreBlock, tombAdvanceBlock);

        builder_->SetInsertPoint(tombStoreBlock);
        builder_->CreateStore(idx, firstTombAlloca);
        builder_->CreateBr(tombAdvanceBlock);

        builder_->SetInsertPoint(tombAdvanceBlock);
        builder_->CreateBr(advanceBlock);

        builder_->SetInsertPoint(emptyBlock);
        auto *chosenTomb = builder_->CreateLoad(i64Type, firstTombAlloca, "map.insert.choose.tomb");
        auto *reuseTomb = builder_->CreateICmpNE(chosenTomb, minusOne, "map.insert.reuse.tomb");
        auto *slotIndex = builder_->CreateSelect(reuseTomb, chosenTomb, idx, "map.insert.slot.index");
        builder_->CreateStore(slotIndex, indexAlloca);
        builder_->CreateBr(writeBlock);

        builder_->SetInsertPoint(writeBlock);
        auto *writeIdx = builder_->CreateLoad(i64Type, indexAlloca, "map.insert.write.idx");
        auto *writeBucketPtr = builder_->CreateGEP(bucketType, typedBuckets, writeIdx, "map.insert.write.bucket");
        auto *writeStatePtr = builder_->CreateStructGEP(bucketType, writeBucketPtr, 1, "map.insert.write.state.ptr");
        builder_->CreateStore(hash, builder_->CreateStructGEP(bucketType, writeBucketPtr, 0));
        builder_->CreateStore(llvm::ConstantInt::get(i8Type, 1), writeStatePtr);
        builder_->CreateStore(keyTag != nullptr ? keyTag : llvm::ConstantInt::get(i64Type, variadicTagForType(keyType)), builder_->CreateStructGEP(bucketType, writeBucketPtr, 2));
        builder_->CreateStore(keyValue, builder_->CreateStructGEP(bucketType, writeBucketPtr, 3));
        builder_->CreateStore(value, builder_->CreateStructGEP(bucketType, writeBucketPtr, 4));
        storeMapSizeValue(mapAddress, builder_->CreateAdd(emitMapSizeValue(mapAddress), one));
        auto *usedNext = builder_->CreateSelect(reuseTomb, emitMapUsedValue(mapAddress), builder_->CreateAdd(emitMapUsedValue(mapAddress), one));
        storeMapUsedValue(mapAddress, usedNext);
        builder_->CreateBr(doneBlock);

        builder_->SetInsertPoint(advanceBlock);
        auto *nextIdx = builder_->CreateURem(builder_->CreateAdd(idx, one), capacity, "map.insert.next");
        builder_->CreateStore(nextIdx, indexAlloca);
        builder_->CreateBr(loopBlock);

        builder_->SetInsertPoint(doneBlock);
    }

    void CodeGenerator::emitMapEraseKey(llvm::Value *mapAddress, const core::TypeRef &mapType, llvm::Value *keyValue, llvm::Value *keyTag)
    {
        auto keyType = mapType.mapKeyType();
        auto valueType = mapType.mapValueType();
        auto *bucketType = getOrCreateMapBucketType(keyType, valueType);
        auto *bucketPtrType = llvm::PointerType::get(bucketType, 0);
        auto *i64Type = llvm::Type::getInt64Ty(context_);
        auto *i8Type = llvm::Type::getInt8Ty(context_);
        auto *zero = llvm::ConstantInt::get(i64Type, 0);
        auto *one = llvm::ConstantInt::get(i64Type, 1);
        auto *buckets = emitMapBucketsPointer(mapAddress);
        auto *capacity = emitMapCapacityValue(mapAddress);
        auto *available = builder_->CreateAnd(builder_->CreateICmpUGT(capacity, zero), builder_->CreateICmpNE(buckets, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(buckets->getType())), "map.erase.has"), "map.erase.available");
        auto *loopBlock = llvm::BasicBlock::Create(context_, "map.erase.loop", currentFunction_);
        auto *checkBlock = llvm::BasicBlock::Create(context_, "map.erase.check", currentFunction_);
        auto *advanceBlock = llvm::BasicBlock::Create(context_, "map.erase.advance", currentFunction_);
        auto *foundBlock = llvm::BasicBlock::Create(context_, "map.erase.found", currentFunction_);
        auto *doneBlock = llvm::BasicBlock::Create(context_, "map.erase.done", currentFunction_);
        auto *indexAlloca = createEntryAlloca(currentFunction_, i64Type, "map.erase.idx");
        auto *hash = emitMapHash(keyValue, keyType, keyTag);
        auto *startIndex = builder_->CreateSelect(available, builder_->CreateURem(hash, capacity), zero, "map.erase.start");
        builder_->CreateStore(startIndex, indexAlloca);
        builder_->CreateCondBr(available, loopBlock, doneBlock);

        builder_->SetInsertPoint(loopBlock);
        auto *typedBuckets = builder_->CreatePointerCast(buckets, bucketPtrType, "map.erase.typed");
        auto *idx = builder_->CreateLoad(i64Type, indexAlloca, "map.erase.idx.cur");
        auto *bucketPtr = builder_->CreateGEP(bucketType, typedBuckets, idx, "map.erase.bucket");
        auto *statePtr = builder_->CreateStructGEP(bucketType, bucketPtr, 1, "map.erase.state.ptr");
        auto *state = builder_->CreateLoad(i8Type, statePtr, "map.erase.state");
        auto *isEmpty = builder_->CreateICmpEQ(state, llvm::ConstantInt::get(i8Type, 0), "map.erase.empty");
        auto *isFull = builder_->CreateICmpEQ(state, llvm::ConstantInt::get(i8Type, 1), "map.erase.full");
        auto *fullOrDone = llvm::BasicBlock::Create(context_, "map.erase.fullordone", currentFunction_);
        builder_->CreateCondBr(isEmpty, doneBlock, fullOrDone);

        builder_->SetInsertPoint(fullOrDone);
        builder_->CreateCondBr(isFull, checkBlock, advanceBlock);

        builder_->SetInsertPoint(checkBlock);
        auto *bucketHash = builder_->CreateLoad(i64Type, builder_->CreateStructGEP(bucketType, bucketPtr, 0), "map.erase.hash");
        auto *bucketTag = builder_->CreateLoad(i64Type, builder_->CreateStructGEP(bucketType, bucketPtr, 2), "map.erase.tag");
        auto *hashEq = builder_->CreateICmpEQ(bucketHash, hash, "map.erase.hash.eq");
        auto *storedKey = builder_->CreateLoad(toLLVMType(keyType), builder_->CreateStructGEP(bucketType, bucketPtr, 3), "map.erase.key");
        auto *keyEq = emitMapKeyEquals(storedKey, keyValue, keyType, bucketTag, keyTag);
        auto *match = builder_->CreateAnd(hashEq, keyEq, "map.erase.match");
        builder_->CreateCondBr(match, foundBlock, advanceBlock);

        builder_->SetInsertPoint(foundBlock);
        builder_->CreateStore(llvm::ConstantInt::get(i8Type, 2), statePtr);
        storeMapSizeValue(mapAddress, builder_->CreateSub(emitMapSizeValue(mapAddress), one));
        builder_->CreateBr(doneBlock);

        builder_->SetInsertPoint(advanceBlock);
        auto *nextIdx = builder_->CreateURem(builder_->CreateAdd(idx, one), capacity, "map.erase.next");
        builder_->CreateStore(nextIdx, indexAlloca);
        builder_->CreateBr(loopBlock);

        builder_->SetInsertPoint(doneBlock);
    }

    llvm::Value *CodeGenerator::emitMapEqualsValue(llvm::Value *lhsValue, llvm::Value *rhsValue, const core::TypeRef &valueType)
    {
        if (isBuiltinTextScalar(valueType))
        {
            usedExternCSymbols_.insert("strcmp");
            auto *cmp = builder_->CreateCall(getOrCreateStrcmp(), {lhsValue, rhsValue}, "map.eq.strcmp");
            return builder_->CreateICmpEQ(cmp, llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0), "map.eq.str");
        }
        if (valueType.kind == core::BuiltinTypeKind::Class)
        {
            if (const auto layoutIt = classes_.find(valueType.name); layoutIt != classes_.end() && isTextLikeClassLayout(layoutIt->second))
            {
                const auto &layout = layoutIt->second;
                const auto dataField = detectTextDataField(layout);
                if (!dataField.empty() && layout.fieldIndices.contains(dataField) && layout.fieldTypes.contains(dataField))
                {
                    usedExternCSymbols_.insert("strcmp");
                    auto *lhsTmp = createEntryAlloca(currentFunction_, toLLVMType(valueType), "map.eq.agg.lhs.tmp");
                    auto *rhsTmp = createEntryAlloca(currentFunction_, toLLVMType(valueType), "map.eq.agg.rhs.tmp");
                    builder_->CreateStore(lhsValue, lhsTmp);
                    builder_->CreateStore(rhsValue, rhsTmp);
                    const auto dataIndex = static_cast<unsigned>(layout.fieldIndices.at(dataField));
                    const auto dataType = layout.fieldTypes.at(dataField);
                    auto *lhsDataPtr = builder_->CreateStructGEP(layout.type, lhsTmp, dataIndex, dataField + ".lhs.ptr");
                    auto *rhsDataPtr = builder_->CreateStructGEP(layout.type, rhsTmp, dataIndex, dataField + ".rhs.ptr");
                    auto *lhsData = builder_->CreateLoad(toLLVMType(dataType), lhsDataPtr, dataField + ".lhs.load");
                    auto *rhsData = builder_->CreateLoad(toLLVMType(dataType), rhsDataPtr, dataField + ".rhs.load");
                    llvm::Value *lhsStr = lhsData->getType()->isPointerTy() ? lhsData : builder_->CreateIntToPtr(lhsData, llvm::PointerType::get(llvm::Type::getInt8Ty(context_), 0), "map.eq.agg.lhs.str");
                    llvm::Value *rhsStr = rhsData->getType()->isPointerTy() ? rhsData : builder_->CreateIntToPtr(rhsData, llvm::PointerType::get(llvm::Type::getInt8Ty(context_), 0), "map.eq.agg.rhs.str");
                    auto *cmp = builder_->CreateCall(getOrCreateStrcmp(), {lhsStr, rhsStr}, "map.eq.agg.strcmp");
                    return builder_->CreateICmpEQ(cmp, llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0), "map.eq.agg.str");
                }
            }
        }
        if (valueType.isFloating())
            return builder_->CreateFCmpUEQ(lhsValue, rhsValue, valueType.isFloat() ? "map.eq.float" : "map.eq.double");
        if (valueType.isBool() || valueType.isInt() || valueType.isUInt() || valueType.isChar() || valueType.isPointer() || valueType.kind == core::BuiltinTypeKind::Unknown)
        {
            auto *lhsCmp = castValue(lhsValue, valueType, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
            auto *rhsCmp = castValue(rhsValue, valueType, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
            return builder_->CreateICmpEQ(lhsCmp, rhsCmp, "map.eq.scalar");
        }
        if (valueType.isMap())
        {
            auto *lhsTmp = createEntryAlloca(currentFunction_, toLLVMType(valueType), "map.eq.lhs.tmp");
            auto *rhsTmp = createEntryAlloca(currentFunction_, toLLVMType(valueType), "map.eq.rhs.tmp");
            builder_->CreateStore(lhsValue, lhsTmp);
            builder_->CreateStore(rhsValue, rhsTmp);
            return emitMapEquals(lhsTmp, rhsTmp, valueType);
        }

        usedExternCSymbols_.insert("memcmp");
        auto *lhsTmp = createEntryAlloca(currentFunction_, toLLVMType(valueType), "map.eq.lhs.mem");
        auto *rhsTmp = createEntryAlloca(currentFunction_, toLLVMType(valueType), "map.eq.rhs.mem");
        builder_->CreateStore(lhsValue, lhsTmp);
        builder_->CreateStore(rhsValue, rhsTmp);
        auto bytes = static_cast<std::uint64_t>(module_->getDataLayout().getTypeAllocSize(toLLVMType(valueType)));
        auto *cmp = builder_->CreateCall(getOrCreateMemcmp(), {builder_->CreatePointerCast(lhsTmp, llvm::PointerType::get(context_, 0)), builder_->CreatePointerCast(rhsTmp, llvm::PointerType::get(context_, 0)), llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), bytes)}, "map.eq.memcmp");
        return builder_->CreateICmpEQ(cmp, llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0), "map.eq.mem");
    }

    llvm::Value *CodeGenerator::emitMapEquals(llvm::Value *lhsMapAddress, llvm::Value *rhsMapAddress, const core::TypeRef &mapType)
    {
        auto keyType = mapType.mapKeyType();
        auto valueType = mapType.mapValueType();
        auto *bucketType = getOrCreateMapBucketType(keyType, valueType);
        auto *bucketPtrType = llvm::PointerType::get(bucketType, 0);
        auto *i64Type = llvm::Type::getInt64Ty(context_);
        auto *i8Type = llvm::Type::getInt8Ty(context_);
        auto *lhsSize = emitMapSizeValue(lhsMapAddress);
        auto *rhsSize = emitMapSizeValue(rhsMapAddress);
        auto *sizeEq = builder_->CreateICmpEQ(lhsSize, rhsSize, "map.eq.size");

        auto *resultAlloca = createEntryAlloca(currentFunction_, llvm::Type::getInt1Ty(context_), "map.eq.result");
        builder_->CreateStore(llvm::ConstantInt::getFalse(context_), resultAlloca);

        auto *sizesOkBlock = llvm::BasicBlock::Create(context_, "map.eq.sizes.ok", currentFunction_);
        auto *doneBlock = llvm::BasicBlock::Create(context_, "map.eq.done", currentFunction_);
        builder_->CreateCondBr(sizeEq, sizesOkBlock, doneBlock);

        builder_->SetInsertPoint(sizesOkBlock);
        auto *lhsBuckets = emitMapBucketsPointer(lhsMapAddress);
        auto *lhsCap = emitMapCapacityValue(lhsMapAddress);
        auto *rhsBuckets = emitMapBucketsPointer(rhsMapAddress);
        auto *rhsCap = emitMapCapacityValue(rhsMapAddress);
        auto *zero = llvm::ConstantInt::get(i64Type, 0);
        auto *one = llvm::ConstantInt::get(i64Type, 1);
        auto *lhsIndexAlloca = createEntryAlloca(currentFunction_, i64Type, "map.eq.idx");
        auto *rhsIndexAlloca = createEntryAlloca(currentFunction_, i64Type, "map.eq.rhs.idx");
        builder_->CreateStore(llvm::ConstantInt::getTrue(context_), resultAlloca);
        builder_->CreateStore(zero, lhsIndexAlloca);

        auto *lhsCondBlock = llvm::BasicBlock::Create(context_, "map.eq.lhs.cond", currentFunction_);
        auto *lhsBodyBlock = llvm::BasicBlock::Create(context_, "map.eq.lhs.body", currentFunction_);
        auto *lhsNextBlock = llvm::BasicBlock::Create(context_, "map.eq.lhs.next", currentFunction_);
        auto *rhsLoopBlock = llvm::BasicBlock::Create(context_, "map.eq.rhs.loop", currentFunction_);
        auto *rhsCheckBlock = llvm::BasicBlock::Create(context_, "map.eq.rhs.check", currentFunction_);
        auto *rhsAdvanceBlock = llvm::BasicBlock::Create(context_, "map.eq.rhs.advance", currentFunction_);
        auto *rhsFoundBlock = llvm::BasicBlock::Create(context_, "map.eq.rhs.found", currentFunction_);
        auto *rhsFailBlock = llvm::BasicBlock::Create(context_, "map.eq.rhs.fail", currentFunction_);
        builder_->CreateBr(lhsCondBlock);

        builder_->SetInsertPoint(lhsCondBlock);
        auto *lhsIdx = builder_->CreateLoad(i64Type, lhsIndexAlloca, "map.eq.idx.cur");
        auto *lhsMore = builder_->CreateICmpULT(lhsIdx, lhsCap, "map.eq.more");
        builder_->CreateCondBr(lhsMore, lhsBodyBlock, doneBlock);

        builder_->SetInsertPoint(lhsBodyBlock);
        auto *lhsTypedBuckets = builder_->CreatePointerCast(lhsBuckets, bucketPtrType, "map.eq.lhs.typed");
        auto *lhsBucketPtr = builder_->CreateGEP(bucketType, lhsTypedBuckets, lhsIdx, "map.eq.lhs.bucket");
        auto *lhsState = builder_->CreateLoad(i8Type, builder_->CreateStructGEP(bucketType, lhsBucketPtr, 1), "map.eq.lhs.state");
        auto *lhsIsFull = builder_->CreateICmpEQ(lhsState, llvm::ConstantInt::get(i8Type, 1), "map.eq.lhs.full");
        auto *lhsUseBlock = llvm::BasicBlock::Create(context_, "map.eq.lhs.use", currentFunction_);
        builder_->CreateCondBr(lhsIsFull, lhsUseBlock, lhsNextBlock);

        builder_->SetInsertPoint(lhsUseBlock);
        auto *lhsHash = builder_->CreateLoad(i64Type, builder_->CreateStructGEP(bucketType, lhsBucketPtr, 0), "map.eq.lhs.hash");
        auto *lhsTag = builder_->CreateLoad(i64Type, builder_->CreateStructGEP(bucketType, lhsBucketPtr, 2), "map.eq.lhs.tag");
        auto *lhsKey = builder_->CreateLoad(toLLVMType(keyType), builder_->CreateStructGEP(bucketType, lhsBucketPtr, 3), "map.eq.lhs.key");
        auto *lhsValue = builder_->CreateLoad(toLLVMType(valueType), builder_->CreateStructGEP(bucketType, lhsBucketPtr, 4), "map.eq.lhs.value");
        auto *rhsStart = builder_->CreateURem(lhsHash, rhsCap, "map.eq.rhs.start");
        builder_->CreateStore(rhsStart, rhsIndexAlloca);
        builder_->CreateBr(rhsLoopBlock);

        builder_->SetInsertPoint(rhsLoopBlock);
        auto *rhsTypedBuckets = builder_->CreatePointerCast(rhsBuckets, bucketPtrType, "map.eq.rhs.typed");
        auto *rhsIdx = builder_->CreateLoad(i64Type, rhsIndexAlloca, "map.eq.rhs.idx.cur");
        auto *rhsBucketPtr = builder_->CreateGEP(bucketType, rhsTypedBuckets, rhsIdx, "map.eq.rhs.bucket");
        auto *rhsState = builder_->CreateLoad(i8Type, builder_->CreateStructGEP(bucketType, rhsBucketPtr, 1), "map.eq.rhs.state");
        auto *rhsEmpty = builder_->CreateICmpEQ(rhsState, llvm::ConstantInt::get(i8Type, 0), "map.eq.rhs.empty");
        auto *rhsFull = builder_->CreateICmpEQ(rhsState, llvm::ConstantInt::get(i8Type, 1), "map.eq.rhs.full");
        auto *rhsFullOrFail = llvm::BasicBlock::Create(context_, "map.eq.rhs.fullorfail", currentFunction_);
        builder_->CreateCondBr(rhsEmpty, rhsFailBlock, rhsFullOrFail);

        builder_->SetInsertPoint(rhsFullOrFail);
        builder_->CreateCondBr(rhsFull, rhsCheckBlock, rhsAdvanceBlock);

        builder_->SetInsertPoint(rhsCheckBlock);
        auto *rhsHash = builder_->CreateLoad(i64Type, builder_->CreateStructGEP(bucketType, rhsBucketPtr, 0), "map.eq.rhs.hash");
        auto *rhsTag = builder_->CreateLoad(i64Type, builder_->CreateStructGEP(bucketType, rhsBucketPtr, 2), "map.eq.rhs.tag");
        auto *rhsKey = builder_->CreateLoad(toLLVMType(keyType), builder_->CreateStructGEP(bucketType, rhsBucketPtr, 3), "map.eq.rhs.key");
        auto *hashEq = builder_->CreateICmpEQ(lhsHash, rhsHash, "map.eq.hash.eq");
        auto *keyEq = emitMapKeyEquals(lhsKey, rhsKey, keyType, lhsTag, rhsTag);
        auto *keysMatch = builder_->CreateAnd(hashEq, keyEq, "map.eq.keys.match");
        auto *rhsCompareBlock = llvm::BasicBlock::Create(context_, "map.eq.rhs.compare", currentFunction_);
        builder_->CreateCondBr(keysMatch, rhsCompareBlock, rhsAdvanceBlock);

        builder_->SetInsertPoint(rhsCompareBlock);
        auto *rhsValue = builder_->CreateLoad(toLLVMType(valueType), builder_->CreateStructGEP(bucketType, rhsBucketPtr, 4), "map.eq.rhs.value");
        auto *valueEq = emitMapEqualsValue(lhsValue, rhsValue, valueType);
        builder_->CreateCondBr(valueEq, lhsNextBlock, rhsFailBlock);

        builder_->SetInsertPoint(rhsAdvanceBlock);
        auto *rhsNext = builder_->CreateURem(builder_->CreateAdd(rhsIdx, one), rhsCap, "map.eq.rhs.next");
        builder_->CreateStore(rhsNext, rhsIndexAlloca);
        builder_->CreateBr(rhsLoopBlock);

        builder_->SetInsertPoint(rhsFailBlock);
        builder_->CreateStore(llvm::ConstantInt::getFalse(context_), resultAlloca);
        builder_->CreateBr(doneBlock);

        builder_->SetInsertPoint(lhsNextBlock);
        auto *lhsNext = builder_->CreateAdd(lhsIdx, one, "map.eq.idx.next");
        builder_->CreateStore(lhsNext, lhsIndexAlloca);
        builder_->CreateBr(lhsCondBlock);

        builder_->SetInsertPoint(doneBlock);
        return builder_->CreateLoad(llvm::Type::getInt1Ty(context_), resultAlloca, "map.eq.out");
    }

    llvm::Function *CodeGenerator::getOrCreateStrlen()
    {
        if (strlenFunction_ != nullptr)
            return strlenFunction_;
        auto *type = llvm::FunctionType::get(llvm::Type::getInt64Ty(context_), {llvm::PointerType::get(context_, 0)}, false);
        strlenFunction_ = llvm::cast<llvm::Function>(module_->getOrInsertFunction("strlen", type).getCallee());
        return strlenFunction_;
    }

    llvm::Function *CodeGenerator::getOrCreateRailInterpUIntLen()
    {
        if (railInterpUIntLenFunction_ != nullptr)
            return railInterpUIntLenFunction_;

        auto *i64Type = llvm::Type::getInt64Ty(context_);
        auto *type = llvm::FunctionType::get(i64Type, {i64Type}, false);
        auto *function = llvm::Function::Create(type, llvm::GlobalValue::InternalLinkage, "__rail_interp_uint_len", module_.get());
        railInterpUIntLenFunction_ = function;

        auto argIt = function->arg_begin();
        llvm::Value *value = argIt++;
        value->setName("value");

        auto *entry = llvm::BasicBlock::Create(context_, "entry", function);
        auto *loop = llvm::BasicBlock::Create(context_, "loop", function);
        auto *done = llvm::BasicBlock::Create(context_, "done", function);

        llvm::IRBuilder<> builder(entry);
        auto *zero = llvm::ConstantInt::get(i64Type, 0);
        auto *one = llvm::ConstantInt::get(i64Type, 1);
        auto *ten = llvm::ConstantInt::get(i64Type, 10);

        auto *isZero = builder.CreateICmpEQ(value, zero, "is.zero");
        builder.CreateCondBr(isZero, done, loop);

        builder.SetInsertPoint(loop);
        auto *valuePhi = builder.CreatePHI(i64Type, 2, "value.phi");
        auto *lenPhi = builder.CreatePHI(i64Type, 2, "len.phi");
        valuePhi->addIncoming(value, entry);
        lenPhi->addIncoming(zero, entry);
        auto *nextLen = builder.CreateAdd(lenPhi, one, "len.next");
        auto *nextValue = builder.CreateUDiv(valuePhi, ten, "value.next");
        auto *isDone = builder.CreateICmpEQ(nextValue, zero, "loop.done");
        builder.CreateCondBr(isDone, done, loop);
        valuePhi->addIncoming(nextValue, loop);
        lenPhi->addIncoming(nextLen, loop);

        builder.SetInsertPoint(done);
        auto *result = builder.CreatePHI(i64Type, 2, "result");
        result->addIncoming(one, entry);
        result->addIncoming(nextLen, loop);
        builder.CreateRet(result);

        return railInterpUIntLenFunction_;
    }

    llvm::Function *CodeGenerator::getOrCreateRailInterpWriteUInt()
    {
        if (railInterpWriteUIntFunction_ != nullptr)
            return railInterpWriteUIntFunction_;

        auto *i8Type = llvm::Type::getInt8Ty(context_);
        auto *i64Type = llvm::Type::getInt64Ty(context_);
        auto *charPtrType = llvm::PointerType::get(context_, 0);
        auto *type = llvm::FunctionType::get(i64Type, {charPtrType, i64Type}, false);
        auto *function = llvm::Function::Create(type, llvm::GlobalValue::InternalLinkage, "__rail_interp_write_uint", module_.get());
        railInterpWriteUIntFunction_ = function;

        auto argIt = function->arg_begin();
        llvm::Value *dest = argIt++;
        dest->setName("dest");
        llvm::Value *value = argIt++;
        value->setName("value");

        auto *entry = llvm::BasicBlock::Create(context_, "entry", function);
        auto *zeroBlock = llvm::BasicBlock::Create(context_, "zero", function);
        auto *nonZeroBlock = llvm::BasicBlock::Create(context_, "nonzero", function);
        auto *loop = llvm::BasicBlock::Create(context_, "loop", function);
        auto *done = llvm::BasicBlock::Create(context_, "done", function);

        llvm::IRBuilder<> builder(entry);
        auto *zero = llvm::ConstantInt::get(i64Type, 0);
        auto *one = llvm::ConstantInt::get(i64Type, 1);
        auto *ten = llvm::ConstantInt::get(i64Type, 10);
        auto *asciiZero = llvm::ConstantInt::get(i8Type, '0');

        auto *isZero = builder.CreateICmpEQ(value, zero, "is.zero");
        builder.CreateCondBr(isZero, zeroBlock, nonZeroBlock);

        builder.SetInsertPoint(zeroBlock);
        auto *zeroPtr = builder.CreateGEP(i8Type, dest, zero, "zero.ptr");
        builder.CreateStore(asciiZero, zeroPtr);
        builder.CreateRet(one);

        builder.SetInsertPoint(nonZeroBlock);
        auto *len = builder.CreateCall(getOrCreateRailInterpUIntLen(), {value}, "len");
        builder.CreateBr(loop);

        builder.SetInsertPoint(loop);
        auto *valuePhi = builder.CreatePHI(i64Type, 2, "value.phi");
        auto *indexPhi = builder.CreatePHI(i64Type, 2, "index.phi");
        valuePhi->addIncoming(value, nonZeroBlock);
        indexPhi->addIncoming(len, nonZeroBlock);
        auto *digit = builder.CreateURem(valuePhi, ten, "digit");
        auto *digitChar = builder.CreateAdd(builder.CreateTrunc(digit, i8Type), asciiZero, "digit.char");
        auto *nextIndex = builder.CreateSub(indexPhi, one, "index.next");
        auto *digitPtr = builder.CreateGEP(i8Type, dest, nextIndex, "digit.ptr");
        builder.CreateStore(digitChar, digitPtr);
        auto *nextValue = builder.CreateUDiv(valuePhi, ten, "value.next");
        auto *isDone = builder.CreateICmpEQ(nextValue, zero, "loop.done");
        builder.CreateCondBr(isDone, done, loop);
        valuePhi->addIncoming(nextValue, loop);
        indexPhi->addIncoming(nextIndex, loop);

        builder.SetInsertPoint(done);
        builder.CreateRet(len);

        return railInterpWriteUIntFunction_;
    }

    llvm::Function *CodeGenerator::getOrCreateRailInterpWriteInt()
    {
        if (railInterpWriteIntFunction_ != nullptr)
            return railInterpWriteIntFunction_;

        auto *i8Type = llvm::Type::getInt8Ty(context_);
        auto *i64Type = llvm::Type::getInt64Ty(context_);
        auto *charPtrType = llvm::PointerType::get(context_, 0);
        auto *type = llvm::FunctionType::get(i64Type, {charPtrType, i64Type}, false);
        auto *function = llvm::Function::Create(type, llvm::GlobalValue::InternalLinkage, "__rail_interp_write_int", module_.get());
        railInterpWriteIntFunction_ = function;

        auto argIt = function->arg_begin();
        llvm::Value *dest = argIt++;
        dest->setName("dest");
        llvm::Value *value = argIt++;
        value->setName("value");

        auto *entry = llvm::BasicBlock::Create(context_, "entry", function);
        auto *negativeBlock = llvm::BasicBlock::Create(context_, "negative", function);
        auto *done = llvm::BasicBlock::Create(context_, "done", function);

        llvm::IRBuilder<> builder(entry);
        auto *zero = llvm::ConstantInt::get(i64Type, 0);
        auto *minus = llvm::ConstantInt::get(i8Type, '-');

        auto *isNegative = builder.CreateICmpSLT(value, zero, "is.negative");
        auto *magnitude = builder.CreateSelect(isNegative,
                                               builder.CreateSub(zero, value, "abs"),
                                               value,
                                               "magnitude");
        auto *signOffset = emitCheckedZeroExtendOrTrunc(builder, context_, isNegative, i64Type, "sign.offset");
        auto *digitDest = builder.CreateGEP(i8Type, dest, signOffset, "digit.dest");
        auto *digitCount = builder.CreateCall(getOrCreateRailInterpWriteUInt(), {digitDest, magnitude}, "digit.count");
        auto *result = builder.CreateAdd(digitCount, signOffset, "result");
        builder.CreateCondBr(isNegative, negativeBlock, done);

        builder.SetInsertPoint(negativeBlock);
        auto *signPtr = builder.CreateGEP(i8Type, dest, zero, "sign.ptr");
        builder.CreateStore(minus, signPtr);
        builder.CreateBr(done);

        builder.SetInsertPoint(done);
        builder.CreateRet(result);

        return railInterpWriteIntFunction_;
    }


    llvm::Function *CodeGenerator::getOrCreateStrcmp()
    {
        if (strcmpFunction_ != nullptr)
            return strcmpFunction_;
        auto *type = llvm::FunctionType::get(llvm::Type::getInt32Ty(context_), {llvm::PointerType::get(context_, 0), llvm::PointerType::get(context_, 0)}, false);
        strcmpFunction_ = llvm::cast<llvm::Function>(module_->getOrInsertFunction("strcmp", type).getCallee());
        return strcmpFunction_;
    }

    llvm::Function *CodeGenerator::getOrCreateMemcmp()
    {
        if (memcmpFunction_ != nullptr)
            return memcmpFunction_;
        auto *type = llvm::FunctionType::get(llvm::Type::getInt32Ty(context_), {llvm::PointerType::get(context_, 0), llvm::PointerType::get(context_, 0), llvm::Type::getInt64Ty(context_)}, false);
        memcmpFunction_ = llvm::cast<llvm::Function>(module_->getOrInsertFunction("memcmp", type).getCallee());
        return memcmpFunction_;
    }

    llvm::Function *CodeGenerator::getOrCreateSnprintf()
    {
        if (snprintfFunction_ != nullptr)
            return snprintfFunction_;
        auto *type = llvm::FunctionType::get(llvm::Type::getInt32Ty(context_), {llvm::PointerType::get(context_, 0), llvm::Type::getInt64Ty(context_), llvm::PointerType::get(context_, 0)}, true);
        snprintfFunction_ = llvm::cast<llvm::Function>(module_->getOrInsertFunction("snprintf", type).getCallee());
        return snprintfFunction_;
    }

    llvm::Function *CodeGenerator::getOrCreatePow()
    {
        if (powFunction_ != nullptr)
            return powFunction_;
        auto *type = llvm::FunctionType::get(llvm::Type::getDoubleTy(context_), {llvm::Type::getDoubleTy(context_), llvm::Type::getDoubleTy(context_)}, false);
        powFunction_ = llvm::cast<llvm::Function>(module_->getOrInsertFunction("pow", type).getCallee());
        return powFunction_;
    }

    void CodeGenerator::populateManualRailAbiLinkSymbols(const std::vector<std::string> &extraLinkArgs)
    {
        manualRailAbiFunctionUniqueSymbols_.clear();
        manualRailAbiGlobalUniqueSymbols_.clear();
        manualRailAbiModuleNames_.clear();

        for (const auto &arg : extraLinkArgs)
        {
            if (arg.empty() || arg[0] == '-')
                continue;

            const auto path = std::filesystem::path(arg);
            if (!isStaticLinkInputExtension(path) && !isSharedLibraryExtension(path))
                continue;

            const auto stem = sanitizeRailAbiFragment(path.stem().string());
            if (!stem.empty())
                manualRailAbiModuleNames_.push_back(stem);

            const auto info = scanStaticLinkInput(path);
            for (const auto &symbol : info.definedSymbols)
            {
                if (const auto uq = railAbiFunctionUnqualifiedKeyFromSymbol(symbol); uq.has_value())
                {
                    if (const auto it = manualRailAbiFunctionUniqueSymbols_.find(*uq); it == manualRailAbiFunctionUniqueSymbols_.end())
                        manualRailAbiFunctionUniqueSymbols_[*uq] = symbol;
                    else if (it->second != symbol)
                        it->second.clear();
                    continue;
                }
                if (const auto uq = railAbiGlobalUnqualifiedKeyFromSymbol(symbol); uq.has_value())
                {
                    if (const auto it = manualRailAbiGlobalUniqueSymbols_.find(*uq); it == manualRailAbiGlobalUniqueSymbols_.end())
                        manualRailAbiGlobalUniqueSymbols_[*uq] = symbol;
                    else if (it->second != symbol)
                        it->second.clear();
                }
            }
        }
    }


}
