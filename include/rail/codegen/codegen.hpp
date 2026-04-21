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
 *   Public LLVM code generation interfaces exposed to the compiler driver.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * Code generation interface guide:
 *   - Declares the public orchestration API used by the front-end driver to lower a checked Rail program to LLVM IR and native artifacts.
 *   - This boundary should stay narrow so optimization and target details remain encapsulated inside the code generation subsystem.
 *   - When adding new lowering paths, prefer extending internal helpers before expanding the public surface area.
 */

#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Target/TargetMachine.h>

#include "rail/ast/ast.hpp"

namespace rail::codegen
{

    enum class OptimizationMode
    {
        None,
        O0,
        O1,
        O2,
        O3,
        Ox,
    };

    enum class BuildProfile
    {
        Debug,
        Release,
    };

    struct CompileOptions
    {
        std::string inputPath;
        std::string outputPath;
        bool emitLLVM{false};
        bool emitObjectOnly{false};
        bool emitShared{false};
        std::vector<std::string> extraLinkArgs;
        std::vector<std::string> forcedSharedRailLibraries;
        std::vector<std::string> librarySearchPaths;
        std::vector<std::string> targetFeatureToggles;
        OptimizationMode optimizationMode{OptimizationMode::None};
        BuildProfile buildProfile{BuildProfile::Debug};
        bool aggressiveOptimize{false};
        bool fastNo{false};
        bool stripOutput{false};
        bool emitDebugSymbols{true};
        unsigned compileJobs{0};
        std::string targetCpu;
        bool verbose{false};
    };

    struct ClassLayout
    {
        bool isStatic{false};
        bool isGroup{false};
        std::string indexField;
        std::string indexedStorageField;
        std::string indexedSizeField;
        std::string textDataField;
        std::string textLengthField;
        llvm::StructType *type{nullptr};
        std::unordered_map<std::string, std::size_t> fieldIndices;
        std::unordered_map<std::string, core::TypeRef> fieldTypes;
        std::unordered_map<std::string, const ast::Expr *> fieldInitializers;
        std::unordered_map<std::string, bool> fieldMutable;
        std::vector<std::string> fieldOrder;
        llvm::GlobalVariable *staticInstance{nullptr};
        std::unordered_map<std::string, llvm::GlobalVariable *> staticFields;
        std::unordered_map<std::string, ast::MemberFunctionDecl *> methods;
        std::unordered_map<std::string, ast::MemberFunctionDecl *> methodsByOverloadKey;
    };

    class CodeGenerator
    {
    public:
        CodeGenerator();

        void compile(ast::Program &program, const CompileOptions &options);

    private:
        struct LoopArrayReadCache;
        struct LoopArrayPushCache;

        void initializeModule(const std::string &moduleName);
        void initializeDebugInfo();
        void finalizeDebugInfo();
        [[nodiscard]] llvm::DIFile *getOrCreateDebugFile(const std::string &path);
        [[nodiscard]] llvm::DIType *getOrCreateDebugType(const core::TypeRef &type);
        void beginFunctionDebug(const ast::FunctionDecl &decl);
        void beginFunctionDebug(const ast::MemberFunctionDecl &decl, const std::string &ownerName);
        void endFunctionDebug();
        void applyDebugLocation(const core::SourceLocation &location);
        void restoreDebugLocation(const llvm::DebugLoc &location);
        [[nodiscard]] llvm::DebugLoc currentDebugLocation() const;
        void emitRailSignature();
        void declareClass(ast::ClassDecl &decl);
        void declareGlobal(ast::GlobalVarDecl &decl);
        void emitClassMethods(ast::ClassDecl &decl);
        void declareFunction(const ast::ExternDecl &decl);
        void declareFunction(const ast::FunctionDecl &decl);
        void emitFunction(const ast::FunctionDecl &decl);
        void emitBlock(const ast::BlockStmt &block, bool createScope = true);
        void emitStatement(const ast::Stmt &stmt);
        bool tryEmitFusedArrayFillSumPattern(const ast::BlockStmt &block, std::size_t &statementIndex);

