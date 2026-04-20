#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>

#include <llvm/IR/Constants.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/IntrinsicInst.h>
#include <llvm/IR/Operator.h>
#include <llvm/IR/Value.h>
#include <llvm/Support/Alignment.h>

namespace rail::codegen::internal
{
    struct PointerFacts
    {
        llvm::MaybeAlign align{};
        bool nonNull{false};
        bool internal{false};
        bool owned{false};
        std::optional<std::uint64_t> dereferenceableBytes{};
    };

    [[nodiscard]] inline llvm::MaybeAlign clampAlignment(std::uint64_t value, std::uint64_t cap = 64)
    {
        if (value == 0)
            return llvm::MaybeAlign();

        auto capped = std::min<std::uint64_t>(cap, value);
        auto effective = std::uint64_t{1};
        while ((effective << 1) != 0 && (effective << 1) <= capped)
            effective <<= 1;
        return llvm::MaybeAlign(effective);
    }

    [[nodiscard]] inline llvm::MaybeAlign abiAlignmentForType(const llvm::DataLayout &layout,
                                                              llvm::Type *type,
                                                              std::uint64_t cap = 64)
    {
        if (type == nullptr || type->isVoidTy() || !type->isSized())
            return llvm::MaybeAlign();
        return clampAlignment(layout.getABITypeAlign(type).value(), cap);
    }

    [[nodiscard]] inline PointerFacts mergePointerFacts(const PointerFacts &lhs, const PointerFacts &rhs)
    {
        PointerFacts out{};
        if (lhs.align && rhs.align)
            out.align = llvm::MaybeAlign(std::min(lhs.align->value(), rhs.align->value()));
        else if (lhs.align)
            out.align = lhs.align;
        else
            out.align = rhs.align;

        out.nonNull = lhs.nonNull && rhs.nonNull;
        out.internal = lhs.internal && rhs.internal;
        out.owned = lhs.owned && rhs.owned;
        if (lhs.dereferenceableBytes && rhs.dereferenceableBytes)
            out.dereferenceableBytes = std::min(*lhs.dereferenceableBytes, *rhs.dereferenceableBytes);
        else if (lhs.dereferenceableBytes)
            out.dereferenceableBytes = lhs.dereferenceableBytes;
        else
            out.dereferenceableBytes = rhs.dereferenceableBytes;
        return out;
    }

    [[nodiscard]] inline PointerFacts makeFieldPointerFacts(const llvm::DataLayout &layout,
                                                            llvm::StructType *owner,
                                                            unsigned fieldIndex)
    {
        PointerFacts facts{};
        if (owner == nullptr || fieldIndex >= owner->getNumElements())
            return facts;
        facts.align = abiAlignmentForType(layout, owner->getElementType(fieldIndex));
        return facts;
    }

    [[nodiscard]] inline PointerFacts makeInternalOwnedBufferFacts(const llvm::DataLayout &layout,
                                                                   llvm::Type *pointee,
                                                                   std::uint64_t cap = 64)
    {
        PointerFacts facts{};
        const auto abiAlign = abiAlignmentForType(layout, pointee, cap);
        const auto preferred = clampAlignment(64, 64);
        if (abiAlign && preferred)
            facts.align = llvm::MaybeAlign(std::max(abiAlign->value(), preferred->value()));
        else if (preferred)
            facts.align = preferred;
        else
            facts.align = abiAlign;
        facts.internal = true;
        facts.owned = true;
        facts.nonNull = false;
        return facts;
    }

    [[nodiscard]] inline PointerFacts makeAlignedAllocationFacts(std::uint64_t alignment,
                                                                 bool internal = true,
                                                                 bool owned = true)
    {
        PointerFacts facts{};
        facts.align = clampAlignment(alignment, alignment);
        facts.internal = internal;
        facts.owned = owned;
        return facts;
    }

