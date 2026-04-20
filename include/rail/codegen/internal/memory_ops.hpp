#pragma once

#include <string>

#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/IntrinsicInst.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/Module.h>

#include "rail/codegen/internal/pointer_facts.hpp"

namespace rail::codegen::internal
{
    enum class ByteTransferSemantics
    {
        NoOverlap,
        MayOverlap,
    };

    [[nodiscard]] inline llvm::PointerType *opaquePtrTy(llvm::LLVMContext &context)
    {
        return llvm::PointerType::get(context, 0);
    }

    [[nodiscard]] inline llvm::Value *asOpaquePointer(llvm::IRBuilder<> &builder,
                                                      llvm::LLVMContext &context,
                                                      llvm::Value *value,
                                                      const llvm::Twine &name)
    {
        if (value == nullptr)
            return nullptr;
        auto *ptrType = opaquePtrTy(context);
        if (value->getType()->isPointerTy())
            return value->getType() == ptrType ? value : builder.CreatePointerCast(value, ptrType, name);
        return builder.CreateIntToPtr(value, ptrType, name);
    }

    [[nodiscard]] inline llvm::Value *emitPointerAlignmentAssume(llvm::IRBuilder<> &builder,
                                                                 llvm::Module &module,
                                                                 llvm::LLVMContext &context,
                                                                 llvm::Value *pointer,
                                                                 const PointerFacts &facts)
    {
        if (pointer == nullptr || !pointer->getType()->isPointerTy() || !facts.align || facts.align->value() <= 1)
            return pointer;

        auto *assume = llvm::Intrinsic::getOrInsertDeclaration(&module, llvm::Intrinsic::assume);
        llvm::OperandBundleDef alignBundle(
            "align",
            std::vector<llvm::Value *>{pointer, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context), facts.align->value())});
        builder.CreateCall(assume, {llvm::ConstantInt::getTrue(context)}, {alignBundle});
        return pointer;
    }

    [[nodiscard]] inline llvm::Value *emitPointerNonNullAssume(llvm::IRBuilder<> &builder,
                                                               llvm::Module &module,
                                                               llvm::LLVMContext &context,
                                                               llvm::Value *pointer,
                                                               const PointerFacts &facts)
    {
        if (pointer == nullptr || !pointer->getType()->isPointerTy() || !facts.nonNull)
            return pointer;

        auto *assume = llvm::Intrinsic::getOrInsertDeclaration(&module, llvm::Intrinsic::assume);
        auto *isNonNull = builder.CreateICmpNE(pointer,
                                               llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(pointer->getType())),
                                               "ptr.nonnull");
        builder.CreateCall(assume, {isNonNull});
        return pointer;
    }

    [[nodiscard]] inline llvm::Value *emitStructFieldAddress(llvm::IRBuilder<> &builder,
                                                             llvm::StructType *owner,
                                                             llvm::Value *base,
                                                             unsigned fieldIndex,
                                                             const llvm::Twine &name)
    {
        return builder.CreateStructGEP(owner, base, fieldIndex, name);
    }

    [[nodiscard]] inline llvm::LoadInst *emitLoad(llvm::IRBuilder<> &builder,
                                                  llvm::Type *type,
                                                  llvm::Value *address,
                                                  const PointerFacts &facts,
                                                  const llvm::Twine &name)
    {
        const auto alignment = facts.align.value_or(llvm::Align(1));
        return builder.CreateAlignedLoad(type, address, alignment, name);
    }

    inline void emitStore(llvm::IRBuilder<> &builder,
                          llvm::Value *value,
                          llvm::Value *address,
                          const PointerFacts &facts)
    {
        const auto alignment = facts.align.value_or(llvm::Align(1));
        builder.CreateAlignedStore(value, address, alignment);
    }

    inline void emitByteTransfer(llvm::IRBuilder<> &builder,
                                 llvm::Module &module,
                                 llvm::LLVMContext &context,
                                 llvm::Value *dst,
                                 const PointerFacts &dstFacts,
                                 llvm::Value *src,
                                 const PointerFacts &srcFacts,
                                 llvm::Value *bytes,
                                 ByteTransferSemantics semantics,
                                 const std::string &name)
    {
        auto *dstPtr = asOpaquePointer(builder, context, dst, name + ".dst");
        auto *srcPtr = asOpaquePointer(builder, context, src, name + ".src");
        emitPointerAlignmentAssume(builder, module, context, dstPtr, dstFacts);
        emitPointerAlignmentAssume(builder, module, context, srcPtr, srcFacts);
        emitPointerNonNullAssume(builder, module, context, dstPtr, dstFacts);
        emitPointerNonNullAssume(builder, module, context, srcPtr, srcFacts);

        const auto dstAlign = dstFacts.align.value_or(llvm::Align(1));
        const auto srcAlign = srcFacts.align.value_or(llvm::Align(1));

        if (semantics == ByteTransferSemantics::NoOverlap)
            builder.CreateMemCpy(dstPtr, dstAlign, srcPtr, srcAlign, bytes);
        else
            builder.CreateMemMove(dstPtr, dstAlign, srcPtr, srcAlign, bytes);
    }
}
