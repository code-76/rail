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
 *   LLVM lowering logic for literals, constant materialization, and static data emission.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * Literal lowering guide:
 *   - Centralizes the lowering of Rail literals into LLVM constants or runtime-backed data.
 *   - Comments here explain representation choices so constant handling remains predictable across backends.
 *   - Keep literal lowering compact and deterministic because it feeds many expression paths.
 */

#include "unit.hpp"
#include "detail.hpp"
#include "rail/codegen/internal/memory_ops.hpp"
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
    llvm::Value *CodeGenerator::emitInterpolatedStringValue(const ast::InterpolatedStringExpr &expr)
    {
        auto *i8Type = llvm::Type::getInt8Ty(context_);
        auto *i64Type = llvm::Type::getInt64Ty(context_);
        auto *charPtrType = llvm::PointerType::get(context_, 0);
        auto *nullPtr = llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(charPtrType));
        auto *zero64 = llvm::ConstantInt::get(i64Type, 0);
        auto *one64 = llvm::ConstantInt::get(i64Type, 1);

        auto makeSafeString = [&](llvm::Value *value) -> llvm::Value *
        {
            if (value->getType()->isIntegerTy())
                value = builder_->CreateIntToPtr(value, charPtrType, "istr.str.ptr");
            else if (value->getType()->isPointerTy() && value->getType() != charPtrType)
                value = builder_->CreatePointerCast(value, charPtrType, "istr.str.cast");
            auto *empty = builder_->CreateGlobalStringPtr("");
            auto *isNull = builder_->CreateICmpEQ(value, nullPtr, "istr.str.null");
            return builder_->CreateSelect(isNull, empty, value, "istr.str.safe");
        };

        auto appendBytes = [&](llvm::Value *buffer, llvm::Value *offset, llvm::Value *source, llvm::Value *length) -> llvm::Value *
        {
            if (source->getType()->isIntegerTy())
                source = builder_->CreateIntToPtr(source, charPtrType, "istr.bytes.ptr");
            else if (source->getType()->isPointerTy() && source->getType() != charPtrType)
                source = builder_->CreatePointerCast(source, charPtrType, "istr.bytes.cast");

            auto *dest = builder_->CreateGEP(i8Type, buffer, offset, "istr.dest");
            auto dstFacts = internal::derivePointerFactsFromValue(module_->getDataLayout(), buffer, i8Type);
            dstFacts = internal::strengthenTransferFacts(module_->getDataLayout(), dstFacts, i8Type, true, 16, 64);
            if (auto *constOffset = llvm::dyn_cast<llvm::ConstantInt>(offset))
            {
                if (dstFacts.align)
                    dstFacts.align = llvm::commonAlignment(*dstFacts.align, constOffset->getZExtValue());
            }
            else
            {
                dstFacts.align = llvm::Align(1);
            }

            auto srcFacts = internal::derivePointerFactsFromValue(module_->getDataLayout(), source, i8Type);
            srcFacts = internal::strengthenTransferFacts(module_->getDataLayout(), srcFacts, i8Type, false, 16, 64);

            internal::emitByteTransfer(*builder_,
                                       *module_,
                                       context_,
                                       dest,
                                       dstFacts,
                                       source,
                                       srcFacts,
                                       length,
                                       internal::ByteTransferSemantics::NoOverlap,
                                       "istr.append");
            return builder_->CreateAdd(offset, length, "istr.offset.next");
        };

        auto appendFormattedLength = [&](llvm::Value *format, std::vector<llvm::Value *> args) -> llvm::Value *
        {
            std::vector<llvm::Value *> callArgs;
            callArgs.push_back(nullPtr);
            callArgs.push_back(zero64);
            callArgs.push_back(format);
            callArgs.insert(callArgs.end(), args.begin(), args.end());
            auto *written = builder_->CreateCall(getOrCreateSnprintf(), callArgs, "istr.len");
            return builder_->CreateSExtOrTrunc(written, i64Type, "istr.len64");
        };

        auto appendFormattedWrite = [&](llvm::Value *buffer, llvm::Value *offset, llvm::Value *capacity, llvm::Value *format, std::vector<llvm::Value *> args) -> llvm::Value *
        {
            auto *dest = builder_->CreateGEP(i8Type, buffer, offset, "istr.dest");
            auto *remaining = builder_->CreateSub(capacity, offset, "istr.remaining");
            std::vector<llvm::Value *> callArgs;
            callArgs.push_back(dest);
            callArgs.push_back(remaining);
            callArgs.push_back(format);
            callArgs.insert(callArgs.end(), args.begin(), args.end());
            auto *written = builder_->CreateCall(getOrCreateSnprintf(), callArgs, "istr.write");
            return builder_->CreateAdd(offset, builder_->CreateSExtOrTrunc(written, i64Type, "istr.write64"), "istr.offset.next");
        };

        auto lengthForSigned = [&](llvm::Value *value) -> llvm::Value *
        {
            auto *isNegative = builder_->CreateICmpSLT(value, zero64, "istr.int.neg");
            auto *magnitude = builder_->CreateSelect(isNegative,
                                                     builder_->CreateSub(zero64, value, "istr.int.abs"),
                                                     value,
                                                     "istr.int.mag");
            auto *digits = builder_->CreateCall(getOrCreateRailInterpUIntLen(), {magnitude}, "istr.int.digits");
            auto *sign = emitCheckedZeroExtendOrTrunc(*builder_, context_, isNegative, i64Type, "istr.int.sign");
            return builder_->CreateAdd(digits, sign, "istr.int.len");
        };

        auto writeSigned = [&](llvm::Value *buffer, llvm::Value *offset, llvm::Value *value) -> llvm::Value *
        {
            auto *dest = builder_->CreateGEP(i8Type, buffer, offset, "istr.dest");
            auto *written = builder_->CreateCall(getOrCreateRailInterpWriteInt(), {dest, value}, "istr.int.write");
            return builder_->CreateAdd(offset, written, "istr.offset.next");
        };

        auto writeUnsigned = [&](llvm::Value *buffer, llvm::Value *offset, llvm::Value *value) -> llvm::Value *
        {
            auto *dest = builder_->CreateGEP(i8Type, buffer, offset, "istr.dest");
            auto *written = builder_->CreateCall(getOrCreateRailInterpWriteUInt(), {dest, value}, "istr.uint.write");
            return builder_->CreateAdd(offset, written, "istr.offset.next");
        };

        auto lengthForValue = [&](const ast::Expr &embedded, llvm::Value *value) -> llvm::Value *
        {
            const auto &type = embedded.inferredType;
            if (isBuiltinTextScalar(type))
                return builder_->CreateCall(getOrCreateStrlen(), {makeSafeString(value)}, "istr.str.len");
            if (type.isBool())
            {
                auto *trueLen = llvm::ConstantInt::get(i64Type, 4);
                auto *falseLen = llvm::ConstantInt::get(i64Type, 5);
                return builder_->CreateSelect(value, trueLen, falseLen, "istr.bool.len");
            }
            if (type.isChar())
                return one64;
            if (type.isFloating())
            {
                auto *fmtValue = type.isFloat() ? builder_->CreateFPExt(value, llvm::Type::getDoubleTy(context_), "istr.float.len.cast") : value;
                return appendFormattedLength(builder_->CreateGlobalStringPtr("%f"), {fmtValue});
            }
            if (type.isPointer())
            {
                if (value->getType()->isIntegerTy())
                    value = builder_->CreateIntToPtr(value, charPtrType, "istr.ptr.cast");
                else if (value->getType()->isPointerTy() && value->getType() != charPtrType)
                    value = builder_->CreatePointerCast(value, charPtrType, "istr.ptr.cast");
                return appendFormattedLength(builder_->CreateGlobalStringPtr("%p"), {value});
            }
            if (type.isUInt() || type.kind == core::BuiltinTypeKind::Unknown)
            {
                auto *casted = castValue(value, type, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
                return builder_->CreateCall(getOrCreateRailInterpUIntLen(), {casted}, "istr.uint.len");
            }
            auto *casted = castValue(value, type, core::TypeRef{core::BuiltinTypeKind::Long, ""});
            return lengthForSigned(casted);
        };

        auto writeValue = [&](const ast::Expr &embedded, llvm::Value *value, llvm::Value *buffer, llvm::Value *offset, llvm::Value *capacity) -> llvm::Value *
        {
            const auto &type = embedded.inferredType;
            if (isBuiltinTextScalar(type))
            {
                auto *safe = makeSafeString(value);
                auto *length = builder_->CreateCall(getOrCreateStrlen(), {safe}, "istr.str.len");
                return appendBytes(buffer, offset, safe, length);
            }
            if (type.isBool())
            {
                auto *trueStr = builder_->CreateGlobalStringPtr("true");
                auto *falseStr = builder_->CreateGlobalStringPtr("false");
                auto *selected = builder_->CreateSelect(value, trueStr, falseStr, "istr.bool.str");
                auto *length = builder_->CreateSelect(value,
                                                      llvm::ConstantInt::get(i64Type, 4),
                                                      llvm::ConstantInt::get(i64Type, 5),
                                                      "istr.bool.len");
                return appendBytes(buffer, offset, selected, length);
            }
            if (type.isChar())
            {
                auto *dest = builder_->CreateGEP(i8Type, buffer, offset, "istr.dest");
                auto *casted = builder_->CreateIntCast(value, i8Type, false, "istr.char.cast");
                builder_->CreateStore(casted, dest);
                return builder_->CreateAdd(offset, one64, "istr.offset.next");
            }
            if (type.isFloating())
            {
                auto *fmtValue = type.isFloat() ? builder_->CreateFPExt(value, llvm::Type::getDoubleTy(context_), "istr.float.write.cast") : value;
                return appendFormattedWrite(buffer, offset, capacity, builder_->CreateGlobalStringPtr("%f"), {fmtValue});
            }
            if (type.isPointer())
            {
                if (value->getType()->isIntegerTy())
                    value = builder_->CreateIntToPtr(value, charPtrType, "istr.ptr.cast");
                else if (value->getType()->isPointerTy() && value->getType() != charPtrType)
                    value = builder_->CreatePointerCast(value, charPtrType, "istr.ptr.cast");
                return appendFormattedWrite(buffer, offset, capacity, builder_->CreateGlobalStringPtr("%p"), {value});
            }
            if (type.isUInt() || type.kind == core::BuiltinTypeKind::Unknown)
            {
                auto *casted = castValue(value, type, core::TypeRef{core::BuiltinTypeKind::UInt, ""});
                return writeUnsigned(buffer, offset, casted);
            }
            auto *casted = castValue(value, type, core::TypeRef{core::BuiltinTypeKind::Long, ""});
            return writeSigned(buffer, offset, casted);
        };

        std::vector<llvm::Value *> embeddedValues;
        embeddedValues.reserve(expr.expressions.size());
        for (const auto &embedded : expr.expressions)
            embeddedValues.push_back(emitExpr(*embedded));

        llvm::Value *totalLength = zero64;
        for (std::size_t i = 0; i < expr.textSegments.size(); ++i)
        {
            const auto literalText = escapeString(expr.textSegments[i]);
            totalLength = builder_->CreateAdd(totalLength, llvm::ConstantInt::get(i64Type, literalText.size()), "istr.total.literal");
            if (i < expr.expressions.size())
                totalLength = builder_->CreateAdd(totalLength, lengthForValue(*expr.expressions[i], embeddedValues[i]), "istr.total.value");
        }

        auto *capacity = builder_->CreateAdd(totalLength, one64, "istr.capacity");
        auto *buffer = emitAlignedAlloc(capacity, "istr.buffer");
        llvm::Value *offset = zero64;

        for (std::size_t i = 0; i < expr.textSegments.size(); ++i)
        {
            const auto literalText = escapeString(expr.textSegments[i]);
            if (!literalText.empty())
            {
                auto *literalValue = builder_->CreateGlobalStringPtr(literalText);
                offset = appendBytes(buffer, offset, literalValue, llvm::ConstantInt::get(i64Type, literalText.size()));
            }
            if (i < expr.expressions.size())
                offset = writeValue(*expr.expressions[i], embeddedValues[i], buffer, offset, capacity);
        }

        auto *terminatorPtr = builder_->CreateGEP(i8Type, buffer, offset, "istr.term");
        builder_->CreateStore(llvm::ConstantInt::get(i8Type, 0), terminatorPtr);
        return buffer;
    }

    llvm::Value *CodeGenerator::emitGroupLiteralValue(const ast::ArrayLiteralExpr &expr, const core::TypeRef &targetType)
    {
        const auto &layout = requireClassLayoutByName(classes_, targetType.name, expr.location, "group literal");
        llvm::Value *result = llvm::UndefValue::get(layout.type);
        for (std::size_t i = 0; i < layout.fieldOrder.size(); ++i)
        {
            const auto &fieldName = layout.fieldOrder[i];
            const auto &fieldType = layout.fieldTypes.at(fieldName);
            auto *value = emitExpr(*expr.elements[i]);
            value = castValue(value, expr.elements[i]->inferredType, fieldType);
            result = builder_->CreateInsertValue(result, value, {static_cast<unsigned>(i)});
        }
        return result;
    }

    llvm::Value *CodeGenerator::emitArrayLiteralValue(const ast::ArrayLiteralExpr &expr, const core::TypeRef &targetType)
    {
        const auto elementType = makeArrayElementType(targetType);
        auto *elementLLVMType = toLLVMType(elementType);
        const auto elementSize = static_cast<std::uint64_t>(module_->getDataLayout().getTypeAllocSize(elementLLVMType));
        const auto count = static_cast<std::uint64_t>(expr.elements.size());
        const auto allocCount = static_cast<std::uint64_t>(targetType.hasArraySize ? targetType.arraySize : count);
        llvm::Value *dataPointer = llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(llvm::PointerType::get(context_, 0)));
        if (allocCount > 0)
        {
            auto *bytes = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), elementSize * allocCount);
            dataPointer = emitAlignedAlloc(bytes, "array.data");
            const auto arrayAlign = llvm::Align(std::max<std::uint64_t>(1, std::min<std::uint64_t>(64, module_->getDataLayout().getABITypeAlign(elementLLVMType).value())));
            builder_->CreateMemSet(dataPointer, llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 0), bytes, arrayAlign);
            auto *typedPointer = builder_->CreatePointerCast(dataPointer, llvm::PointerType::get(context_, 0));
            const auto elementAlign = llvm::Align(std::max<std::uint64_t>(1, std::min<std::uint64_t>(16, module_->getDataLayout().getABITypeAlign(elementLLVMType).value())));
            for (std::size_t i = 0; i < expr.elements.size(); ++i)
            {
                auto *elementPtr = builder_->CreateGEP(elementLLVMType, typedPointer, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), i));
                auto *value = emitExpr(*expr.elements[i]);
                value = castValue(value, expr.elements[i]->inferredType, elementType);
                builder_->CreateAlignedStore(value, elementPtr, elementAlign);
            }
        }
        llvm::Value *result = llvm::UndefValue::get(arrayType_);
        result = builder_->CreateInsertValue(result, dataPointer, {0});
        result = builder_->CreateInsertValue(result, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), allocCount), {1});
        result = builder_->CreateInsertValue(result, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), allocCount), {2});
        result = builder_->CreateInsertValue(result, llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 1), {3});
        return result;
    }

    llvm::Value *CodeGenerator::emitConstructorValue(const ast::ConstructorCallExpr &expr)
    {
        const auto &layout = requireClassLayoutByName(classes_, expr.targetType.name, expr.location, "constructor value");
        const std::string initName = expr.initializerMethod.empty() ? shortClassName(expr.targetType.name) : expr.initializerMethod;

        llvm::Value *value = emitDefaultClassValue(expr.targetType);

        if (!layout.methods.contains(initName))
        {
            if (!expr.arguments.empty())
                core::throwDiagnostic(expr.location, "initializer method '" + initName + "' not found for struct '" + expr.targetType.name + "'");
            return value;
        }

        const auto declIt = layout.methods.find(initName);
        if (declIt == layout.methods.end() || declIt->second == nullptr)
            core::throwDiagnostic(expr.location, "initializer method '" + initName + "' not found for struct '" + expr.targetType.name + "'");
        const auto *decl = declIt->second;
        const std::string methodKey = decl->isStatic ? (expr.targetType.name + "::" + initName)
                                                     : mangleMethodName(expr.targetType.name, initName);
        if (!functions_.contains(methodKey))
            core::throwDiagnostic(expr.location, "initializer method '" + initName + "' not found for struct '" + expr.targetType.name + "'");

        auto *temp = createEntryAlloca(currentFunction_, layout.type, initName + ".ctor.tmp");
        builder_->CreateStore(value, temp);

        auto calleeIt = functions_.find(methodKey);
        if (calleeIt == functions_.end())
            core::throwDiagnostic(expr.location, "missing initializer method in codegen: " + methodKey);
        auto *callee = calleeIt->second;

        std::vector<llvm::Value *> args;
        args.push_back(temp);

        const bool variadic = !decl->parameters.empty() && decl->parameters.back().isVariadic;
        const std::size_t fixedCount = variadic ? decl->parameters.size() - 1 : decl->parameters.size();

        for (std::size_t i = 0; i < fixedCount; ++i)
        {
            auto *arg = emitExpr(*expr.arguments[i]);
            arg = castValue(arg, expr.arguments[i]->inferredType, decl->parameters[i].type);
            args.push_back(arg);
        }

        if (variadic)
        {
            std::vector<llvm::Value *> packed;
            for (std::size_t i = fixedCount; i < expr.arguments.size(); ++i)
            {
                llvm::Value *v = emitExpr(*expr.arguments[i]);
                packed.push_back(emitRuntimeVariadicTag(*expr.arguments[i]));

                v = packRailVariadicPayload(v, expr.arguments[i]->inferredType, initName + ".ctor.varg", expr.arguments[i]->location);
                packed.push_back(v);
            }

            args.push_back(llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), packed.size() / 2));

            if (packed.empty())
            {
                args.push_back(llvm::ConstantPointerNull::get(
                    llvm::cast<llvm::PointerType>(llvm::PointerType::get(context_, 0))));
            }
            else
            {
                auto *arrayType = llvm::ArrayType::get(llvm::Type::getInt64Ty(context_), packed.size());
                auto *stackBuffer = createEntryAlloca(currentFunction_, arrayType, initName + ".ctor.vargs");
                auto *typedBase = builder_->CreateInBoundsGEP(
                    arrayType,
                    stackBuffer,
                    {llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0),
                     llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0)});

                for (std::size_t i = 0; i < packed.size(); ++i)
                {
                    auto *ptr = builder_->CreateGEP(
                        llvm::Type::getInt64Ty(context_),
                        typedBase,
                        llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), i));
                    builder_->CreateStore(packed[i], ptr);
                }

                args.push_back(builder_->CreatePointerCast(typedBase, llvm::PointerType::get(context_, 0)));
            }
        }

        builder_->CreateCall(callee, args);
        return builder_->CreateLoad(layout.type, temp, initName + ".ctor.value");
    }

    llvm::Value *CodeGenerator::emitDefaultClassValue(const core::TypeRef &targetType)
    {
        const auto &layout = requireClassLayoutByName(classes_, targetType.name, core::SourceLocation{"", 1, 1}, "default class value");

        if (currentFunction_ != nullptr && (!layout.fieldInitializers.empty() || hasRuntimeClassInitializers(targetType)))
        {
            auto *temp = createEntryAlloca(currentFunction_, layout.type, targetType.name + ".default.tmp");
            builder_->CreateStore(llvm::Constant::getNullValue(layout.type), temp);
            emitInitializeClassObject(temp, targetType);
            return builder_->CreateLoad(layout.type, temp, targetType.name + ".default.value");
        }

        llvm::Value *result = llvm::UndefValue::get(layout.type);
        for (std::size_t i = 0; i < layout.fieldOrder.size(); ++i)
        {
            const auto &fieldName = layout.fieldOrder[i];
            const auto &fieldType = layout.fieldTypes.at(fieldName);
            const ast::Expr *initializer = nullptr;
            if (const auto it = layout.fieldInitializers.find(fieldName); it != layout.fieldInitializers.end())
                initializer = it->second;
            auto *value = emitValueOrDefault(fieldType, initializer);
            result = builder_->CreateInsertValue(result, value, {static_cast<unsigned>(i)});
        }
        return result;
    }

    llvm::Value *CodeGenerator::emitValueOrDefault(const core::TypeRef &targetType, const ast::Expr *initializer)
    {
        if (initializer != nullptr)
        {
            if (targetType.isArray())
            {
                if (const auto *arrayLiteral = dynamic_cast<const ast::ArrayLiteralExpr *>(initializer))
                    return emitArrayLiteralValue(*arrayLiteral, targetType);
            }
            if (targetType.isMap())
            {
                if (const auto *mapLiteral = dynamic_cast<const ast::MapLiteralExpr *>(initializer))
                    return emitMapLiteralValue(*mapLiteral, targetType);
            }
            if (targetType.isMap())
            {
                const auto *map = dynamic_cast<const ast::MapLiteralExpr *>(initializer);
                if (map == nullptr || !map->entries.empty())
                    return nullptr;
                auto *dataPtrType = llvm::PointerType::get(context_, 0);
                auto *i64Type = llvm::Type::getInt64Ty(context_);
                auto *boolType = llvm::Type::getInt1Ty(context_);
                return llvm::ConstantStruct::get(mapType_,
                                                 llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(dataPtrType)),
                                                 llvm::ConstantInt::get(i64Type, 0),
                                                 llvm::ConstantInt::get(i64Type, 0),
                                                 llvm::ConstantInt::get(i64Type, 0),
                                                 llvm::ConstantInt::get(boolType, 0));
            }
            if (targetType.kind == core::BuiltinTypeKind::Class)
            {
                if (const auto *groupLiteral = dynamic_cast<const ast::ArrayLiteralExpr *>(initializer))
                {
                    const auto &klass = requireClassLayoutByName(classes_, targetType.name, initializer->location, "constant aggregate");
                    if (klass.isGroup)
                        return emitGroupLiteralValue(*groupLiteral, targetType);
                }
            }
            auto *value = emitExpr(*initializer);
            return castValue(value, initializer->inferredType, targetType);
        }

        if (targetType.isArray())
        {
            const auto allocCount = static_cast<std::uint64_t>(targetType.hasArraySize ? targetType.arraySize : 0);
            llvm::Value *dataPointer = llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(llvm::PointerType::get(context_, 0)));
            if (allocCount > 0)
            {
                const auto elementType = makeArrayElementType(targetType);
                auto *elementLLVMType = toLLVMType(elementType);
                const auto elementSize = static_cast<std::uint64_t>(module_->getDataLayout().getTypeAllocSize(elementLLVMType));
                auto *bytes = llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), elementSize * allocCount);
                dataPointer = emitAlignedAlloc(bytes, "array.default");
                const auto arrayAlign = llvm::Align(std::max<std::uint64_t>(1, std::min<std::uint64_t>(64, module_->getDataLayout().getABITypeAlign(elementLLVMType).value())));
                builder_->CreateMemSet(dataPointer, llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 0), bytes, arrayAlign);
            }
            llvm::Value *result = llvm::UndefValue::get(arrayType_);
            result = builder_->CreateInsertValue(result, dataPointer, {0});
            result = builder_->CreateInsertValue(result, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), allocCount), {1});
            result = builder_->CreateInsertValue(result, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), allocCount), {2});
            result = builder_->CreateInsertValue(result, llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 1), {3});
            return result;
        }
        if (targetType.kind == core::BuiltinTypeKind::Class)
            return emitDefaultClassValue(targetType);
        if (targetType.kind == core::BuiltinTypeKind::String)
            return builder_->CreateGlobalStringPtr("");
        return llvm::Constant::getNullValue(toLLVMType(targetType));
    }

    llvm::Constant *CodeGenerator::emitConstantDefaultValue(const core::TypeRef &targetType, const ast::Expr *initializer, const std::string &name)
    {
        if (targetType.isArray())
        {
            const auto elementType = makeArrayElementType(targetType);
            auto *elementLLVMType = toLLVMType(elementType);
            auto *dataPtrType = llvm::PointerType::get(context_, 0);
            auto *i64Type = llvm::Type::getInt64Ty(context_);
            auto *boolType = llvm::Type::getInt1Ty(context_);
            const auto fixedCount = static_cast<std::uint64_t>(targetType.hasArraySize ? targetType.arraySize : 0);

            std::vector<llvm::Constant *> elementConstants;
            if (initializer != nullptr)
            {
                const auto *array = dynamic_cast<const ast::ArrayLiteralExpr *>(initializer);
                if (array == nullptr)
                    return nullptr;
                elementConstants.reserve(targetType.hasArraySize ? targetType.arraySize : array->elements.size());
                for (std::size_t i = 0; i < array->elements.size(); ++i)
                {
                    auto *elementConstant = makeArrayConstantElement(context_, *module_, elementLLVMType, *array->elements[i], name + ".arr." + std::to_string(i));
                    if (elementConstant == nullptr)
                        return nullptr;
                    elementConstants.push_back(elementConstant);
                }
            }

            const auto allocCount = fixedCount != 0 ? fixedCount : static_cast<std::uint64_t>(elementConstants.size());
            const auto zeroValue = llvm::Constant::getNullValue(elementLLVMType);
            while (elementConstants.size() < allocCount)
                elementConstants.push_back(zeroValue);

            auto *nullData = llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(dataPtrType));
            llvm::Constant *dataPointer = nullData;
            if (allocCount > 0)
            {
                auto *arrTy = llvm::ArrayType::get(elementLLVMType, allocCount);
                auto *dataInit = llvm::ConstantArray::get(arrTy, elementConstants);
                auto *dataGlobal = new llvm::GlobalVariable(*module_, arrTy, false, llvm::GlobalValue::PrivateLinkage, dataInit, name + ".data");
                auto *zero = llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0);
                auto *typedPtr = llvm::ConstantExpr::getInBoundsGetElementPtr(arrTy, dataGlobal, llvm::ArrayRef<llvm::Constant *>{zero, zero});
                dataPointer = llvm::ConstantExpr::getPointerCast(typedPtr, dataPtrType);
            }

            return llvm::ConstantStruct::get(arrayType_, dataPointer,
                                             llvm::ConstantInt::get(i64Type, allocCount),
                                             llvm::ConstantInt::get(i64Type, allocCount),
                                             llvm::ConstantInt::get(boolType, 0));
        }

        if (initializer != nullptr)
        {
            if (targetType.kind == core::BuiltinTypeKind::Class)
            {
                if (const auto *groupLiteral = dynamic_cast<const ast::ArrayLiteralExpr *>(initializer))
                {
                    const auto &klass = requireClassLayoutByName(classes_, targetType.name, initializer->location, "constant aggregate");
                    std::vector<llvm::Constant *> fieldConstants;
                    fieldConstants.reserve(klass.fieldOrder.size());
                    for (std::size_t i = 0; i < klass.fieldOrder.size(); ++i)
                    {
                        const auto &fieldName = klass.fieldOrder[i];
                        auto *fieldConstant = emitConstantDefaultValue(klass.fieldTypes.at(fieldName), groupLiteral->elements[i].get(), name + ".grp." + std::to_string(i));
                        if (fieldConstant == nullptr)
                            return nullptr;
                        fieldConstants.push_back(fieldConstant);
                    }
                    return llvm::ConstantStruct::get(klass.type, fieldConstants);
                }
                return nullptr;
            }
            if (const auto *literal = dynamic_cast<const ast::IntegerLiteralExpr *>(initializer))
                return llvm::ConstantInt::get(toLLVMType(targetType), literal->value, !literal->forceUnsigned);
            if (const auto *literal = dynamic_cast<const ast::DoubleLiteralExpr *>(initializer))
                return llvm::ConstantFP::get(toLLVMType(targetType), literal->value);
            if (const auto *literal = dynamic_cast<const ast::BoolLiteralExpr *>(initializer))
                return llvm::ConstantInt::get(toLLVMType(targetType), literal->value ? 1 : 0, false);
            if (const auto *literal = dynamic_cast<const ast::CharLiteralExpr *>(initializer))
                return llvm::ConstantInt::get(toLLVMType(targetType), literal->value, false);
            if (const auto *literal = dynamic_cast<const ast::StringLiteralExpr *>(initializer))
            {
                if (targetType.kind == core::BuiltinTypeKind::String)
                {
                    auto *dataType = llvm::ArrayType::get(llvm::Type::getInt8Ty(context_), literal->value.size() + 1);
                    auto *dataInit = llvm::ConstantDataArray::getString(context_, escapeString(literal->value), true);
                    auto *dataGlobal = new llvm::GlobalVariable(*module_, dataType, true, llvm::GlobalValue::PrivateLinkage, dataInit, name + ".str.data");
                    auto *zero = llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0);
                    auto *typedPtr = llvm::ConstantExpr::getInBoundsGetElementPtr(dataType, dataGlobal, llvm::ArrayRef<llvm::Constant *>{zero, zero});
                    return llvm::ConstantExpr::getPointerCast(typedPtr, llvm::PointerType::get(context_, 0));
                }
                return makeArrayConstantElement(context_, *module_, toLLVMType(targetType), *literal, name + ".str");
            }
            return nullptr;
        }

        if (targetType.kind == core::BuiltinTypeKind::Class)
        {
            const auto location = initializer != nullptr ? initializer->location : core::SourceLocation{"", 1, 1};
            const auto &layout = requireClassLayoutByName(classes_, targetType.name, location, "constant class value");
            std::vector<llvm::Constant *> fieldConstants;
            fieldConstants.reserve(layout.fieldOrder.size());
            for (std::size_t i = 0; i < layout.fieldOrder.size(); ++i)
            {
                const auto &fieldName = layout.fieldOrder[i];
                const ast::Expr *fieldInit = nullptr;
                if (const auto it = layout.fieldInitializers.find(fieldName); it != layout.fieldInitializers.end())
                    fieldInit = it->second;
                auto *fieldConstant = emitConstantDefaultValue(layout.fieldTypes.at(fieldName), fieldInit, name + "." + fieldName);
                if (fieldConstant == nullptr)
                    fieldConstant = llvm::Constant::getNullValue(toLLVMType(layout.fieldTypes.at(fieldName)));
                fieldConstants.push_back(fieldConstant);
            }
            return llvm::ConstantStruct::get(layout.type, fieldConstants);
        }
        if (targetType.kind == core::BuiltinTypeKind::String)
            return builder_ != nullptr ? llvm::cast<llvm::Constant>(builder_->CreateGlobalStringPtr("")) : llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(llvm::PointerType::get(context_, 0)));
        return llvm::Constant::getNullValue(toLLVMType(targetType));
    }

    bool CodeGenerator::hasRuntimeClassInitializers(const core::TypeRef &classType)
    {
        if (!classType.isClass())
            return false;

        const auto &layout = requireClassLayoutByName(classes_, classType.name, core::SourceLocation{"", 1, 1}, "default class value");
        for (const auto &fieldName : layout.fieldOrder)
        {
            const auto fieldType = layout.fieldTypes.at(fieldName);
            const ast::Expr *fieldInit = nullptr;
            if (const auto it = layout.fieldInitializers.find(fieldName); it != layout.fieldInitializers.end())
                fieldInit = it->second;

            if (fieldInit != nullptr)
            {
                if (emitConstantDefaultValue(fieldType, fieldInit, classType.name + "." + fieldName + ".probe") == nullptr)
                    return true;
            }
            else if (fieldType.kind == core::BuiltinTypeKind::Class && hasRuntimeClassInitializers(fieldType))
            {
                return true;
            }
        }

        return false;
    }

    void CodeGenerator::emitInitializeClassObject(llvm::Value *objectPtr, const core::TypeRef &classType)
    {
        if (!classType.isClass())
            return;

        const auto &layout = requireClassLayoutByName(classes_, classType.name, core::SourceLocation{"", 1, 1}, "default class value");

        pushLocalScope();
        llvm::AllocaInst *selfAlloca = nullptr;
        if (currentFunction_ != nullptr)
        {
            selfAlloca = createEntryAlloca(currentFunction_, llvm::PointerType::get(context_, 0), classType.name + ".init.self");
            builder_->CreateStore(objectPtr, selfAlloca);
            declareLocal("self", selfAlloca, classType);
            declareLocal("this", selfAlloca, classType);
        }

        for (const auto &fieldName : layout.fieldOrder)
        {
            const auto fieldType = layout.fieldTypes.at(fieldName);
            const ast::Expr *fieldInit = nullptr;
            if (const auto it = layout.fieldInitializers.find(fieldName); it != layout.fieldInitializers.end())
                fieldInit = it->second;

            auto *fieldPtr = builder_->CreateStructGEP(
                layout.type,
                objectPtr,
                static_cast<unsigned>(layout.fieldIndices.at(fieldName)),
                fieldName + ".init.ptr");

            if (fieldInit != nullptr)
            {
                if (auto *constValue = emitConstantDefaultValue(fieldType, fieldInit, classType.name + "." + fieldName + ".const"))
                {
                    builder_->CreateStore(constValue, fieldPtr);
                    continue;
                }

                llvm::Value *runtimeValue = nullptr;

                if (fieldType.isArray())
                {
                    const auto *arrayLiteral = dynamic_cast<const ast::ArrayLiteralExpr *>(fieldInit);
                    if (arrayLiteral == nullptr)
                        core::throwDiagnostic(fieldInit->location, "array field initializers currently require an array literal");
                    runtimeValue = emitArrayLiteralValue(*arrayLiteral, fieldType);
                }
                else if (fieldType.kind == core::BuiltinTypeKind::Class)
                {
                    if (const auto *groupLiteral = dynamic_cast<const ast::ArrayLiteralExpr *>(fieldInit))
                    {
                        runtimeValue = emitGroupLiteralValue(*groupLiteral, fieldType);
                    }
                    else
                    {
                        runtimeValue = emitExpr(*fieldInit);
                        runtimeValue = castValue(runtimeValue, fieldInit->inferredType, fieldType);
                    }
                }
                else
                {
                    runtimeValue = emitExpr(*fieldInit);
                    runtimeValue = castValue(runtimeValue, fieldInit->inferredType, fieldType);
                }

                builder_->CreateStore(runtimeValue, fieldPtr);
                continue;
            }

            if (fieldType.kind == core::BuiltinTypeKind::Class)
            {
                builder_->CreateStore(llvm::Constant::getNullValue(toLLVMType(fieldType)), fieldPtr);
                emitInitializeClassObject(fieldPtr, fieldType);
                continue;
            }

            builder_->CreateStore(llvm::Constant::getNullValue(toLLVMType(fieldType)), fieldPtr);
        }

        popLocalScope();
    }

    void CodeGenerator::emitModuleRuntimeInitializers(ast::Program &program)
    {
        bool needsRuntimeInit = false;

        for (const auto &decl : program.declarations)
        {
            if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(decl.get()))
            {
                if (klass->isStatic)
                {
                    core::TypeRef type{};
                    type.kind = core::BuiltinTypeKind::Class;
                    type.name = klass->name;
                    if (hasRuntimeClassInitializers(type))
                    {
                        needsRuntimeInit = true;
                        break;
                    }
                }
            }
        }

        if (!needsRuntimeInit)
        {
            for (const auto &decl : program.declarations)
            {
                auto *global = dynamic_cast<ast::GlobalVarDecl *>(decl.get());
                if (!global)
                    continue;

                const auto storageType = global->type.kind == core::BuiltinTypeKind::Unknown
                                             ? core::TypeRef{
                                                   core::BuiltinTypeKind::UInt,
                                                   "",
                                                   core::BuiltinTypeKind::Unknown,
                                                   "",
                                                   false,
                                                   0,
                                                   0}
                                             : global->type;
                if (emitConstantDefaultValue(storageType, global->initializer.get(), global->name + ".probe") == nullptr)
                {
                    needsRuntimeInit = true;
                    break;
                }
            }
        }

        if (!needsRuntimeInit)
            return;

        auto *fnType = llvm::FunctionType::get(llvm::Type::getVoidTy(context_), false);
        auto *initFn = llvm::Function::Create(fnType, llvm::GlobalValue::InternalLinkage, "__rail_module_init", module_.get());
        auto *entry = llvm::BasicBlock::Create(context_, "entry", initFn);
        builder_->SetInsertPoint(entry);

        currentFunction_ = initFn;
        currentClass_ = nullptr;
        localScopes_.clear();
        localTypeScopes_.clear();
        pushLocalScope();

        for (const auto &decl : program.declarations)
        {
            if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(decl.get()))
            {
                if (!klass->isStatic)
                    continue;

                core::TypeRef type{};
                type.kind = core::BuiltinTypeKind::Class;
                type.name = klass->name;

                if (!hasRuntimeClassInitializers(type))
                    continue;

                const auto &layout = requireClassLayoutByName(classes_, klass->name, klass->location, "static field init");
                if (layout.staticInstance != nullptr)
                    emitInitializeClassObject(layout.staticInstance, type);
            }
        }

        for (auto &decl : program.declarations)
        {
            auto *global = dynamic_cast<ast::GlobalVarDecl *>(decl.get());
            if (global == nullptr || global->isExtern || global->initializer == nullptr)
                continue;

            const auto storageType = global->type.kind == core::BuiltinTypeKind::Unknown
                                         ? core::TypeRef{core::BuiltinTypeKind::UInt, ""}
                                         : global->type;

            if (emitConstantDefaultValue(storageType, global->initializer.get(), global->name + ".probe") != nullptr)
                continue;

            llvm::Value *value = nullptr;

            if (storageType.isArray())
            {
                const auto *arrayLiteral = dynamic_cast<const ast::ArrayLiteralExpr *>(global->initializer.get());
                if (arrayLiteral == nullptr)
                    core::throwDiagnostic(global->location, "global array initializers currently require an array literal");
                value = emitArrayLiteralValue(*arrayLiteral, storageType);
            }
            else if (storageType.kind == core::BuiltinTypeKind::Class)
            {
                if (const auto *groupLiteral = dynamic_cast<const ast::ArrayLiteralExpr *>(global->initializer.get()))
                {
                    value = emitGroupLiteralValue(*groupLiteral, storageType);
                }
                else
                {
                    value = emitExpr(*global->initializer);
                    value = castValue(value, global->initializer->inferredType, storageType);
                }
            }
            else
            {
                value = emitExpr(*global->initializer);
                value = castValue(value, global->initializer->inferredType, storageType);
            }

            if (const auto globalIt = globals_.find(global->name); globalIt != globals_.end())
                builder_->CreateStore(value, globalIt->second);
            else
                core::throwDiagnostic(global->location, "missing global storage in codegen: " + global->name);
        }

        popLocalScope();
        builder_->CreateRetVoid();

        llvm::appendToGlobalCtors(*module_, initFn, 65535);
    }


    llvm::Value *CodeGenerator::emitMapLiteralValue(const ast::MapLiteralExpr &expr, const core::TypeRef &targetType)
    {
        llvm::Value *result = llvm::UndefValue::get(mapType_);
        result = builder_->CreateInsertValue(result, llvm::ConstantPointerNull::get(llvm::PointerType::get(context_, 0)), {0});
        result = builder_->CreateInsertValue(result, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0), {1});
        result = builder_->CreateInsertValue(result, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0), {2});
        result = builder_->CreateInsertValue(result, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0), {3});
        result = builder_->CreateInsertValue(result, llvm::ConstantInt::get(llvm::Type::getInt1Ty(context_), 0), {4});
        if (expr.entries.empty())
            return result;

        auto *mapAlloca = createEntryAlloca(currentFunction_, mapType_, "map.literal.tmp");
        builder_->CreateStore(result, mapAlloca);
        auto keyType = targetType.mapKeyType();
        auto valueType = targetType.mapValueType();
        for (const auto &entry : expr.entries)
        {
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
                emitMapInsertOrAssign(mapAlloca, targetType, keyValue, keyTag, mappedValue);
            }
            else
            {
                emitMapEraseKey(mapAlloca, targetType, keyValue, keyTag);
            }
        }
        return builder_->CreateLoad(mapType_, mapAlloca, "map.literal.out");
    }

    llvm::Value *CodeGenerator::emitMapBucketsPointer(llvm::Value *mapAddress)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), mapType_, 0);
        auto *ptr = internal::emitStructFieldAddress(*builder_, mapType_, mapAddress, 0, "map.buckets.ptr");
        return internal::emitLoad(*builder_, llvm::PointerType::get(context_, 0), ptr, facts, "map.buckets");
    }

    llvm::Value *CodeGenerator::emitMapSizeValue(llvm::Value *mapAddress)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), mapType_, 1);
        auto *ptr = internal::emitStructFieldAddress(*builder_, mapType_, mapAddress, 1, "map.size.ptr");
        return internal::emitLoad(*builder_, llvm::Type::getInt64Ty(context_), ptr, facts, "map.size");
    }

    llvm::Value *CodeGenerator::emitMapCapacityValue(llvm::Value *mapAddress)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), mapType_, 2);
        auto *ptr = internal::emitStructFieldAddress(*builder_, mapType_, mapAddress, 2, "map.cap.ptr");
        return internal::emitLoad(*builder_, llvm::Type::getInt64Ty(context_), ptr, facts, "map.cap");
    }

    llvm::Value *CodeGenerator::emitMapUsedValue(llvm::Value *mapAddress)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), mapType_, 3);
        auto *ptr = internal::emitStructFieldAddress(*builder_, mapType_, mapAddress, 3, "map.used.ptr");
        return internal::emitLoad(*builder_, llvm::Type::getInt64Ty(context_), ptr, facts, "map.used");
    }

    llvm::Value *CodeGenerator::emitMapOwnedValue(llvm::Value *mapAddress)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), mapType_, 4);
        auto *ptr = internal::emitStructFieldAddress(*builder_, mapType_, mapAddress, 4, "map.owned.ptr");
        return internal::emitLoad(*builder_, llvm::Type::getInt1Ty(context_), ptr, facts, "map.owned");
    }

    void CodeGenerator::storeMapBucketsValue(llvm::Value *mapAddress, llvm::Value *value)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), mapType_, 0);
        auto *ptr = internal::emitStructFieldAddress(*builder_, mapType_, mapAddress, 0, "map.buckets.store.ptr");
        internal::emitStore(*builder_, value, ptr, facts);
    }

    void CodeGenerator::storeMapSizeValue(llvm::Value *mapAddress, llvm::Value *value)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), mapType_, 1);
        auto *ptr = internal::emitStructFieldAddress(*builder_, mapType_, mapAddress, 1, "map.size.store.ptr");
        internal::emitStore(*builder_, value, ptr, facts);
    }

    void CodeGenerator::storeMapCapacityValue(llvm::Value *mapAddress, llvm::Value *value)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), mapType_, 2);
        auto *ptr = internal::emitStructFieldAddress(*builder_, mapType_, mapAddress, 2, "map.cap.store.ptr");
        internal::emitStore(*builder_, value, ptr, facts);
    }

    void CodeGenerator::storeMapUsedValue(llvm::Value *mapAddress, llvm::Value *value)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), mapType_, 3);
        auto *ptr = internal::emitStructFieldAddress(*builder_, mapType_, mapAddress, 3, "map.used.store.ptr");
        internal::emitStore(*builder_, value, ptr, facts);
    }

    void CodeGenerator::storeMapOwnedValue(llvm::Value *mapAddress, llvm::Value *value)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), mapType_, 4);
        auto *ptr = internal::emitStructFieldAddress(*builder_, mapType_, mapAddress, 4, "map.owned.store.ptr");
        internal::emitStore(*builder_, value, ptr, facts);
    }

    llvm::Value *CodeGenerator::emitArrayDataPointer(llvm::Value *arrayAddress, const core::TypeRef &arrayType)
    {
        auto *arrayLLVMType = llvm::cast<llvm::StructType>(toLLVMType(arrayType));
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), arrayLLVMType, 0);
        auto *dataPtr = internal::emitStructFieldAddress(*builder_, arrayLLVMType, arrayAddress, 0, "array.data.ptr");
        return internal::emitLoad(*builder_, llvm::PointerType::get(context_, 0), dataPtr, facts, "array.data");
    }

    llvm::Value *CodeGenerator::emitArraySizeValue(llvm::Value *arrayAddress)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), arrayType_, 1);
        auto *sizePtr = internal::emitStructFieldAddress(*builder_, arrayType_, arrayAddress, 1, "array.size.ptr");
        auto *load = internal::emitLoad(*builder_, llvm::Type::getInt64Ty(context_), sizePtr, facts, "array.size");

        // OPTIMIZATION: annotate the size load with !range [0, INT64_MAX+1).
        //
        // Array sizes are semantically non-negative (they are element counts).
        // Without this metadata LLVM treats the i64 value as potentially
        // negative, which means:
        //   - ICmpSLT / ICmpSLE comparisons against the size cannot be
        //     rewritten as ICmpULT, so IndVarSimplify picks a signed trip
        //     count and emits signed overflow checks in the loop header.
        //   - The vectorizer inserts a "trip count >= 0" guard before the
        //     vectorized body, adding an extra branch to the preheader.
        //   - GVN/LICM must be conservative about hoisting expressions that
        //     depend on the size.
        //
        // With !range [0, 9223372036854775808) LLVM knows the value fits in
        // [0, INT64_MAX], treats it as effectively unsigned, and can eliminate
        // the guards above.  This is always correct: the runtime never stores
        // a negative size.
        llvm::MDBuilder mdBuilder(context_);
        auto *rangeMetadata = mdBuilder.createRange(
            llvm::APInt(64, 0),
            llvm::APInt(64, static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1ULL));
        load->setMetadata(llvm::LLVMContext::MD_range, rangeMetadata);

        return load;
    }

    llvm::Value *CodeGenerator::emitArrayCapacityValue(llvm::Value *arrayAddress)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), arrayType_, 2);
        auto *capacityPtr = internal::emitStructFieldAddress(*builder_, arrayType_, arrayAddress, 2, "array.cap.ptr");
        return internal::emitLoad(*builder_, llvm::Type::getInt64Ty(context_), capacityPtr, facts, "array.cap");
    }

    llvm::Value *CodeGenerator::emitArrayOwnedValue(llvm::Value *arrayAddress)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), arrayType_, 3);
        auto *ownedPtr = internal::emitStructFieldAddress(*builder_, arrayType_, arrayAddress, 3, "array.owned.ptr");
        return internal::emitLoad(*builder_, llvm::Type::getInt1Ty(context_), ownedPtr, facts, "array.owned");
    }

    void CodeGenerator::storeArraySizeValue(llvm::Value *arrayAddress, llvm::Value *value)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), arrayType_, 1);
        auto *sizePtr = internal::emitStructFieldAddress(*builder_, arrayType_, arrayAddress, 1, "array.size.store.ptr");
        internal::emitStore(*builder_, value, sizePtr, facts);
    }

    void CodeGenerator::storeArrayCapacityValue(llvm::Value *arrayAddress, llvm::Value *value)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), arrayType_, 2);
        auto *capacityPtr = internal::emitStructFieldAddress(*builder_, arrayType_, arrayAddress, 2, "array.cap.store.ptr");
        internal::emitStore(*builder_, value, capacityPtr, facts);
    }

    void CodeGenerator::storeArrayOwnedValue(llvm::Value *arrayAddress, llvm::Value *value)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), arrayType_, 3);
        auto *ownedPtr = internal::emitStructFieldAddress(*builder_, arrayType_, arrayAddress, 3, "array.owned.store.ptr");
        internal::emitStore(*builder_, value, ownedPtr, facts);
    }

    void CodeGenerator::storeArrayDataValue(llvm::Value *arrayAddress, llvm::Value *value)
    {
        const auto facts = internal::makeFieldPointerFacts(module_->getDataLayout(), arrayType_, 0);
        auto *dataPtr = internal::emitStructFieldAddress(*builder_, arrayType_, arrayAddress, 0, "array.data.store.ptr");
        internal::emitStore(*builder_, value, dataPtr, facts);
    }


}