        [[nodiscard]] llvm::Value *emitExpr(const ast::Expr &expr);
        [[nodiscard]] llvm::Value *emitAddressOf(const ast::Expr &expr);
        [[nodiscard]] llvm::Value *emitObjectPointer(const ast::Expr &expr);
        [[nodiscard]] llvm::Value *emitRuntimeVariadicTag(const ast::Expr &expr);
        [[nodiscard]] llvm::Value *adaptExternVarArgForPrintf(const ast::Expr &expr, llvm::Value *value, const std::string &format);
        [[nodiscard]] llvm::Value *packRailVariadicPayload(llvm::Value *payload, const core::TypeRef &payloadType, const std::string &name, const core::SourceLocation &location = {});
        [[nodiscard]] llvm::Value *castValue(llvm::Value *value, const core::TypeRef &from, const core::TypeRef &to);
        [[nodiscard]] llvm::Value *emitArrayLiteralValue(const ast::ArrayLiteralExpr &expr, const core::TypeRef &targetType);
        [[nodiscard]] llvm::Value *emitMapLiteralValue(const ast::MapLiteralExpr &expr, const core::TypeRef &targetType);
        [[nodiscard]] llvm::Value *emitGroupLiteralValue(const ast::ArrayLiteralExpr &expr, const core::TypeRef &targetType);
        [[nodiscard]] llvm::Value *emitDefaultClassValue(const core::TypeRef &targetType);
        [[nodiscard]] llvm::Value *emitConstructorValue(const ast::ConstructorCallExpr &expr);
        [[nodiscard]] llvm::Value *emitValueOrDefault(const core::TypeRef &targetType, const ast::Expr *initializer);
        [[nodiscard]] llvm::Constant *emitConstantDefaultValue(const core::TypeRef &targetType, const ast::Expr *initializer, const std::string &name);
        [[nodiscard]] llvm::Value *emitArrayDataPointer(llvm::Value *arrayAddress, const core::TypeRef &arrayType);
        [[nodiscard]] llvm::Value *emitMapBucketsPointer(llvm::Value *mapAddress);
        [[nodiscard]] llvm::Value *emitMapSizeValue(llvm::Value *mapAddress);
        [[nodiscard]] llvm::Value *emitMapCapacityValue(llvm::Value *mapAddress);
        [[nodiscard]] llvm::Value *emitMapUsedValue(llvm::Value *mapAddress);
        [[nodiscard]] llvm::Value *emitMapOwnedValue(llvm::Value *mapAddress);
        [[nodiscard]] llvm::Value *emitArraySizeValue(llvm::Value *arrayAddress);
        [[nodiscard]] llvm::Value *emitArrayCapacityValue(llvm::Value *arrayAddress);
        [[nodiscard]] llvm::Value *emitArrayOwnedValue(llvm::Value *arrayAddress);
        void optimizeModule(llvm::TargetMachine &targetMachine);
        void storeArraySizeValue(llvm::Value *arrayAddress, llvm::Value *value);
        void storeArrayCapacityValue(llvm::Value *arrayAddress, llvm::Value *value);
        void storeArrayOwnedValue(llvm::Value *arrayAddress, llvm::Value *value);
        void storeArrayDataValue(llvm::Value *arrayAddress, llvm::Value *value);
        void storeMapBucketsValue(llvm::Value *mapAddress, llvm::Value *value);
        void storeMapSizeValue(llvm::Value *mapAddress, llvm::Value *value);
        void storeMapCapacityValue(llvm::Value *mapAddress, llvm::Value *value);
        void storeMapUsedValue(llvm::Value *mapAddress, llvm::Value *value);
        void storeMapOwnedValue(llvm::Value *mapAddress, llvm::Value *value);
        [[nodiscard]] llvm::Value *ensureMutableArrayStorage(llvm::Value *arrayAddress, const core::TypeRef &arrayType, llvm::Value *minCapacity);
        [[nodiscard]] llvm::StructType *getOrCreateMapBucketType(const core::TypeRef &keyType, const core::TypeRef &valueType);
        [[nodiscard]] llvm::Value *emitMapHash(llvm::Value *keyValue, const core::TypeRef &keyType, llvm::Value *keyTag = nullptr);
        [[nodiscard]] llvm::Value *emitMapKeyEquals(llvm::Value *lhs, llvm::Value *rhs, const core::TypeRef &keyType, llvm::Value *lhsTag = nullptr, llvm::Value *rhsTag = nullptr);
        [[nodiscard]] llvm::Value *ensureMutableMapStorage(llvm::Value *mapAddress, const core::TypeRef &mapType, llvm::Value *minCapacity);
        [[nodiscard]] llvm::Value *emitMapLookupValue(llvm::Value *mapAddress, const core::TypeRef &mapType, llvm::Value *keyValue, llvm::Value *keyTag, const core::SourceLocation &location);
        void emitMapInsertOrAssign(llvm::Value *mapAddress, const core::TypeRef &mapType, llvm::Value *keyValue, llvm::Value *keyTag, llvm::Value *value);
        void emitMapEraseKey(llvm::Value *mapAddress, const core::TypeRef &mapType, llvm::Value *keyValue, llvm::Value *keyTag);
        [[nodiscard]] llvm::Value *emitMapEqualsValue(llvm::Value *lhsValue, llvm::Value *rhsValue, const core::TypeRef &valueType);
        [[nodiscard]] llvm::Value *emitMapEquals(llvm::Value *lhsMapAddress, llvm::Value *rhsMapAddress, const core::TypeRef &mapType);
        [[nodiscard]] llvm::Function *getOrCreateMalloc();
        [[nodiscard]] llvm::Function *getOrCreateAlignedAlloc();
        [[nodiscard]] llvm::Value *emitAlignedAlloc(llvm::Value *bytes, const std::string &name);
        [[nodiscard]] llvm::Function *getOrCreateFree();
        [[nodiscard]] llvm::Function *getOrCreateSnprintf();
        [[nodiscard]] llvm::Function *getOrCreateStrlen();
        [[nodiscard]] llvm::Function *getOrCreateStrcmp();
        [[nodiscard]] llvm::Function *getOrCreateMemcmp();
        [[nodiscard]] llvm::Function *getOrCreateRailInterpUIntLen();
        [[nodiscard]] llvm::Function *getOrCreateRailInterpWriteUInt();
        [[nodiscard]] llvm::Function *getOrCreateRailInterpWriteInt();
        [[nodiscard]] llvm::Function *getOrCreatePow();
        [[nodiscard]] llvm::Type *toLLVMType(const core::TypeRef &type);
        [[nodiscard]] llvm::AllocaInst *createEntryAlloca(llvm::Function *function, llvm::Type *type, const std::string &name);
        [[nodiscard]] llvm::AllocaInst *lookupLocal(const std::string &name, const core::SourceLocation &location) const;
        [[nodiscard]] core::TypeRef lookupLocalType(const std::string &name, const core::SourceLocation &location) const;
        [[nodiscard]] core::TypeRef resolveObjectClassType(const ast::Expr &expr) const;
        [[nodiscard]] bool hasRuntimeClassInitializers(const core::TypeRef &classType);
        void emitInitializeClassObject(llvm::Value *objectPtr, const core::TypeRef &classType);
        void emitModuleRuntimeInitializers(ast::Program &program);
        void declareLocal(const std::string &name, llvm::AllocaInst *alloca, const core::TypeRef &type);
        void pushLocalScope();
        void popLocalScope();
        void pushScalarValueScope();
        void popScalarValueScope();
        void setScalarValueOverride(const std::string &name, llvm::Value *value);
        [[nodiscard]] llvm::Value *lookupScalarValueOverride(const std::string &name) const;
        void populateManualRailAbiLinkSymbols(const std::vector<std::string> &extraLinkArgs);

