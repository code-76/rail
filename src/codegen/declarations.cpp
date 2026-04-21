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
 *   IR emission for declarations, globals, types, and ABI-visible entities.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * Code generation guide:
 *   - Lowers top-level declarations and type-associated metadata into LLVM constructs.
 *   - This file is a good place to document ABI-sensitive decisions because declaration lowering shapes symbol visibility and layout.
 *   - Keep declaration emission deterministic to avoid noisy IR diffs and unstable link behavior.
 */

#include "unit.hpp"
#include "detail.hpp"

#include <llvm/ADT/ScopeExit.h>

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

        std::vector<std::string> namespacePrefixesForClassName(const std::string &qualifiedClassName)
        {
            const auto split = qualifiedClassName.rfind("::");
            if (split == std::string::npos)
                return {};
            return buildNamespaceLookupPrefixes(qualifiedClassName.substr(0, split));
        }

        [[nodiscard]] bool hasFunctionAnnotation(const std::vector<rail::ast::Annotation> &annotations, const std::string &name);
        [[nodiscard]] bool hasStructuredFunctionAnnotation(const std::vector<rail::ast::Annotation> &annotations,
                                                           const std::string &argument);

        void applyKnownExternOptimizationAttrs(llvm::Function *function, const std::string &symbolName)
        {
            if (symbolName == "malloc")
            {
                function->addFnAttr(llvm::Attribute::NoUnwind);
                if (function->getReturnType()->isPointerTy())
                    function->addRetAttr(llvm::Attribute::NoAlias);
                return;
            }
            if (symbolName == "free")
            {
                function->addFnAttr(llvm::Attribute::NoUnwind);
                return;
            }
            if (symbolName == "posix_memalign")
            {
                function->addFnAttr(llvm::Attribute::NoUnwind);
                return;
            }
        }

        void applyStructMethodOptimizationAttrs(llvm::Function *function,
                                                const ClassLayout &layout,
                                                const rail::ast::MemberFunctionDecl &method)
        {
            if (method.isExtern)
                return;

            if (hasFunctionAnnotation(method.annotations, "inline"))
                function->addFnAttr(llvm::Attribute::AlwaysInline);
            else if (hasStructuredFunctionAnnotation(method.annotations, "NoInline"))
                function->addFnAttr(llvm::Attribute::NoInline);

            const auto inferredRole = inferStructMethodRole(layout, method);
            const bool structurallyHot = inferredRole == InferredStructMethodRole::StorageAccessor ||
                                         inferredRole == InferredStructMethodRole::SizeAccessor ||
                                         inferredRole == InferredStructMethodRole::CapacityAccessor ||
                                         inferredRole == InferredStructMethodRole::IndexedGetter ||
                                         inferredRole == InferredStructMethodRole::AppendOne ||
                                         inferredRole == InferredStructMethodRole::ReserveLike ||
                                         inferredRole == InferredStructMethodRole::ClearLike ||
                                         inferredRole == InferredStructMethodRole::DestroyLike ||
                                         inferredRole == InferredStructMethodRole::EmptyCheck ||
                                         inferredRole == InferredStructMethodRole::ValueBuilder;
            if (structurallyHot)
            {
                if (!function->hasFnAttribute(llvm::Attribute::NoInline))
                    function->addFnAttr(llvm::Attribute::AlwaysInline);
                function->addFnAttr(llvm::Attribute::NoUnwind);
                function->addFnAttr(llvm::Attribute::Hot);
            }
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

        [[nodiscard]] bool hasStructuredFunctionAnnotation(const std::vector<rail::ast::Annotation> &annotations,
                                                           const std::string &argument)
        {
            for (const auto &ann : annotations)
            {
                if (ann.name == "struct" && ann.argument == argument)
                    return true;
            }
            return false;
        }

        [[nodiscard]] const rail::ast::Annotation *findFunctionAnnotation(const std::vector<rail::ast::Annotation> &annotations,
                                                                          const std::string &name)
        {
            for (const auto &ann : annotations)
            {
                if (ann.name == name)
                    return &ann;
            }
            return nullptr;
        }

        [[nodiscard]] std::string resolveIntrinsicTargetName(const std::vector<rail::ast::Annotation> &annotations)
        {
            const auto *ann = findFunctionAnnotation(annotations, "Intrinsic");
            if (ann == nullptr || ann->argument.empty())
                ann = findFunctionAnnotation(annotations, "Builtin");
            if (ann == nullptr || ann->argument.empty())
                return {};

            if (ann->argument == "rail.llvm.malloc")
                return "malloc";
            if (ann->argument == "rail.llvm.free")
                return "free";
            if (ann->argument == "rail.llvm.memcpy" || ann->argument.rfind("llvm.memcpy.p0.p0.i", 0) == 0)
                return "memcpy";
            if (ann->argument == "rail.llvm.memmove" || ann->argument.rfind("llvm.memmove.p0.p0.i", 0) == 0)
                return "memmove";
            return ann->argument;
        }
    }
    void CodeGenerator::declareClass(ast::ClassDecl &decl)
    {
        ClassLayout layout;
        layout.isStatic = decl.isStatic;
        layout.isGroup = decl.isGroup;
        layout.indexField = decl.indexField;
        layout.type = llvm::StructType::create(context_, decl.name);

        std::vector<llvm::Type *> fieldTypes;
        fieldTypes.reserve(decl.fields.size());
        std::size_t runtimeFieldIndex = 0;

        for (const auto &field : decl.fields)
        {
            layout.fieldTypes[field.name] = field.type;
            layout.fieldInitializers[field.name] = field.initializer;
            layout.fieldMutable[field.name] = field.isMutable;

            if (field.isExtern)
            {
                const std::string symbolName = field.abi == "c"
                                                   ? field.name
                                                   : ([&]() -> std::string
                                                      {
                        const auto key = railAbiGlobalLogicalKey(field.location, field.name, field.type);
                        if (const auto it = railAbiGlobalDefinitionSymbols_.find(key); it != railAbiGlobalDefinitionSymbols_.end())
                            return it->second;
                        const auto uq = railAbiGlobalUnqualifiedKey(field.name, field.type);
                        if (const auto it = railAbiGlobalUniqueSymbols_.find(uq); it != railAbiGlobalUniqueSymbols_.end() && !it->second.empty())
                            return it->second;
                        return mangleRailAbiGlobalName(field.location, field.name, field.type); })();
                auto *global = module_->getGlobalVariable(symbolName);
                if (global == nullptr)
                {
                    global = new llvm::GlobalVariable(
                        *module_,
                        toLLVMType(field.type),
                        !field.isMutable,
                        llvm::GlobalValue::ExternalLinkage,
                        nullptr,
                        symbolName);
                }
                layout.staticFields[field.name] = global;
                continue;
            }

            fieldTypes.push_back(toLLVMType(field.type));
            layout.fieldIndices[field.name] = runtimeFieldIndex++;
            layout.fieldOrder.push_back(field.name);
        }

        if (layout.indexedStorageField.empty())
            layout.indexedStorageField = detectIndexedStorageField(layout);
        if (layout.indexedSizeField.empty())
            layout.indexedSizeField = detectIndexedSizeField(layout);
        if (layout.textDataField.empty())
            layout.textDataField = detectTextDataField(layout);
        if (layout.textLengthField.empty())
            layout.textLengthField = detectTextLengthField(layout);

        layout.type->setBody(fieldTypes, false);

        for (auto &method : decl.methods)
        {
            layout.methods.emplace(method.name, &method);
            layout.methodsByOverloadKey[method.name + "(" + [&]() -> std::string {
                std::string out;
                for (std::size_t i = 0; i < method.parameters.size(); ++i)
                {
                    if (i != 0)
                        out += ",";
                    if (method.parameters[i].isVariadic)
                        out += "...";
                    else
                        out += core::toString(method.parameters[i].type);
                }
                return out;
            }() + ")"] = &method;
        }

        classes_[decl.name] = layout;
        auto &storedLayout = classes_.at(decl.name);

        if (decl.isStatic)
        {
            storedLayout.staticInstance = new llvm::GlobalVariable(
                *module_,
                storedLayout.type,
                false,
                llvm::GlobalValue::InternalLinkage,
                llvm::Constant::getNullValue(storedLayout.type),
                decl.name + ".instance");
        }

        for (auto &method : decl.methods)
        {
            std::vector<llvm::Type *> parameterTypes;
            bool isVarArg = false;
            const std::string methodLogicalName = decl.name + "::" + method.name;
            const std::string methodKey = method.isStatic ? codegenFunctionKey(methodLogicalName, method.parameters) : mangleMethodName(decl.name, method.name, method.parameters);

            if (method.isExtern)
            {
                const bool isExternC = method.abi == "c";
                if (!method.isStatic)
                    parameterTypes.push_back(llvm::PointerType::get(context_, 0));

                for (const auto &param : method.parameters)
                {
                    if (isExternC && param.isVariadic)
                    {
                        isVarArg = true;
                        break;
                    }
                    if (isExternC && param.type.isArray())
                        parameterTypes.push_back(llvm::PointerType::get(context_, 0));
                    else if (param.isVariadic)
                    {
                        parameterTypes.push_back(llvm::Type::getInt64Ty(context_));
                        parameterTypes.push_back(llvm::PointerType::get(context_, 0));
                    }
                    else
                        parameterTypes.push_back(toLLVMType(param.type));
                }

                const std::string symbolName = isExternC
                                                   ? method.name
                                                   : ([&]() -> std::string
                                                      {
                        const auto exportName = methodLogicalName;
                        const auto key = railAbiFunctionLogicalKey(method.location, exportName, method.parameters, method.returnType);
                        if (const auto it = railAbiFunctionDefinitionSymbols_.find(key); it != railAbiFunctionDefinitionSymbols_.end())
                            return it->second;
                        const auto uq = railAbiFunctionUnqualifiedKey(exportName, method.parameters, method.returnType);
                        if (const auto it = railAbiFunctionUniqueSymbols_.find(uq); it != railAbiFunctionUniqueSymbols_.end() && !it->second.empty())
                            return it->second;
                        return mangleRailAbiFunctionName(method.location, exportName, method.parameters, method.returnType); })();
                auto *functionType = llvm::FunctionType::get(toLLVMType(method.returnType), parameterTypes, isVarArg);
                auto *function = module_->getFunction(symbolName);
                if (function == nullptr)
                    function = llvm::Function::Create(functionType, llvm::Function::ExternalLinkage, symbolName, module_.get());
                function->setCallingConv(llvm::CallingConv::C);
                applyKnownExternOptimizationAttrs(function, symbolName);

                auto argIt = function->arg_begin();
                if (!method.isStatic)
                {
                    argIt->setName("self");
                    ++argIt;
                }
                for (const auto &param : method.parameters)
                {
                    if (isExternC && param.isVariadic)
                        break;
                    if (!isExternC && param.isVariadic)
                    {
                        argIt->setName(param.name + "_size");
                        ++argIt;
                        argIt->setName(param.name + "_data");
                        ++argIt;
                        continue;
                    }
                    argIt->setName(param.name);
                    ++argIt;
                }

                functions_[methodKey] = function;
                functionAbis_[methodKey] = method.abi.empty() ? "rail" : method.abi;
                functionSymbolNames_[methodKey] = symbolName;
                std::vector<core::TypeRef> parameterKinds;
                for (const auto &param : method.parameters)
                {
                    if (!param.isVariadic)
                        parameterKinds.push_back(param.type);
                }
                functionParameterTypes_[methodKey] = parameterKinds;
                if (!functions_.contains(methodLogicalName))
                {
                    functions_[methodLogicalName] = function;
                    functionAbis_[methodLogicalName] = method.abi.empty() ? "rail" : method.abi;
                    functionSymbolNames_[methodLogicalName] = symbolName;
                    functionParameterTypes_[methodLogicalName] = parameterKinds;
                }
                continue;
            }

            if (!method.isStatic)
                parameterTypes.push_back(llvm::PointerType::get(context_, 0));
            for (const auto &param : method.parameters)
            {
                if (param.isVariadic)
                {
                    parameterTypes.push_back(llvm::Type::getInt64Ty(context_));
                    parameterTypes.push_back(llvm::PointerType::get(context_, 0));
                    continue;
                }
                parameterTypes.push_back(toLLVMType(param.type));
            }

            auto *functionType = llvm::FunctionType::get(toLLVMType(method.returnType), parameterTypes, false);
            const std::string internalMethodName = method.isStatic
                                                       ? mangleRailAbiFunctionName(method.location, methodLogicalName, method.parameters, method.returnType)
                                                       : mangleMethodName(decl.name, method.name, method.parameters);
            auto *function = llvm::Function::Create(functionType, llvm::Function::InternalLinkage, internalMethodName, module_.get());
            function->setCallingConv(llvm::CallingConv::C);
            applyStructMethodOptimizationAttrs(function, storedLayout, method);

            auto argIt = function->arg_begin();
            if (!method.isStatic)
            {
                argIt->setName("self");
                ++argIt;
            }

            for (const auto &param : method.parameters)
            {
                if (param.isVariadic)
                {
                    argIt->setName(param.name + "_size");
                    ++argIt;
                    argIt->setName(param.name + "_data");
                    ++argIt;
                }
                else
                {
                    argIt->setName(param.name);
                    ++argIt;
                }
            }

            functions_[methodKey] = function;
            functionSymbolNames_[methodKey] = internalMethodName;
            std::vector<core::TypeRef> parameterKinds;
            for (const auto &param : method.parameters)
            {
                if (!param.isVariadic)
                    parameterKinds.push_back(param.type);
            }
            functionParameterTypes_[methodKey] = parameterKinds;
            if (method.isStatic && !functions_.contains(methodLogicalName))
            {
                functions_[methodLogicalName] = function;
                functionSymbolNames_[methodLogicalName] = internalMethodName;
                functionParameterTypes_[methodLogicalName] = parameterKinds;
            }
        }
    }

    void CodeGenerator::declareGlobal(ast::GlobalVarDecl &decl)
    {
        if (globals_.contains(decl.name))
            core::throwDiagnostic(decl.location, "duplicate global declaration: " + decl.name);

        const auto storageType = decl.type.kind == core::BuiltinTypeKind::Unknown
                                     ? core::TypeRef{
                                           core::BuiltinTypeKind::UInt,
                                           "",
                                           core::BuiltinTypeKind::Unknown,
                                           "",
                                           false,
                                           0,
                                           0}
                                     : decl.type;

        if (decl.isExtern)
        {
            const bool isRootExtern = !rootInputPath_.empty() && normalizePathString(decl.location.file) == rootInputPath_;
            const std::string symbolName = decl.abi == "c"
                                               ? nativeExternCSymbolName(decl.name)
                                               : ([&]() -> std::string
                                                  {
                    const auto uq = railAbiGlobalUnqualifiedKey(decl.name, storageType);
                    if (isRootExtern)
                    {
                        if (const auto it = manualRailAbiGlobalUniqueSymbols_.find(uq); it != manualRailAbiGlobalUniqueSymbols_.end() && !it->second.empty())
                            return it->second;
                        std::string guessed;
                        for (const auto &moduleName : manualRailAbiModuleNames_)
                        {
                            const auto candidate = std::string("__rail_var__") + moduleName + "__" + uq;
                            if (guessed.empty())
                                guessed = candidate;
                            else if (guessed != candidate)
                            {
                                guessed.clear();
                                break;
                            }
                        }
                        if (!guessed.empty())
                            return guessed;
                    }
                    const auto key = railAbiGlobalLogicalKey(decl.location, decl.name, storageType);
                    if (const auto it = railAbiGlobalDefinitionSymbols_.find(key); it != railAbiGlobalDefinitionSymbols_.end())
                        return it->second;
                    if (const auto it = railAbiGlobalUniqueSymbols_.find(uq); it != railAbiGlobalUniqueSymbols_.end() && !it->second.empty())
                        return it->second;
                    if (isRootExtern)
                        core::throwDiagnostic(decl.location, "unresolved Rail extern global '" + decl.name + "'; pass the matching .o/.a/.so explicitly in the rail command line");
                    return mangleRailAbiGlobalName(decl.location, decl.name, storageType); })();
            auto *global = module_->getGlobalVariable(symbolName);
            if (global == nullptr)
            {
                global = new llvm::GlobalVariable(
                    *module_,
                    toLLVMType(storageType),
                    !decl.isMutable,
                    llvm::GlobalValue::ExternalLinkage,
                    nullptr,
                    symbolName);
            }
            globals_[decl.name] = global;
            globalTypes_[decl.name] = storageType;
            globalSymbolNames_[decl.name] = symbolName;
            externalGlobalSymbols_.insert(symbolName);
            if (!rootInputPath_.empty() && normalizePathString(decl.location.file) == rootInputPath_)
                manualLinkGlobalSymbols_.insert(symbolName);
            return;
        }

        llvm::Constant *initializer = nullptr;

        if (storageType.isMap())
        {
            auto *dataPtrType = llvm::PointerType::get(context_, 0);
            auto *i64Type = llvm::Type::getInt64Ty(context_);
            auto *boolType = llvm::Type::getInt1Ty(context_);
            initializer = llvm::ConstantStruct::get(
                mapType_,
                llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(dataPtrType)),
                llvm::ConstantInt::get(i64Type, 0),
                llvm::ConstantInt::get(i64Type, 0),
                llvm::ConstantInt::get(i64Type, 0),
                llvm::ConstantInt::get(boolType, 0));
            if (decl.initializer != nullptr && dynamic_cast<const ast::MapLiteralExpr *>(decl.initializer.get()) == nullptr)
                core::throwDiagnostic(decl.location, "global map initializers currently require a map literal");
        }
        else if (storageType.isArray())
        {
            auto *dataPtrType = llvm::PointerType::get(context_, 0);
            auto *i64Type = llvm::Type::getInt64Ty(context_);
            auto *boolType = llvm::Type::getInt1Ty(context_);
            auto *nullData = llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(dataPtrType));
            auto *zero64 = llvm::ConstantInt::get(i64Type, 0);
            auto *falseValue = llvm::ConstantInt::get(boolType, 0);

            if (const auto *array = dynamic_cast<const ast::ArrayLiteralExpr *>(decl.initializer.get()))
            {
                const auto elementType = makeArrayElementType(storageType);
                auto *elementLLVMType = toLLVMType(elementType);
                std::vector<llvm::Constant *> elementConstants;
                elementConstants.reserve(array->elements.size());
                for (std::size_t i = 0; i < array->elements.size(); ++i)
                {
                    auto *elementConstant = makeArrayConstantElement(context_, *module_, elementLLVMType, *array->elements[i], decl.name + ".arr." + std::to_string(i));
                    if (elementConstant == nullptr)
                        core::throwDiagnostic(decl.location, "global array initializers currently require literal elements");
                    elementConstants.push_back(elementConstant);
                }

                llvm::Constant *dataPointer = nullData;
                if (!elementConstants.empty())
                {
                    auto *arrayType = llvm::ArrayType::get(elementLLVMType, elementConstants.size());
                    auto *dataInit = llvm::ConstantArray::get(arrayType, elementConstants);
                    auto *dataGlobal = new llvm::GlobalVariable(
                        *module_,
                        arrayType,
                        !decl.isMutable,
                        llvm::GlobalValue::PrivateLinkage,
                        dataInit,
                        decl.name + ".arr.data");
                    auto *zero = llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0);
                    auto *typedPtr = llvm::ConstantExpr::getInBoundsGetElementPtr(arrayType, dataGlobal, llvm::ArrayRef<llvm::Constant *>{zero, zero});
                    dataPointer = llvm::ConstantExpr::getPointerCast(typedPtr, dataPtrType);
                }

                const auto sizeValue = static_cast<std::uint64_t>(array->elements.size());
                initializer = llvm::ConstantStruct::get(arrayType_, dataPointer,
                                                        llvm::ConstantInt::get(i64Type, sizeValue),
                                                        llvm::ConstantInt::get(i64Type, storageType.hasArraySize ? storageType.arraySize : sizeValue),
                                                        falseValue);
            }
            else
            {
                initializer = llvm::ConstantStruct::get(arrayType_, nullData, zero64, zero64, falseValue);
            }
        }
        else if (decl.initializer)
        {
            if (storageType.kind == core::BuiltinTypeKind::Class)
            {
                if (const auto *groupLiteral = dynamic_cast<const ast::ArrayLiteralExpr *>(decl.initializer.get()))
                {
                    const auto &layout = classes_.at(storageType.name);
                    std::vector<llvm::Constant *> fieldConstants;
                    fieldConstants.reserve(layout.fieldOrder.size());
                    for (std::size_t i = 0; i < layout.fieldOrder.size(); ++i)
                    {
                        const auto &fieldName = layout.fieldOrder[i];
                        auto *fieldConstant = makeArrayConstantElement(context_, *module_, toLLVMType(layout.fieldTypes.at(fieldName)), *groupLiteral->elements[i], decl.name + ".grp." + std::to_string(i));
                        if (fieldConstant == nullptr)
                            core::throwDiagnostic(decl.location, "global struct initializers currently require literal elements");
                        fieldConstants.push_back(fieldConstant);
                    }
                    initializer = llvm::ConstantStruct::get(layout.type, fieldConstants);
                }
            }
            if (initializer == nullptr)
            {
                initializer = emitConstantDefaultValue(storageType, decl.initializer.get(), decl.name);
                if (initializer == nullptr)
                    initializer = llvm::Constant::getNullValue(toLLVMType(storageType));
            }
        }
        else
        {
            if (storageType.kind == core::BuiltinTypeKind::Class)
                initializer = emitConstantDefaultValue(storageType, nullptr, decl.name + ".default");
            else
                initializer = llvm::Constant::getNullValue(toLLVMType(storageType));
        }

        const std::string symbolName = decl.name == "main" ? decl.name : mangleRailAbiGlobalName(decl.location, decl.name, storageType);
        llvm::GlobalValue::LinkageTypes linkage = llvm::GlobalValue::ExternalLinkage;
        if (emitShared_ && !decl.isExport)
            linkage = llvm::GlobalValue::InternalLinkage;

        auto *global = new llvm::GlobalVariable(
            *module_,
            toLLVMType(storageType),
            !decl.isMutable,
            linkage,
            initializer,
            symbolName);

        if (emitShared_ && decl.isExport)
        {
            global->setVisibility(llvm::GlobalValue::DefaultVisibility);
#if defined(_WIN32)
            global->setDLLStorageClass(llvm::GlobalValue::DLLExportStorageClass);
#endif
        }
        else if (emitShared_ && !global->hasLocalLinkage())
        {
            global->setVisibility(llvm::GlobalValue::HiddenVisibility);
        }

        globals_[decl.name] = global;
        globalTypes_[decl.name] = decl.type;
        globalSymbolNames_[decl.name] = symbolName;
    }

    void CodeGenerator::emitClassMethods(ast::ClassDecl &decl)
    {
        auto &layout = classes_.at(decl.name);
        auto &storedLayout = classes_.at(decl.name);

        for (const auto &method : decl.methods)
        {
            if (method.isExtern)
                continue;
            if (!selectedMethodBodies_.empty() && !selectedMethodBodies_.contains(&method))
                continue;
            const std::string methodLogicalName = decl.name + "::" + method.name;
            const std::string methodKey = method.isStatic ? codegenFunctionKey(methodLogicalName, method.parameters) : mangleMethodName(decl.name, method.name, method.parameters);
            currentFunction_ = functions_.at(methodKey);
            beginFunctionDebug(method, decl.name);
            const auto restoreFunctionDebug = llvm::make_scope_exit([this]() { endFunctionDebug(); });
            currentReturnType_ = method.returnType;
            currentClass_ = &layout;
            currentNamespaceLookupPrefixes_ = namespacePrefixesForClassName(decl.name);
            localScopes_.clear();
            localTypeScopes_.clear();
            pushLocalScope();

            auto *entry = llvm::BasicBlock::Create(context_, "entry", currentFunction_);
            builder_->SetInsertPoint(entry);
            applyDebugLocation(method.location);

            auto argIt = currentFunction_->arg_begin();
            if (!method.isStatic)
            {
                llvm::Value *selfArg = &*argIt++;
                auto *selfAlloca = createEntryAlloca(currentFunction_, llvm::PointerType::get(context_, 0), "self");
                builder_->CreateStore(selfArg, selfAlloca);
                declareLocal("self", selfAlloca, core::TypeRef{core::BuiltinTypeKind::Class, decl.name});
                declareLocal("this", selfAlloca, core::TypeRef{core::BuiltinTypeKind::Class, decl.name});
            }

            for (const auto &param : method.parameters)
            {
                if (param.isVariadic)
                {
                    llvm::Value *sizeArg = &*argIt++;
                    llvm::Value *dataArg = &*argIt++;

                    auto *sizeAlloca = createEntryAlloca(currentFunction_, llvm::Type::getInt64Ty(context_), param.name + "_size");
                    llvm::Type *elemTy = toLLVMType(param.type);

                    llvm::Type *allocTy = elemTy;

                    if (!elemTy->isPointerTy())
                    {
                        allocTy = llvm::PointerType::get(elemTy, 0);
                    }

                    auto *dataAlloca = createEntryAlloca(
                        currentFunction_,
                        allocTy,
                        param.name + "_data");
                    builder_->CreateStore(sizeArg, sizeAlloca);
                    builder_->CreateStore(dataArg, dataAlloca);
                    declareLocal(param.name + "_size", sizeAlloca, core::TypeRef{core::BuiltinTypeKind::UInt, "", core::BuiltinTypeKind::Unknown, "", nullptr, nullptr, nullptr, false, 0, 0, false});
                    declareLocal(param.name + "_data", dataAlloca, core::TypeRef{core::BuiltinTypeKind::UInt, "", core::BuiltinTypeKind::Unknown, "", nullptr, nullptr, nullptr, false, 0, 0, false});
                    continue;
                }

                llvm::Value *arg = &*argIt++;
                auto *alloca = createEntryAlloca(currentFunction_, toLLVMType(param.type), param.name);
                builder_->CreateStore(arg, alloca);
                declareLocal(param.name, alloca, param.type);
            }

            emitBlock(*method.body, false);

            if (builder_->GetInsertBlock()->getTerminator() == nullptr)
            {
                if (method.returnType.isVoid())
                    builder_->CreateRetVoid();
                else
                    builder_->CreateRet(emitValueOrDefault(method.returnType, nullptr));
            }

            popLocalScope();
            currentClass_ = nullptr;
            currentNamespaceLookupPrefixes_.clear();
        }
    }

    void CodeGenerator::declareFunction(const ast::ExternDecl &decl)
    {
        std::vector<llvm::Type *> parameterTypes;
        std::vector<core::TypeRef> parameterKinds;
        const bool isExternC = decl.abi == "c";
        bool isVarArg = false;

        for (const auto &param : decl.parameters)
        {
            if (isExternC && param.isVariadic)
            {
                isVarArg = true;
                break;
            }

            if (isExternC && param.type.isArray())
                parameterTypes.push_back(llvm::PointerType::get(context_, 0));
            else if (param.isVariadic)
            {
                parameterTypes.push_back(llvm::Type::getInt64Ty(context_));
                parameterTypes.push_back(llvm::PointerType::get(context_, 0));
            }
            else
                parameterTypes.push_back(toLLVMType(param.type));

            if (!param.isVariadic)
                parameterKinds.push_back(param.type);
        }

        auto *functionType =
            llvm::FunctionType::get(
                toLLVMType(decl.returnType),
                parameterTypes,
                isVarArg);

        const bool isRootExtern = !rootInputPath_.empty() && normalizePathString(decl.location.file) == rootInputPath_;
        const std::string symbolName = isExternC
                                           ? nativeExternCSymbolName(decl.name)
                                           : ([&]() -> std::string
                                              {
                const auto uq = railAbiFunctionUnqualifiedKey(decl.name, decl.parameters, decl.returnType);
                if (isRootExtern)
                {
                    if (const auto it = manualRailAbiFunctionUniqueSymbols_.find(uq); it != manualRailAbiFunctionUniqueSymbols_.end() && !it->second.empty())
                        return it->second;
                    std::string guessed;
                    for (const auto &moduleName : manualRailAbiModuleNames_)
                    {
                        const auto candidate = std::string("__rail_fn__") + moduleName + "__" + uq;
                        if (guessed.empty())
                            guessed = candidate;
                        else if (guessed != candidate)
                        {
                            guessed.clear();
                            break;
                        }
                    }
                    if (!guessed.empty())
                        return guessed;
                }
                const auto key = railAbiFunctionLogicalKey(decl.location, decl.name, decl.parameters, decl.returnType);
                if (const auto it = railAbiFunctionDefinitionSymbols_.find(key); it != railAbiFunctionDefinitionSymbols_.end())
                    return it->second;
                if (const auto it = railAbiFunctionUniqueSymbols_.find(uq); it != railAbiFunctionUniqueSymbols_.end() && !it->second.empty())
                    return it->second;
                if (isRootExtern)
                    core::throwDiagnostic(decl.location, "unresolved Rail extern function '" + decl.name + "'; pass the matching .o/.a/.so explicitly in the rail command line");
                return mangleRailAbiFunctionName(decl.location, decl.name, decl.parameters, decl.returnType); })();
        if (isRootExtern)
            manualLinkFunctionSymbols_.insert(symbolName);
        llvm::Function *function = module_->getFunction(symbolName);
        if (function == nullptr)
        {
            function = llvm::Function::Create(
                functionType,
                llvm::Function::ExternalLinkage,
                symbolName,
                module_.get());
        }

        function->setCallingConv(llvm::CallingConv::C);
        applyKnownExternOptimizationAttrs(function, symbolName);

        auto argIt = function->arg_begin();

        for (const auto &param : decl.parameters)
        {
            if (isExternC && param.isVariadic)
                break;

            if (!isExternC && param.isVariadic)
            {
                argIt->setName(param.name + "_size");
                ++argIt;
                argIt->setName(param.name + "_data");
                ++argIt;
                continue;
            }

            argIt->setName(param.name);
            ++argIt;
        }

        const auto key = codegenFunctionKey(decl.name, decl.parameters);
        functions_[key] = function;
        functionAbis_[key] = decl.abi.empty() ? "rail" : decl.abi;
        functionSymbolNames_[key] = symbolName;
        functionParameterTypes_[key] = parameterKinds;
        if (!functions_.contains(decl.name))
        {
            functions_[decl.name] = function;
            functionAbis_[decl.name] = decl.abi.empty() ? "rail" : decl.abi;
            functionSymbolNames_[decl.name] = symbolName;
            functionParameterTypes_[decl.name] = parameterKinds;
        }
    }

    void CodeGenerator::declareFunction(const ast::FunctionDecl &decl)
    {
        std::vector<llvm::Type *> parameterTypes;
        llvm::Type *returnType = toLLVMType(decl.returnType);

        if (decl.name == "main")
        {
            returnType = llvm::Type::getInt32Ty(context_);
            if (!decl.parameters.empty())
                parameterTypes.push_back(llvm::Type::getInt32Ty(context_));
            if (decl.parameters.size() >= 2)
                parameterTypes.push_back(llvm::PointerType::get(context_, 0));
        }
        else
        {
            for (const auto &param : decl.parameters)
            {
                if (param.isVariadic)
                {
                    parameterTypes.push_back(llvm::Type::getInt64Ty(context_));
                    parameterTypes.push_back(llvm::PointerType::get(context_, 0));
                    continue;
                }

                parameterTypes.push_back(toLLVMType(param.type));
            }
        }

        auto *functionType =
            llvm::FunctionType::get(returnType, parameterTypes, false);

        const std::string intrinsicTargetName = resolveIntrinsicTargetName(decl.annotations);
        const bool declarationOnlyIntrinsic = decl.body == nullptr && !intrinsicTargetName.empty();
        const std::string symbolName = decl.name == "main"
                                           ? decl.name
                                           : (!intrinsicTargetName.empty()
                                                  ? intrinsicTargetName
                                                  : mangleRailAbiFunctionName(decl.location, decl.name, decl.parameters, decl.returnType));
        llvm::GlobalValue::LinkageTypes linkage = llvm::Function::ExternalLinkage;
        if (!declarationOnlyIntrinsic && emitShared_ && decl.name != "main" && !decl.isExport)
            linkage = llvm::Function::InternalLinkage;

        auto *function = module_->getFunction(symbolName);
        if (function == nullptr)
        {
            function = llvm::Function::Create(
                functionType,
                linkage,
                symbolName,
                module_.get());
        }
        else
        {
            function->setLinkage(linkage);
        }

        function->setCallingConv(llvm::CallingConv::C);
        if (hasFunctionAnnotation(decl.annotations, "inline"))
            function->addFnAttr(llvm::Attribute::AlwaysInline);
        else if (hasStructuredFunctionAnnotation(decl.annotations, "NoInline"))
            function->addFnAttr(llvm::Attribute::NoInline);

        if (!declarationOnlyIntrinsic && (!emitShared_ || linkage == llvm::Function::InternalLinkage))
            function->setDSOLocal(true);

        if (emitShared_ && decl.isExport)
        {
            function->setVisibility(llvm::GlobalValue::DefaultVisibility);
#if defined(_WIN32)
            function->setDLLStorageClass(llvm::GlobalValue::DLLExportStorageClass);
#endif
        }
        else if (emitShared_ && decl.name != "main" && !function->hasLocalLinkage())
        {
            function->setVisibility(llvm::GlobalValue::HiddenVisibility);
        }

        auto argIt = function->arg_begin();

        for (const auto &param : decl.parameters)
        {
            if (param.isVariadic)
            {
                argIt->setName(param.name + "_size");
                ++argIt;

                argIt->setName(param.name + "_data");
                ++argIt;
            }
            else
            {
                argIt->setName(param.name);
                ++argIt;
            }
        }

        const auto key = codegenFunctionKey(decl.name, decl.parameters);
        functions_[key] = function;
        functionAbis_[key] = "rail";
        functionSymbolNames_[key] = symbolName;

        std::vector<core::TypeRef> parameterKinds;
        for (const auto &param : decl.parameters)
        {
            if (!param.isVariadic)
                parameterKinds.push_back(param.type);
        }

        functionParameterTypes_[key] = parameterKinds;
        if (!functions_.contains(decl.name))
        {
            functions_[decl.name] = function;
            functionAbis_[decl.name] = "rail";
            functionSymbolNames_[decl.name] = symbolName;
            functionParameterTypes_[decl.name] = parameterKinds;
        }
    }

}
