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
 *   Core type-system definitions shared across parsing, semantic analysis, and code generation.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * Type system guide:
 *   - Contains the shared type representation used by the parser, analyzer, code generator, and editor tooling.
 *   - Stable type semantics are critical because subtle layout changes here ripple through templates, ABI checks, and LSP hints.
 *   - Use comments in this file as the authoritative quick reference for builtin categories and modifier combinations.
 */

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace rail::core {

/**
 * Enumerates the builtin scalar and aggregate categories shared by the compiler.
 *
 * `Short` and `Byte` are intentionally separate from `Int` and `Char` so the
 * frontend can preserve the user-facing type spellings while LLVM lowering still
 * maps them to their real native widths.
 */
enum class BuiltinTypeKind {
    Void,
    Bool,
    Int,
    Short,
    Long,
    UInt,
    Double,
    Float,
    Char,
    Byte,
    String,
    Class,
    Array,
    Map,
    TypeQuery,
    Unknown,
};

// Struct: TypeRef
// Area: core diagnostics and shared runtime support.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
struct TypeRef {
    TypeRef() = default;

    TypeRef(BuiltinTypeKind kind_, std::string name_)
        : kind(kind_), name(std::move(name_)) {}


    TypeRef(BuiltinTypeKind kind_, std::string name_,
            BuiltinTypeKind elementKind_, std::string elementName_,
            bool hasArraySize_, std::size_t arraySize_, std::size_t pointerDepth_)
        : kind(kind_),
          name(std::move(name_)),
          elementKind(elementKind_),
          elementName(std::move(elementName_)),
          hasArraySize(hasArraySize_),
          arraySize(arraySize_),
          pointerDepth(pointerDepth_) {}

    TypeRef(BuiltinTypeKind kind_, std::string name_,
            BuiltinTypeKind elementKind_, std::string elementName_,
            std::shared_ptr<TypeRef> elementType_,
            std::shared_ptr<TypeRef> keyType_,
            std::shared_ptr<TypeRef> valueType_,
            bool hasArraySize_, std::size_t arraySize_, std::size_t pointerDepth_, bool collectionLet_)
        : kind(kind_),
          name(std::move(name_)),
          elementKind(elementKind_),
          elementName(std::move(elementName_)),
          elementType(std::move(elementType_)),
          keyType(std::move(keyType_)),
          valueType(std::move(valueType_)),
          hasArraySize(hasArraySize_),
          arraySize(arraySize_),
          pointerDepth(pointerDepth_),
          collectionLet(collectionLet_) {}
    BuiltinTypeKind kind {BuiltinTypeKind::Unknown};
    std::string name;
    BuiltinTypeKind elementKind {BuiltinTypeKind::Unknown};
    std::string elementName;
    std::shared_ptr<TypeRef> elementType;
    std::shared_ptr<TypeRef> keyType;
    std::shared_ptr<TypeRef> valueType;
    std::vector<TypeRef> genericArguments;
    bool hasArraySize {false};
    std::size_t arraySize {0};
    std::size_t pointerDepth {0};
    bool collectionLet {false};
    bool structRef {false};

    [[nodiscard]] bool isVoid() const noexcept { return pointerDepth == 0 && kind == BuiltinTypeKind::Void; }
    [[nodiscard]] bool isBool() const noexcept { return kind == BuiltinTypeKind::Bool; }
    [[nodiscard]] bool isInt() const noexcept { return kind == BuiltinTypeKind::Int || kind == BuiltinTypeKind::Short || kind == BuiltinTypeKind::Long || kind == BuiltinTypeKind::Byte; }
    [[nodiscard]] bool isShort() const noexcept { return kind == BuiltinTypeKind::Short; }
    [[nodiscard]] bool isLong() const noexcept { return kind == BuiltinTypeKind::Long; }
    [[nodiscard]] bool isUInt() const noexcept { return kind == BuiltinTypeKind::UInt; }
    [[nodiscard]] bool isDouble() const noexcept { return kind == BuiltinTypeKind::Double; }
    [[nodiscard]] bool isFloat() const noexcept { return kind == BuiltinTypeKind::Float; }
    [[nodiscard]] bool isFloating() const noexcept { return isDouble() || isFloat(); }
    [[nodiscard]] bool isChar() const noexcept { return kind == BuiltinTypeKind::Char; }
    [[nodiscard]] bool isByte() const noexcept { return kind == BuiltinTypeKind::Byte; }
    [[nodiscard]] bool isString() const noexcept { return kind == BuiltinTypeKind::String; }
    [[nodiscard]] bool isNumeric() const noexcept { return pointerDepth == 0 && (isInt() || isUInt() || isFloating() || isChar() || isByte()); }
    [[nodiscard]] bool isClass() const noexcept { return pointerDepth == 0 && kind == BuiltinTypeKind::Class; }
    [[nodiscard]] bool isArray() const noexcept { return pointerDepth == 0 && kind == BuiltinTypeKind::Array; }
    [[nodiscard]] bool isMap() const noexcept { return pointerDepth == 0 && kind == BuiltinTypeKind::Map; }
    [[nodiscard]] bool isTypeQuery() const noexcept { return pointerDepth == 0 && kind == BuiltinTypeKind::TypeQuery; }
    [[nodiscard]] bool isPointer() const noexcept { return pointerDepth > 0; }

    [[nodiscard]] TypeRef arrayElementType() const noexcept {
        if (elementType)
            return *elementType;
        TypeRef out{};
        out.kind = elementKind;
        out.name = elementName;
        return out;
    }

    [[nodiscard]] TypeRef mapKeyType() const noexcept {
        return keyType ? *keyType : TypeRef{};
    }

    [[nodiscard]] TypeRef mapValueType() const noexcept {
        return valueType ? *valueType : TypeRef{};
    }

    [[nodiscard]] TypeRef pointeeType() const noexcept {
        TypeRef out = *this;
        if (out.pointerDepth > 0) {
            --out.pointerDepth;
        }
        return out;
    }
};

// Function: operator==
// Area: core diagnostics and shared runtime support.
// This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
// Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
// Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
// Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
// Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
// Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
// Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
// In optimized host builds, a simple and explicit implementation here is usually better than a clever but opaque abstraction.
// If this function feeds other stages, check both direct compilation behavior and LSP/editor behavior after changes.
// Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
// The implementation below should remain the single source of truth for this behavior, with comments explaining why it exists.
inline bool operator==(const TypeRef& lhs, const TypeRef& rhs) noexcept {
    if (lhs.kind != rhs.kind || lhs.name != rhs.name ||
        lhs.hasArraySize != rhs.hasArraySize || lhs.arraySize != rhs.arraySize ||
        lhs.pointerDepth != rhs.pointerDepth || lhs.collectionLet != rhs.collectionLet ||
        lhs.structRef != rhs.structRef ||
        lhs.elementKind != rhs.elementKind || lhs.elementName != rhs.elementName ||
        lhs.genericArguments.size() != rhs.genericArguments.size()) {
        return false;
    }

    for (std::size_t i = 0; i < lhs.genericArguments.size(); ++i) {
        if (lhs.genericArguments[i] != rhs.genericArguments[i])
            return false;
    }

    if (lhs.kind == BuiltinTypeKind::Array) {
        const bool lhsHasElem = static_cast<bool>(lhs.elementType);
        const bool rhsHasElem = static_cast<bool>(rhs.elementType);
        if (lhsHasElem != rhsHasElem)
            return false;
        if (lhsHasElem && rhsHasElem && (*lhs.elementType != *rhs.elementType))
            return false;
    }

    if (lhs.kind == BuiltinTypeKind::Map) {
        const bool lhsHasKey = static_cast<bool>(lhs.keyType);
        const bool rhsHasKey = static_cast<bool>(rhs.keyType);
        const bool lhsHasValue = static_cast<bool>(lhs.valueType);
        const bool rhsHasValue = static_cast<bool>(rhs.valueType);
        if (lhsHasKey != rhsHasKey || lhsHasValue != rhsHasValue)
            return false;
        if (lhsHasKey && rhsHasKey && (*lhs.keyType != *rhs.keyType))
            return false;
        if (lhsHasValue && rhsHasValue && (*lhs.valueType != *rhs.valueType))
            return false;
    }

    return true;
}

inline bool operator!=(const TypeRef& lhs, const TypeRef& rhs) noexcept {
    return !(lhs == rhs);
}

// Function: toString
// Area: core diagnostics and shared runtime support.
// This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
// Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
// Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
// Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
// Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
// Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
// If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
// Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
// This comment block is intentionally written for maintenance, not marketing: it should help the next patch land safely.
// Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
// In optimized host builds, a simple and explicit implementation here is usually better than a clever but opaque abstraction.
// If this function feeds other stages, check both direct compilation behavior and LSP/editor behavior after changes.
// Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
[[nodiscard]] inline std::string toString(const TypeRef& type) {
    std::string base;
    switch (type.kind) {
        case BuiltinTypeKind::Void: base = "void"; break;
        case BuiltinTypeKind::Bool: base = "bool"; break;
        case BuiltinTypeKind::Int: base = "int"; break;
        case BuiltinTypeKind::Short: base = "short"; break;
        case BuiltinTypeKind::Long: base = "long"; break;
        case BuiltinTypeKind::UInt: base = "uint"; break;
        case BuiltinTypeKind::Double: base = "double"; break;
        case BuiltinTypeKind::Float: base = "float"; break;
        case BuiltinTypeKind::Char: base = "char"; break;
        case BuiltinTypeKind::Byte: base = "byte"; break;
        case BuiltinTypeKind::String: base = "string"; break;
        case BuiltinTypeKind::Class: {
            base = type.name;
            if (!type.genericArguments.empty()) {
                const bool nameAlreadySpecialized = base.find('<') != std::string::npos;
                if (!nameAlreadySpecialized) {
                    base += "<";
                    for (std::size_t i = 0; i < type.genericArguments.size(); ++i) {
                        if (i != 0)
                            base += ", ";
                        base += toString(type.genericArguments[i]);
                    }
                    base += ">";
                }
            }
            break;
        }
        case BuiltinTypeKind::TypeQuery: base = "#type(" + type.name + ")"; break;
        case BuiltinTypeKind::Array: {
            TypeRef elem = type.arrayElementType();
            base = toString(elem) + "[" + (type.hasArraySize ? std::to_string(type.arraySize) : std::string{}) + "]";
            break;
        }
        case BuiltinTypeKind::Map: {
            base = "Map<" + toString(type.mapKeyType()) + ", " + toString(type.mapValueType()) + ">";
            break;
        }
        case BuiltinTypeKind::Unknown: base = "any"; break;
    }
    if (type.collectionLet && (type.kind == BuiltinTypeKind::Array || type.kind == BuiltinTypeKind::Map)) {
        base += "->let";
    }
    if (type.structRef && type.kind == BuiltinTypeKind::Class) {
        base += "->struct";
    }
    for (std::size_t i = 0; i < type.pointerDepth; ++i) {
        base += "*";
    }
    return base;
}

// Function: parseBuiltinType
// Area: core diagnostics and shared runtime support.
// This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
// Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
// Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
// Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
// Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
// Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
// Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
// In optimized host builds, a simple and explicit implementation here is usually better than a clever but opaque abstraction.
// If this function feeds other stages, check both direct compilation behavior and LSP/editor behavior after changes.
// Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
// The implementation below should remain the single source of truth for this behavior, with comments explaining why it exists.
[[nodiscard]] inline TypeRef parseBuiltinType(const std::string& name) {
    if (name == "void") { TypeRef t{}; t.kind = BuiltinTypeKind::Void; return t; }
    if (name == "bool" || name == "i1") { TypeRef t{}; t.kind = BuiltinTypeKind::Bool; return t; }
    if (name == "int" || name == "i16" || name == "i32") { TypeRef t{}; t.kind = BuiltinTypeKind::Int; return t; }
    if (name == "short") { TypeRef t{}; t.kind = BuiltinTypeKind::Short; return t; }
    if (name == "long" || name == "i64") { TypeRef t{}; t.kind = BuiltinTypeKind::Long; return t; }
    if (name == "uint" || name == "u16" || name == "u32" || name == "u64") { TypeRef t{}; t.kind = BuiltinTypeKind::UInt; return t; }
    if (name == "double" || name == "f64") { TypeRef t{}; t.kind = BuiltinTypeKind::Double; return t; }
    if (name == "float" || name == "f32") { TypeRef t{}; t.kind = BuiltinTypeKind::Float; return t; }
    if (name == "char" || name == "u8") { TypeRef t{}; t.kind = BuiltinTypeKind::Char; return t; }
    if (name == "byte" || name == "i8") { TypeRef t{}; t.kind = BuiltinTypeKind::Byte; return t; }
    if (name == "string") { TypeRef t{}; t.kind = BuiltinTypeKind::String; return t; }
    return TypeRef{};
}

// Function: isImplicitlyConvertible
// Area: core diagnostics and shared runtime support.
// This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
// Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
// Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
// Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
// Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
// Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
// The implementation below should remain the single source of truth for this behavior, with comments explaining why it exists.
// Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
// When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
// If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
// Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
// This comment block is intentionally written for maintenance, not marketing: it should help the next patch land safely.
// Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
// In optimized host builds, a simple and explicit implementation here is usually better than a clever but opaque abstraction.
// If this function feeds other stages, check both direct compilation behavior and LSP/editor behavior after changes.
[[nodiscard]] inline bool isImplicitlyConvertible(const TypeRef& from, const TypeRef& to) {
    if (from == to) {
        return true;
    }

    if (from.kind == BuiltinTypeKind::Class && to.kind == BuiltinTypeKind::Class &&
        from.name == to.name && from.pointerDepth == to.pointerDepth &&
        from.genericArguments == to.genericArguments &&
        from.collectionLet == to.collectionLet) {
        return true;
    }

    if (from.kind == BuiltinTypeKind::Unknown || to.kind == BuiltinTypeKind::Unknown) {
        return true;
    }

    if (from.isArray() && to.isPointer()) {
        if (to.pointerDepth != 1)
            return false;
        const auto element = from.arrayElementType();
        const auto pointee = to.pointeeType();
        return element.kind == BuiltinTypeKind::Unknown || pointee.kind == BuiltinTypeKind::Unknown || isImplicitlyConvertible(element, pointee);
    }


    if (from.isPointer() || to.isPointer()) {
        if (from.isPointer() && to.isPointer()) {
            if (from.pointerDepth != to.pointerDepth)
                return false;
            const auto fromPointee = from.pointeeType();
            const auto toPointee = to.pointeeType();
            if (fromPointee.kind == BuiltinTypeKind::Unknown || toPointee.kind == BuiltinTypeKind::Unknown)
                return true;
            if (fromPointee.isArray() && toPointee.isArray()) {
                const bool sameElement =
                    fromPointee.arrayElementType().kind == BuiltinTypeKind::Unknown ||
                    toPointee.arrayElementType().kind == BuiltinTypeKind::Unknown ||
                    fromPointee.arrayElementType() == toPointee.arrayElementType();
                if (!sameElement)
                    return false;
                if (toPointee.hasArraySize && fromPointee.hasArraySize && fromPointee.arraySize > toPointee.arraySize)
                    return false;
                return true;
            }
            if (fromPointee.isMap() && toPointee.isMap()) {
                const auto fromKey = fromPointee.mapKeyType();
                const auto toKey = toPointee.mapKeyType();
                const auto fromValue = fromPointee.mapValueType();
                const auto toValue = toPointee.mapValueType();
                const bool keyOk = fromKey.kind == BuiltinTypeKind::Unknown || toKey.kind == BuiltinTypeKind::Unknown || fromKey == toKey;
                const bool valueOk = fromValue.kind == BuiltinTypeKind::Unknown || toValue.kind == BuiltinTypeKind::Unknown || fromValue == toValue;
                return keyOk && valueOk;
            }
            if (fromPointee.kind == BuiltinTypeKind::Class && toPointee.kind == BuiltinTypeKind::Class &&
                fromPointee.name == toPointee.name && fromPointee.pointerDepth == toPointee.pointerDepth &&
                fromPointee.genericArguments == toPointee.genericArguments && fromPointee.collectionLet == toPointee.collectionLet) {
                return true;
            }
            return fromPointee == toPointee;
        }
        if (from.isPointer() && (to.isInt() || to.isUInt())) {
            return true;
        }
        if (to.isPointer() && (from.isInt() || from.isUInt())) {
            return true;
        }
        return false;
    }

    if (from.isArray() && to.isArray()) {
        if (!isImplicitlyConvertible(from.arrayElementType(), to.arrayElementType())) {
            return false;
        }
        if (to.hasArraySize && from.hasArraySize && from.arraySize > to.arraySize) {
            return false;
        }
        return true;
    }

    if (from.isMap() && to.isMap()) {
        const auto fromKey = from.mapKeyType();
        const auto toKey = to.mapKeyType();
        const auto fromValue = from.mapValueType();
        const auto toValue = to.mapValueType();
        const bool keyOk = fromKey.kind == BuiltinTypeKind::Unknown || toKey.kind == BuiltinTypeKind::Unknown || isImplicitlyConvertible(fromKey, toKey);
        const bool valueOk = fromValue.kind == BuiltinTypeKind::Unknown || toValue.kind == BuiltinTypeKind::Unknown || isImplicitlyConvertible(fromValue, toValue);
        return keyOk && valueOk;
    }

    if (from.isNumeric() && to.isNumeric()) {
        return true;
    }

    return false;
}

// Function: usualArithmeticType
// Area: core diagnostics and shared runtime support.
// This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
// Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
// Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
// Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
// Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
// Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
// The implementation below should remain the single source of truth for this behavior, with comments explaining why it exists.
// Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
// When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
// If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
// Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
// This comment block is intentionally written for maintenance, not marketing: it should help the next patch land safely.
// Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
// In optimized host builds, a simple and explicit implementation here is usually better than a clever but opaque abstraction.
// If this function feeds other stages, check both direct compilation behavior and LSP/editor behavior after changes.
[[nodiscard]] inline TypeRef usualArithmeticType(const TypeRef& lhs, const TypeRef& rhs) {
    if (!lhs.isNumeric() || !rhs.isNumeric()) {
        return TypeRef{};
    }
    if (lhs.isDouble() || rhs.isDouble()) {
        { TypeRef t{}; t.kind = BuiltinTypeKind::Double; return t; }
    }
    if (lhs.isFloat() || rhs.isFloat()) {
        { TypeRef t{}; t.kind = BuiltinTypeKind::Float; return t; }
    }
    if (lhs.isUInt() || rhs.isUInt()) {
        { TypeRef t{}; t.kind = BuiltinTypeKind::UInt; return t; }
    }
    if (lhs.isLong() || rhs.isLong()) {
        { TypeRef t{}; t.kind = BuiltinTypeKind::Long; return t; }
    }
    if (lhs.isShort() && rhs.isShort()) {
        { TypeRef t{}; t.kind = BuiltinTypeKind::Short; return t; }
    }
    if (lhs.isByte() && rhs.isByte()) {
        { TypeRef t{}; t.kind = BuiltinTypeKind::Byte; return t; }
    }
    { TypeRef t{}; t.kind = BuiltinTypeKind::Int; return t; }
}

}