        void emitLLVMToFile(const std::string &path) const;
        void emitObjectFile(const std::string &path, bool positionIndependent = false);
        [[nodiscard]] const LoopArrayReadCache *lookupActiveReadCache(const ast::Expr &arrayExpr, const std::string *indexName = nullptr) const;
        [[nodiscard]] const LoopArrayPushCache *lookupActivePushCache(const ast::Expr &arrayExpr) const;
        [[nodiscard]] std::string buildExtraLinkFlags(const std::vector<std::string> &extraLinkArgs, const std::vector<std::string> &forcedSharedRailLibraries, const std::vector<std::string> &librarySearchPaths) const;
        void linkExecutable(const std::string &objectPath, const std::string &outputPath, const std::vector<std::string> &extraLinkArgs, const std::vector<std::string> &forcedSharedRailLibraries, const std::vector<std::string> &librarySearchPaths) const;
        void linkSharedLibrary(const std::string &objectPath, const std::string &outputPath, const std::vector<std::string> &extraLinkArgs, const std::vector<std::string> &forcedSharedRailLibraries, const std::vector<std::string> &librarySearchPaths) const;

        struct LoopArrayReadCache
        {
            std::string indexName;
            const ast::Expr *arrayExpr{nullptr};
            core::TypeRef arrayType{};
            llvm::Value *cachedSize{nullptr};
            llvm::Value *cachedData{nullptr};
        };

        struct LoopArrayPushCache
        {
            const ast::Expr *arrayExpr{nullptr};
            llvm::Value *arrayAddress{nullptr};
            llvm::Value *sizeAddress{nullptr};
            core::TypeRef arrayType{};
            core::TypeRef sizeType{};
            llvm::Value *cachedData{nullptr};
            llvm::AllocaInst *sizeCursor{nullptr};
            llvm::AllocaInst *ptrCursor{nullptr};
            llvm::Value *finalSizeValue{nullptr};
            bool skipPerPushSizeTracking{false};
        };

