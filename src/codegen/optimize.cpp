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
 *   Optimization pipeline setup and pass scheduling for generated LLVM modules.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * Optimization guide:
 *   - Contains the compiler-managed optimization pipeline and pass configuration.
 *   - Comments describe intent rather than LLVM internals so Rail-specific optimization policy remains easy to audit.
 *   - Prefer documenting why a pass exists here when the benefit is language-specific or ABI-sensitive.
 */

#include "unit.hpp"
#include "detail.hpp"

#include <llvm/Transforms/AggressiveInstCombine/AggressiveInstCombine.h>
#include <llvm/Transforms/IPO/AlwaysInliner.h>
#include <llvm/Transforms/InstCombine/InstCombine.h>
#include <llvm/Transforms/Scalar/ADCE.h>
#include <llvm/Transforms/Scalar/CorrelatedValuePropagation.h>
#include <llvm/Transforms/Scalar/DeadStoreElimination.h>
#include <llvm/Transforms/Scalar/EarlyCSE.h>
#include <llvm/Transforms/Scalar/GVN.h>
#include <llvm/Transforms/Scalar/InferAlignment.h>
#include <llvm/Transforms/Scalar/JumpThreading.h>
#include <llvm/Transforms/Scalar/Reassociate.h>
#include <llvm/Transforms/Scalar/SimplifyCFG.h>
#include <llvm/Transforms/Scalar/SROA.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/IR/InstrTypes.h>
#include <llvm/Config/llvm-config.h>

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
        [[nodiscard]] llvm::OptimizationLevel toLLVMOptimizationLevel(OptimizationMode mode)
        {
            switch (mode)
            {
            case OptimizationMode::O1:
                return llvm::OptimizationLevel::O1;
            case OptimizationMode::O2:
                return llvm::OptimizationLevel::O2;
            case OptimizationMode::O3:
            case OptimizationMode::Ox:
                return llvm::OptimizationLevel::O3;
            case OptimizationMode::None:
            case OptimizationMode::O0:
            default:
                return llvm::OptimizationLevel::O0;
            }
        }

        [[nodiscard]] bool isAtLeastO1(OptimizationMode mode)
        {
            return mode == OptimizationMode::O1 || mode == OptimizationMode::O2 || mode == OptimizationMode::O3 || mode == OptimizationMode::Ox;
        }

        [[nodiscard]] bool isAtLeastO2(OptimizationMode mode)
        {
            return mode == OptimizationMode::O2 || mode == OptimizationMode::O3 || mode == OptimizationMode::Ox;
        }

        [[nodiscard]] bool isAtLeastO3(OptimizationMode mode)
        {
            return mode == OptimizationMode::O3 || mode == OptimizationMode::Ox;
        }

        [[nodiscard]] bool isOx(OptimizationMode mode)
        {
            return mode == OptimizationMode::Ox;
        }

        enum class OptimizationTier
        {
            Baseline,
            Mid,
            Aggressive,
        };

        [[nodiscard]] OptimizationTier classifyTier(OptimizationMode mode, bool aggressiveFlag)
        {
            if (mode == OptimizationMode::Ox || aggressiveFlag)
                return OptimizationTier::Aggressive;
            if (mode == OptimizationMode::O2 || mode == OptimizationMode::O3)
                return OptimizationTier::Mid;
            return OptimizationTier::Baseline;
        }

        [[nodiscard]] bool isSmallAlwaysInlineCandidate(const llvm::Function &function, bool aggressive)
        {
            if (function.isDeclaration() || function.hasFnAttribute(llvm::Attribute::NoInline))
                return false;
            if (!function.hasLocalLinkage() || function.hasAddressTaken())
                return false;
            if (function.isVarArg())
                return false;

            std::size_t blockCount = 0;
            std::size_t instructionCount = 0;
            std::size_t callCount = 0;
            for (const auto &block : function)
            {
                ++blockCount;
                // Retune the always-inline promotion back toward "wrapper-sized"
                // helpers only. The previous widened limits helped some accessor
                // cases, but they also started forcing medium helpers into hot
                // paths, which can cost more in icache pressure than the saved call.
                if (blockCount > (aggressive ? 8u : 4u))
                    return false;
                for (const auto &inst : block)
                {
                    ++instructionCount;
                    if (instructionCount > (aggressive ? 64u : 32u))
                        return false;
                    if (const auto *call = llvm::dyn_cast<llvm::CallBase>(&inst))
                    {
                        const auto *callee = call->getCalledFunction();
                        if (callee == &function)
                            return false;
                        if (callee == nullptr || !callee->isIntrinsic())
                        {
                            ++callCount;
                            if (callCount > (aggressive ? 2u : 1u))
                                return false;
                        }
                    }
                }
            }
            return instructionCount > 0;
        }

        [[nodiscard]] bool isInlineHintCandidate(const llvm::Function &function, bool aggressive)
        {
            if (function.isDeclaration() || function.hasFnAttribute(llvm::Attribute::NoInline))
                return false;
            if (!function.hasLocalLinkage() || function.hasAddressTaken())
                return false;
            if (function.isVarArg())
                return false;

            std::size_t blockCount = 0;
            std::size_t instructionCount = 0;
            std::size_t callCount = 0;
            for (const auto &block : function)
            {
                ++blockCount;
                if (blockCount > (aggressive ? 10u : 6u))
                    return false;
                for (const auto &inst : block)
                {
                    ++instructionCount;
                    if (instructionCount > (aggressive ? 80u : 40u))
                        return false;
                    if (const auto *call = llvm::dyn_cast<llvm::CallBase>(&inst))
                    {
                        const auto *callee = call->getCalledFunction();
                        if (callee == &function)
                            return false;
                        if (callee == nullptr || !callee->isIntrinsic())
                        {
                            ++callCount;
                            if (callCount > (aggressive ? 3u : 2u))
                                return false;
                        }
                    }
                }
            }
            return instructionCount > 0;
        }
    }

    void CodeGenerator::optimizeModule(llvm::TargetMachine &targetMachine)
    {
        module_->setDataLayout(targetMachine.createDataLayout());
        module_->setTargetTriple(targetMachine.getTargetTriple());

        const auto level = toLLVMOptimizationLevel(optimizationMode_);
        const bool baselineDebugPipeline = optimizationMode_ == OptimizationMode::None;
        const bool o0Pipeline = optimizationMode_ == OptimizationMode::O0 || baselineDebugPipeline;
        const bool atLeastO1 = isAtLeastO1(optimizationMode_);
        const bool atLeastO2 = isAtLeastO2(optimizationMode_);
        const bool atLeastO3 = isAtLeastO3(optimizationMode_);
        const auto tier = classifyTier(optimizationMode_, aggressiveOptimize_);
        const bool aggressiveTier = tier == OptimizationTier::Aggressive;
        const bool midTier = tier == OptimizationTier::Mid || aggressiveTier;

        const auto targetCpu = targetMachine.getTargetCPU().str();
        const auto targetFeatures = targetMachine.getTargetFeatureString().str();
        for (auto &function : *module_)
        {
            if (function.isDeclaration())
                continue;
            if (!targetCpu.empty())
            {
                function.addFnAttr("target-cpu", targetCpu);
                function.addFnAttr("tune-cpu", targetCpu);
            }
            if (!targetFeatures.empty())
                function.addFnAttr("target-features", targetFeatures);

            if (buildProfile_ == BuildProfile::Release || fastNo_)
                function.addFnAttr("frame-pointer", "none");
            else
                function.addFnAttr("frame-pointer", "all");

            function.setDoesNotThrow();

            // OPTIMIZATION: mustprogress tells LLVM that every call to this
            // function makes observable forward progress (i.e. is not an
            // infinite spin).  Without this attribute LLVM must conservatively
            // assume any loop inside the function may be infinite, which blocks:
            //   - LICM  (can't hoist if the loop might not terminate)
            //   - loop deletion (can't remove "dead" loops)
            //   - IndVarSimplify (can't widen IVs or compute trip counts)
            // Rail semantics guarantee that all loops are bounded by integer
            // trip counts, so mustprogress is always correct for compiled Rail
            // functions.
            if (atLeastO1)
                function.addFnAttr(llvm::Attribute::MustProgress);

            // OPTIMIZATION: willreturn allows LLVM to assume the function
            // eventually returns to its caller, enabling GVN to sink/hoist
            // across call boundaries and allowing the inliner to be more
            // aggressive.  We apply it conservatively only at O2+ and only
            // when nounwind is already known (setDoesNotThrow above).
            if (atLeastO2 && function.doesNotThrow())
                function.addFnAttr(llvm::Attribute::WillReturn);

            if (atLeastO2 && !function.hasFnAttribute(llvm::Attribute::AlwaysInline) && isInlineHintCandidate(function, aggressiveTier || atLeastO3))
                function.addFnAttr(llvm::Attribute::InlineHint);

            if (midTier && !function.hasFnAttribute(llvm::Attribute::NoInline) && isSmallAlwaysInlineCandidate(function, aggressiveTier || atLeastO3))
                function.addFnAttr(llvm::Attribute::AlwaysInline);

            if ((function.hasFnAttribute(llvm::Attribute::AlwaysInline) ||
                 (function.hasFnAttribute(llvm::Attribute::InlineHint) && function.hasLocalLinkage() && !function.hasAddressTaken())) &&
                !function.hasFnAttribute(llvm::Attribute::Cold))
            {
                function.addFnAttr(llvm::Attribute::Hot);
            }

            // OPTIMIZATION: prefer-vector-width is a backend hint, not a
            // semantic requirement.  Keep it at 256 across optimized tiers so
            // the backend stays on the broadly fast AVX2-sized path without
            // inflating code size/register pressure for simple contiguous loops.
            if (midTier)
            {
                // Keep the backend on the widely fast AVX2-sized path by default.
                // For many real-world workloads 512-bit preferences either do
                // nothing (unsupported targets) or increase code size/register
                // pressure without improving the simple contiguous loops Rail
                // emits heavily in std/core code.
                function.addFnAttr("prefer-vector-width", "256");
            }

            if (aggressiveTier)
            {
                function.addFnAttr("stack-protector-buffer-size", "0");
                function.addFnAttr("min-legal-vector-width", "0");
            }
        }

        llvm::PipelineTuningOptions tuningOptions;
        // OPTIMIZATION: tuning options now align with the mustprogress/willreturn
        // attributes applied above.  With mustprogress in place LLVM's LICM,
        // IndVarSimplify and LoopVectorize passes can assume loop termination
        // and compute precise trip counts, making the flags below more effective.
        //
        // LoopVectorization: enabled at O2+ (previously midTier only, same
        //   effect, but now benefits from mustprogress which was missing before).
        // SLPVectorization: enabled at O3+ so the straight-line vectorizer
        //   runs on reduction loops even when the loop vectorizer already fired.
        // LoopInterchange: enabled at O3+ (not just Ox) because it improves
        //   cache locality for any nested loop, not only super-aggressive builds.
        tuningOptions.LoopInterleaving = atLeastO2;
        tuningOptions.LoopVectorization = atLeastO2;
        tuningOptions.SLPVectorization = atLeastO3;
        tuningOptions.LoopUnrolling = atLeastO1;
#if LLVM_VERSION_MAJOR >= 17
        tuningOptions.LoopInterchange = atLeastO3;
        tuningOptions.MergeFunctions = false;
#endif

        llvm::LoopAnalysisManager loopAnalysisManager;
        llvm::FunctionAnalysisManager functionAnalysisManager;
        llvm::CGSCCAnalysisManager cgsccAnalysisManager;
        llvm::ModuleAnalysisManager moduleAnalysisManager;

        llvm::PassBuilder passBuilder(&targetMachine, tuningOptions);
        targetMachine.registerPassBuilderCallbacks(passBuilder);
        passBuilder.registerModuleAnalyses(moduleAnalysisManager);
        passBuilder.registerCGSCCAnalyses(cgsccAnalysisManager);
        passBuilder.registerFunctionAnalyses(functionAnalysisManager);
        passBuilder.registerLoopAnalyses(loopAnalysisManager);
        passBuilder.crossRegisterProxies(loopAnalysisManager, functionAnalysisManager, cgsccAnalysisManager, moduleAnalysisManager);

        if (o0Pipeline)
        {
            auto minimalPassManager = passBuilder.buildO0DefaultPipeline(llvm::OptimizationLevel::O0);
            minimalPassManager.run(*module_, moduleAnalysisManager);
            return;
        }

        auto modulePassManager = passBuilder.buildPerModuleDefaultPipeline(level);
        modulePassManager.run(*module_, moduleAnalysisManager);
        if (midTier)
        {
            llvm::ModulePassManager finalAlwaysInlinePasses;
            finalAlwaysInlinePasses.addPass(llvm::AlwaysInlinerPass());
            finalAlwaysInlinePasses.run(*module_, moduleAnalysisManager);
        }

        // OPTIMIZATION: do a targeted late cleanup after the final inlining pass
        // instead of rerunning the whole O3 pipeline.
        //
        // The previous implementation ran a second full buildPerModuleDefaultPipeline
        // for O3/Ox. That occasionally recovered a little post-inline quality, but
        // it also made Ox builds disproportionately expensive because expensive IPO,
        // loop, and vector pipelines were repeated over the entire module. In large
        // stdlib-heavy builds this looked like an "infinite build" even though the
        // compiler was just redoing most work twice.
        //
        // This late cleanup keeps the important post-inline scalar simplifications
        // that expose hot paths (InstCombine / SimplifyCFG / GVN / DSE) while keeping
        // compile time bounded and making -Ox materially different from lower tiers
        // without turning it into a compile-time sink.
        if (atLeastO2)
        {
            // OPTIMIZATION: final always-inline promotion happens after the
            // default per-module pipeline, so the default loop/vector and
            // memcpy-aware simplification passes never see the newly inlined
            // bodies.  Re-running the full module pipeline here would recover
            // quality, but it is far too expensive.  Instead, run LLVM's
            // bounded function simplification pipeline late, then finish with a
            // focused scalar cleanup sweep.  This recovers post-inline loop and
            // memory-transfer opportunities without redoing IPO over the whole
            // module.
            llvm::FunctionPassManager lateFunctionCleanup =
                passBuilder.buildFunctionSimplificationPipeline(level, llvm::ThinOrFullLTOPhase::None);
            lateFunctionCleanup.addPass(llvm::SROAPass(llvm::SROAOptions::ModifyCFG));
            lateFunctionCleanup.addPass(llvm::EarlyCSEPass(true));
            lateFunctionCleanup.addPass(llvm::JumpThreadingPass());
            lateFunctionCleanup.addPass(llvm::CorrelatedValuePropagationPass());
            lateFunctionCleanup.addPass(llvm::InstCombinePass());
            if (midTier)
                lateFunctionCleanup.addPass(llvm::AggressiveInstCombinePass());
            lateFunctionCleanup.addPass(llvm::ReassociatePass());
            lateFunctionCleanup.addPass(llvm::GVNPass());
            lateFunctionCleanup.addPass(llvm::DSEPass());
            lateFunctionCleanup.addPass(llvm::InstCombinePass());
            lateFunctionCleanup.addPass(llvm::SimplifyCFGPass());
            lateFunctionCleanup.addPass(llvm::EarlyCSEPass(true));
            if (midTier)
            {
                lateFunctionCleanup.addPass(llvm::ADCEPass());
                lateFunctionCleanup.addPass(llvm::JumpThreadingPass());
                lateFunctionCleanup.addPass(llvm::CorrelatedValuePropagationPass());
                lateFunctionCleanup.addPass(llvm::ReassociatePass());
                lateFunctionCleanup.addPass(llvm::GVNPass());
            }
            lateFunctionCleanup.addPass(llvm::InferAlignmentPass());
            lateFunctionCleanup.addPass(llvm::EarlyCSEPass(true));
            lateFunctionCleanup.addPass(llvm::InstCombinePass());
            lateFunctionCleanup.addPass(llvm::SimplifyCFGPass());
            // Keep a bounded final scalar sweep after the late alignment and
            // threading work above so newly exposed redundant reloads, dead
            // stores and simple induction arithmetic fold away without paying
            // for another full module pipeline.
            lateFunctionCleanup.addPass(llvm::EarlyCSEPass(true));
            lateFunctionCleanup.addPass(llvm::GVNPass());
            lateFunctionCleanup.addPass(llvm::DSEPass());
            lateFunctionCleanup.addPass(llvm::InstCombinePass());
            lateFunctionCleanup.addPass(llvm::SimplifyCFGPass());

            llvm::ModulePassManager lateCleanupPasses;
            lateCleanupPasses.addPass(llvm::createModuleToFunctionPassAdaptor(std::move(lateFunctionCleanup)));
            lateCleanupPasses.run(*module_, moduleAnalysisManager);
        }
    }

    const CodeGenerator::LoopArrayReadCache *CodeGenerator::lookupActiveReadCache(const ast::Expr &arrayExpr, const std::string *indexName) const
    {
        for (auto it = loopReadCaches_.rbegin(); it != loopReadCaches_.rend(); ++it)
        {
            if (!areEquivalentAddressableExprs(*it->arrayExpr, arrayExpr))
                continue;
            if (indexName != nullptr && it->indexName != *indexName)
                continue;
            return &*it;
        }
        return nullptr;
    }

    const CodeGenerator::LoopArrayPushCache *CodeGenerator::lookupActivePushCache(const ast::Expr &arrayExpr) const
    {
        for (auto it = loopPushCaches_.rbegin(); it != loopPushCaches_.rend(); ++it)
        {
            if (areEquivalentAddressableExprs(*it->arrayExpr, arrayExpr))
                return &*it;
        }
        return nullptr;
    }

    void CodeGenerator::emitLLVMToFile(const std::string &path) const
    {
        const auto outputPath = std::filesystem::path(path);
        if (!outputPath.parent_path().empty())
        {
            std::filesystem::create_directories(outputPath.parent_path());
        }
        std::error_code error;
        llvm::raw_fd_ostream out(path, error, llvm::sys::fs::OF_None);
        if (error)
        {
            core::throwDiagnostic(core::SourceLocation{}, "failed to open IR output file: " + error.message());
        }
        out << "; Built with Rail Programming Language (c) (1.1.0 Release)\n";
        module_->print(out, nullptr);
    }


}