    [[nodiscard]] inline PointerFacts strengthenTransferFacts(const llvm::DataLayout &layout,
                                                               PointerFacts facts,
                                                               llvm::Type *pointeeHint = nullptr,
                                                               bool preferInternalBufferFloor = false,
                                                               std::uint64_t internalFloor = 16,
                                                               std::uint64_t cap = 64)
    {
        if (pointeeHint != nullptr)
        {
            if (auto abiAlign = abiAlignmentForType(layout, pointeeHint, cap))
            {
                if (facts.align)
                    facts.align = llvm::MaybeAlign(std::max(facts.align->value(), abiAlign->value()));
                else
                    facts.align = abiAlign;
            }
        }

        if (preferInternalBufferFloor)
        {
            if (auto floorAlign = clampAlignment(internalFloor, cap))
            {
                if (facts.align)
                    facts.align = llvm::MaybeAlign(std::max(facts.align->value(), floorAlign->value()));
                else
                    facts.align = floorAlign;
            }
        }

        return facts;
    }

    [[nodiscard]] inline PointerFacts derivePointerFactsFromValue(const llvm::DataLayout &layout,
                                                                  llvm::Value *value,
                                                                  llvm::Type *pointeeHint = nullptr,
                                                                  unsigned depth = 0)
    {
        PointerFacts facts{};
        if (value == nullptr || depth > 16 || !value->getType()->isPointerTy())
            return facts;

        auto degradeForDynamicOffset = [&](PointerFacts baseFacts, llvm::Type *fallbackType) -> PointerFacts
        {
            if (auto abiAlign = abiAlignmentForType(layout, fallbackType))
            {
                if (baseFacts.align)
                    baseFacts.align = llvm::MaybeAlign(std::min(baseFacts.align->value(), abiAlign->value()));
                else
                    baseFacts.align = abiAlign;
            }
            else
            {
                baseFacts.align.reset();
            }
            baseFacts.dereferenceableBytes.reset();
            return baseFacts;
        };

        if (llvm::isa<llvm::ConstantPointerNull>(value))
        {
            if (pointeeHint != nullptr)
                facts.align = abiAlignmentForType(layout, pointeeHint);
            return facts;
        }

        if (auto *global = llvm::dyn_cast<llvm::GlobalVariable>(value))
        {
            facts.nonNull = true;
            const auto globalAlign = global->getAlign();
            facts.align = globalAlign ? clampAlignment(globalAlign->value())
                                      : abiAlignmentForType(layout, global->getValueType());
            if (global->getValueType()->isSized())
                facts.dereferenceableBytes = layout.getTypeAllocSize(global->getValueType());
            return facts;
        }

        if (auto *argument = llvm::dyn_cast<llvm::Argument>(value))
        {
            (void)argument;
            if (pointeeHint != nullptr)
                facts.align = abiAlignmentForType(layout, pointeeHint);
            return facts;
        }

        if (auto *call = llvm::dyn_cast<llvm::CallBase>(value))
        {
            if (auto retAlign = call->getRetAlign())
                facts.align = clampAlignment(retAlign->value());
            if (call->hasRetAttr(llvm::Attribute::NonNull))
                facts.nonNull = true;
            if (call->hasRetAttr(llvm::Attribute::Dereferenceable))
                facts.dereferenceableBytes = call->getRetDereferenceableBytes();

            if (auto *callee = call->getCalledFunction())
            {
                const auto calleeName = callee->getName();
                if (calleeName == "aligned_alloc")
                {
                    auto alignedFacts = makeAlignedAllocationFacts(64);
                    alignedFacts.nonNull = call->hasRetAttr(llvm::Attribute::NonNull);
                    if (facts.align)
                        alignedFacts.align = llvm::MaybeAlign(std::max(alignedFacts.align->value(), facts.align->value()));
                    return alignedFacts;
                }
            }
            return facts;
        }

        if (auto *phi = llvm::dyn_cast<llvm::PHINode>(value))
        {
            bool first = true;
            for (unsigned i = 0; i < phi->getNumIncomingValues(); ++i)
            {
                auto incoming = derivePointerFactsFromValue(layout, phi->getIncomingValue(i), pointeeHint, depth + 1);
                if (first)
                {
                    facts = incoming;
                    first = false;
                }
                else
                {
                    facts = mergePointerFacts(facts, incoming);
                }
            }
            return facts;
        }

        if (auto *select = llvm::dyn_cast<llvm::SelectInst>(value))
        {
            auto trueFacts = derivePointerFactsFromValue(layout, select->getTrueValue(), pointeeHint, depth + 1);
            auto falseFacts = derivePointerFactsFromValue(layout, select->getFalseValue(), pointeeHint, depth + 1);
            return mergePointerFacts(trueFacts, falseFacts);
        }

        if (auto *cast = llvm::dyn_cast<llvm::CastInst>(value))
        {
            if (llvm::isa<llvm::IntToPtrInst>(cast))
                return facts;
            return derivePointerFactsFromValue(layout, cast->getOperand(0), pointeeHint, depth + 1);
        }

        if (auto *constantExpr = llvm::dyn_cast<llvm::ConstantExpr>(value))
        {
            if (constantExpr->isCast())
                return derivePointerFactsFromValue(layout, constantExpr->getOperand(0), pointeeHint, depth + 1);
        }

        auto handleGEP = [&](auto *gep) -> PointerFacts
        {
            auto baseFacts = derivePointerFactsFromValue(layout, gep->getPointerOperand(), pointeeHint, depth + 1);

            llvm::APInt constantOffset(64, 0, false);
            if (gep->accumulateConstantOffset(layout, constantOffset))
            {
                if (baseFacts.align)
                    baseFacts.align = llvm::commonAlignment(*baseFacts.align, constantOffset.getZExtValue());
                if (baseFacts.dereferenceableBytes)
                {
                    const auto offsetBytes = constantOffset.getZExtValue();
                    if (offsetBytes <= *baseFacts.dereferenceableBytes)
                        baseFacts.dereferenceableBytes = *baseFacts.dereferenceableBytes - offsetBytes;
                    else
                        baseFacts.dereferenceableBytes = 0;
                }
                return baseFacts;
            }

            auto *fallbackType = pointeeHint != nullptr ? pointeeHint : gep->getSourceElementType();
            return degradeForDynamicOffset(baseFacts, fallbackType);
        };

        if (auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(value))
            return handleGEP(gep);
        if (auto *gepOp = llvm::dyn_cast<llvm::GEPOperator>(value))
            return handleGEP(gepOp);

        if (auto *load = llvm::dyn_cast<llvm::LoadInst>(value))
        {
            if (load->getType()->isPointerTy())
            {
                auto tryDeriveFromStorage = [&](llvm::Value *storage) -> std::optional<PointerFacts>
                {
                    if (storage == nullptr)
                        return std::nullopt;

                    bool sawStore = false;
                    bool sawUnsupportedUser = false;
                    bool first = true;
                    PointerFacts merged{};

                    for (llvm::User *user : storage->users())
                    {
                        if (user == load)
                            continue;

                        if (auto *store = llvm::dyn_cast<llvm::StoreInst>(user))
                        {
                            if (store->getPointerOperand() != storage)
                                continue;
                            auto incomingFacts = derivePointerFactsFromValue(layout, store->getValueOperand(), pointeeHint, depth + 1);
                            if (first)
                            {
                                merged = incomingFacts;
                                first = false;
                            }
                            else
                            {
                                merged = mergePointerFacts(merged, incomingFacts);
                            }
                            sawStore = true;
                            continue;
                        }

                        if (llvm::isa<llvm::LoadInst>(user))
                            continue;

                        if (auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(user))
                        {
                            switch (intrinsic->getIntrinsicID())
                            {
                            case llvm::Intrinsic::lifetime_start:
                            case llvm::Intrinsic::lifetime_end:
                            case llvm::Intrinsic::dbg_declare:
                            case llvm::Intrinsic::dbg_value:
                            case llvm::Intrinsic::dbg_assign:
                                continue;
                            default:
                                break;
                            }
                        }

                        sawUnsupportedUser = true;
                        break;
                    }

                    if (!sawStore || sawUnsupportedUser)
                        return std::nullopt;

                    const bool preferInternalFloor = merged.internal || merged.owned;
                    return strengthenTransferFacts(layout, merged, pointeeHint, preferInternalFloor, 16, 64);
                };

                if (auto *alloca = llvm::dyn_cast<llvm::AllocaInst>(load->getPointerOperand()))
                {
                    if (auto storedFacts = tryDeriveFromStorage(alloca))
                        return *storedFacts;
                }

                if (pointeeHint != nullptr)
                    facts.align = abiAlignmentForType(layout, pointeeHint);
                return facts;
            }
            facts.align = clampAlignment(load->getAlign().value());
            return facts;
        }

        if (pointeeHint != nullptr)
            facts.align = abiAlignmentForType(layout, pointeeHint);
        return facts;
    }
}