        llvm::LLVMContext context_;
        std::unique_ptr<llvm::Module> module_;
        std::unique_ptr<llvm::IRBuilder<>> builder_;
        std::unique_ptr<llvm::TargetMachine> targetMachine_;
        std::unordered_map<std::string, llvm::Function *> functions_;
        std::unordered_map<std::string, std::string> functionAbis_;
        std::unordered_map<std::string, std::string> functionSymbolNames_;
        std::unordered_map<std::string, std::string> railAbiFunctionDefinitionSymbols_;
        std::unordered_map<std::string, std::string> railAbiFunctionUniqueSymbols_;
        std::unordered_map<std::string, std::string> manualRailAbiFunctionUniqueSymbols_;
        std::unordered_map<std::string, std::string> railAbiGlobalDefinitionSymbols_;
        std::unordered_map<std::string, std::string> railAbiGlobalUniqueSymbols_;
        std::unordered_map<std::string, std::string> manualRailAbiGlobalUniqueSymbols_;
        std::vector<std::string> manualRailAbiModuleNames_;
        std::unordered_map<std::string, ClassLayout> classes_;
        std::unordered_map<std::string, std::unordered_map<std::string, std::int64_t>> enums_;
        std::unordered_map<std::string, std::vector<core::TypeRef>> functionParameterTypes_;
        std::unordered_map<std::string, llvm::GlobalVariable *> globals_;
        std::unordered_map<std::string, llvm::StructType *> mapBucketTypes_;
        std::unordered_map<std::string, core::TypeRef> globalTypes_;
        std::unordered_map<std::string, std::string> globalSymbolNames_;
        std::unordered_set<std::string> externalGlobalSymbols_;
        std::unordered_set<const ast::MemberFunctionDecl *> selectedMethodBodies_;
        std::unordered_set<std::string> manualLinkFunctionSymbols_;
        std::unordered_set<std::string> manualLinkGlobalSymbols_;
        std::unordered_set<std::string> usedExternCSymbols_;
        std::string rootInputPath_;
        std::vector<std::unordered_map<std::string, llvm::AllocaInst *>> localScopes_;
        std::vector<std::unordered_map<std::string, core::TypeRef>> localTypeScopes_;
        std::vector<std::unordered_map<std::string, llvm::Value *>> scalarValueScopes_;
        std::unordered_map<std::string, llvm::AllocaInst *> mainArgvRawLocals_;
        llvm::Function *currentFunction_{nullptr};
        std::vector<std::string> currentNamespaceLookupPrefixes_;
        bool emitShared_{false};
        bool verbose_{false};
        OptimizationMode optimizationMode_{OptimizationMode::None};
        BuildProfile buildProfile_{BuildProfile::Debug};
        bool aggressiveOptimize_{false};
        bool fastNo_{false};
        bool stripOutput_{false};
        bool emitDebugSymbols_{false};
        unsigned compileJobs_{0};
        std::string targetCpu_;
        std::vector<std::string> targetFeatureToggles_;
        std::unique_ptr<llvm::DIBuilder> debugBuilder_;
        llvm::DICompileUnit *debugCompileUnit_{nullptr};
        llvm::DIScope *currentDebugScope_{nullptr};
        unsigned currentDebugLine_{0};
        unsigned currentDebugColumn_{0};
        std::unordered_map<std::string, llvm::DIFile *> debugFiles_;
        std::unordered_map<std::string, llvm::DIType *> debugTypes_;
        core::TypeRef currentReturnType_{};
        ClassLayout *currentClass_{nullptr};
        llvm::StructType *arrayType_{nullptr};
        llvm::StructType *mapType_{nullptr};
        llvm::Function *mallocFunction_{nullptr};
        llvm::Function *alignedAllocFunction_{nullptr};
        llvm::Function *freeFunction_{nullptr};
        llvm::Function *snprintfFunction_{nullptr};
        llvm::Function *strlenFunction_{nullptr};
        llvm::Function *strcmpFunction_{nullptr};
        llvm::Function *memcmpFunction_{nullptr};
        llvm::Function *railInterpUIntLenFunction_{nullptr};
        llvm::Function *railInterpWriteUIntFunction_{nullptr};
        llvm::Function *railInterpWriteIntFunction_{nullptr};
        llvm::Function *powFunction_{nullptr};
        std::vector<llvm::BasicBlock *> breakTargets_;
        std::vector<llvm::BasicBlock *> continueTargets_;
        std::vector<LoopArrayReadCache> loopReadCaches_;
        std::vector<LoopArrayPushCache> loopPushCaches_;
        [[nodiscard]] llvm::Value *emitConditionBool(llvm::Value *condition, const std::string &name);
        llvm::Value *emitArrayTypedData(llvm::IRBuilder<> &builder,
                                        llvm::Value *dataPtr,
                                        llvm::Type *elementType);
        void emitArrayTailMoveIfNeeded(llvm::Value *typedData,
                                       llvm::Type *elementLLVMType,
                                       llvm::Value *srcIndex,
                                       llvm::Value *dstIndex,
                                       llvm::Value *count,
                                       const std::string &prefix);
    };

}